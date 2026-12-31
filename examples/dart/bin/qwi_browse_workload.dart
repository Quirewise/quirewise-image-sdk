// qwi_browse_workload - headless M6-3/M7 async browse workload replayer.
//
// Replays a JSON workload manifest against a QuirewiseBrowseSession (worker
// isolate + native executor + output cache) and emits a JSON report with
// step timings, per-job outcomes (delivered/stale/cancelled/failed), cache
// stats, native accounting, Dart copy counters and caller-isolate timer gaps.
//
// Usage:
//   qwi_browse_workload --lib <native-library> --manifest <workload.json> [--out <report.json>]
//
// Manifest:
//   { "options": { "workers": 2, "queueDepth": 8, "prefetch": false,
//                  "cacheBudget": 1048576, "maxLiveJobs": 0 },
//     "steps": [
//       {"op":"open","name":"a","file":"image.png"},
//       {"op":"view","name":"v","input":"a","revision":1,"orientation":"apply"},
//       {"op":"request","name":"j1","view":"v","frame":0,"viewport":[64,48],
//        "scale":[3,2],"origin":[-3,-2],"tile":[0,0,64,48]},
//       {"op":"pan", ... same request fields ...},
//       {"op":"zoom", ... same request fields ...},
//       {"op":"prefetch","name":"p1","view":"v","viewport":[32,32]},
//       {"op":"cancel","job":"j1"},
//       {"op":"await","job":"j1"},
//       {"op":"switch","name":"v2","input":"b","revision":1},
//       {"op":"close","what":"view","name":"v"},
//       {"op":"close","what":"input","name":"a"},
//       {"op":"close","what":"session"}
//     ] }
//
// "view" and "switch" create a view; the latest one is the default for
// request steps that omit "view".  Request fields: frame, viewport [w,h],
// tile [x,y,w,h], scale [num,den] or "num/den", origin [x,y] in display pixels
// (fractional allowed, Q32.32 floor).  "pan"/"zoom"/"prefetch" are request
// steps (prefetch:true for prefetch).  "cancel" sends the control message and
// returns immediately; "await" awaits the job result and records its outcome
// (a stale/cancelled/failed job is recorded as such, not as a tool error).
// Extra ops: "drain" {timeoutMs}, "accounting", "cache_stats", "clear_cache",
// "invalidate_source" {tag}, "invalidate_revision" {revision}.
//
// M7 additions:
//   {"op":"open_file","name":"a","file":"image.png"}
//       Opens a browse source with QuirewiseBrowseSession.openInputFile: the
//       native library reads the file positionally; no bytes cross Dart and
//       no whole-file buffer is created.  The step reports the reader counters
//       of the open phase (calls/bytes/offset range) under "reader".
//   {"op":"path", ...request fields...}   qwi_view_path planning record.
//   {"op":"estimate", ...request fields...}  view.estimate record.
//   {"op":"memory_usage"}   total session budget/usage record.
//   {"op":"reader_stats","input":"a","reset":true}
//   {"op":"sleep","ms":100}
//   {"op":"cancel_and_await","job":"j1","expect_outcome":"cancelled"} cancels
//       the job and waits for its terminal outcome, recording
//       "cancel_confirm_ms" from the cancel call to the result future.
// Every delivered "await"/"cancel_and_await" records "rgba_sha256" of the
// returned tile; "dump":"file.rgba" also writes the raster.  A step may carry
// "expect_error":{"code":"...","detail":"..."} (or just a code string) and an
// await/cancel_and_await step may carry "expect_outcome":"cancelled";
// matching negatives are recorded as ok with "expected_error": true.
// Options: "cacheBudget" omitted = auto (no explicit cache; reader-backed
// views use the native default internal cache), 0 = explicit zero retention,
// >0 = explicit session cache byte cap.  "budget": {"totalBytes": ...,
// "source","decoded","working","output","cache","liveJobs"} applied after
// load via setMemoryBudget / setBudget.  "accountingEveryStep": true appends
// memory usage + accounting + cache stats to every step.  Every step also
// records its wall time, caller-isolate timer max gap ("timer_max_gap_ms"),
// ProcessInfo.currentRss ("rss_bytes") and, where a read may have happened,
// the per-step native reader counters ("reader", reset after each sample).
//
// Exit codes: 0 when the manifest was replayed (job outcomes are recorded),
// 1 on a manifest/load error, 2 usage error.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';
import 'package:quirewise_image/src/sha256.dart' show sha256Hex;

const String _usage =
    '''qwi_browse_workload - Quirewise Image SDK M6-3 async workload replayer

Usage:
  qwi_browse_workload --lib <native-library> --manifest <workload.json> [--out <report.json>]

Options:
  --lib <path>        native shared library (or QWI_LIBRARY)
  --manifest <path>   JSON workload manifest
  --out <path>        also write the JSON report to this file
  --help              this text
''';

/// Matches a manifest `expect_error` spec (a code string or
/// `{"code": ..., "detail": ...}`) against an actual failure.  Used so a
/// negative step is a passing step when the expected diagnosis appears.
bool _errorMatches(Object? spec, String? code, String? detail) {
  if (spec == null) {
    return false;
  }
  if (spec is String) {
    return spec == code;
  }
  if (spec is Map) {
    final Object? wantCode = spec['code'];
    final Object? wantDetail = spec['detail'];
    return (wantCode == null || wantCode == code) &&
        (wantDetail == null || wantDetail == detail);
  }
  return false;
}

Future<void> main(List<String> args) async {
  String? lib;
  String? manifestPath;
  String? outPath;
  for (int i = 0; i < args.length; i++) {
    final String a = args[i];
    String next() {
      if (i + 1 >= args.length) {
        stderr.writeln('error: $a requires a value\n$_usage');
        exit(2);
      }
      return args[++i];
    }

    switch (a) {
      case '--lib':
        lib = next();
      case '--manifest':
        manifestPath = next();
      case '--out':
        outPath = next();
      case '--help':
      case '-h':
        stdout.write(_usage);
        return;
      default:
        stderr.writeln('error: unknown option $a\n$_usage');
        exit(2);
    }
  }
  lib ??= Platform.environment['QWI_LIBRARY'];
  if (lib == null || lib.isEmpty) {
    stderr.writeln('error: --lib or QWI_LIBRARY is required\n$_usage');
    exit(2);
  }
  if (manifestPath == null) {
    stderr.writeln('error: --manifest is required\n$_usage');
    exit(2);
  }
  final File manifestFile = File(manifestPath);
  final dynamic decoded;
  try {
    decoded = jsonDecode(manifestFile.readAsStringSync());
  } catch (e) {
    stderr.writeln('error: cannot read manifest $manifestPath: $e');
    exit(1);
  }
  final Map<String, dynamic> manifest = decoded is Map<String, dynamic>
      ? decoded
      : <String, dynamic>{'steps': decoded};
  final Map<String, dynamic> opt =
      (manifest['options'] as Map?)?.cast<String, dynamic>() ??
      <String, dynamic>{};
  final bool accountingEveryStep = opt['accountingEveryStep'] == true;
  final List<dynamic> stepList =
      (manifest['steps'] as List?) ?? const <dynamic>[];
  final String baseDir = manifestFile.absolute.parent.path;

  String resolvePath(String p) {
    final bool absolute =
        p.startsWith('/') ||
        p.startsWith('\\\\') ||
        RegExp(r'^[A-Za-z]:').hasMatch(p);
    return absolute ? p : '$baseDir${Platform.pathSeparator}$p';
  }

  // Process baseline: before any native library/worker isolate exists and
  // right after the session (worker isolate + native context/executor/cache)
  // has been created.  The external sampler records the OS working set and
  // private commit for the same process.
  final int rssBeforeSession = ProcessInfo.currentRss;
  final QuirewiseBrowseSession session;
  try {
    session = await QuirewiseBrowseSession.load(
      libraryPath: lib,
      options: BrowseSessionOptions(
        workers: (opt['workers'] as num?)?.toInt() ?? 1,
        queueDepth: (opt['queueDepth'] as num?)?.toInt() ?? 32,
        prefetch: opt['prefetch'] == true,
        cacheBudget: (opt['cacheBudget'] as num?)?.toInt(),
        cacheMaxEntries: (opt['cacheMaxEntries'] as num?)?.toInt() ?? 0,
        cacheMaxEntryBytes: (opt['cacheMaxEntryBytes'] as num?)?.toInt() ?? 0,
        maxLiveJobs: (opt['maxLiveJobs'] as num?)?.toInt() ?? 0,
        closeTimeoutMs: (opt['closeTimeoutMs'] as num?)?.toInt() ?? 5000,
      ),
    );
  } on ImageSdkException catch (e) {
    stderr.writeln('error: ${e.code.name}: ${e.message} [${e.detail}]');
    exit(1);
  }
  final int rssAfterSessionLoad = ProcessInfo.currentRss;

  final Map<String, BrowseInput> inputs = <String, BrowseInput>{};
  final Map<String, BrowseView> views = <String, BrowseView>{};
  final Map<String, BrowseOwnedJob> jobs = <String, BrowseOwnedJob>{};
  int ownedDelivered = 0;
  int ownedReleased = 0;
  final Map<String, String> viewInput = <String, String>{};
  final Map<String, String> jobInput = <String, String>{};
  final List<Map<String, dynamic>> steps = <Map<String, dynamic>>[];
  String? activeView;
  bool sessionClosed = false;
  int stepFailures = 0;
  int jobsSubmitted = 0;
  Map<String, dynamic>? finalAccounting;
  Map<String, dynamic>? finalCache;
  final Stopwatch totalWatch = Stopwatch()..start();

  // Caller-isolate responsiveness: a 2 ms timer records the largest gap
  // between two ticks while the workload (and any awaited job) runs.
  int ticks = 0;
  int lastTick = 0;
  int maxGap = 0;
  int stepMaxGap = 0;
  final Timer gapTimer = Timer.periodic(const Duration(milliseconds: 2), (_) {
    final int now = totalWatch.elapsedMilliseconds;
    final int gap = now - lastTick;
    if (gap > maxGap) maxGap = gap;
    if (gap > stepMaxGap) stepMaxGap = gap;
    lastTick = now;
    ticks++;
  });

  int intOf(Object? v, int fallback) => v is num ? v.toInt() : fallback;

  Map<String, dynamic> readerJson(ImageReaderStats r) => <String, dynamic>{
    'calls': r.calls,
    'requested_bytes': r.requestedBytes,
    'bytes': r.bytes,
    'max_request': r.maxRequest,
    'min_offset': r.minOffset,
    'max_end': r.maxEnd,
    'short_reads': r.shortReads,
  };

  Map<String, dynamic> memoryJson(ImageMemoryUsage u) => <String, dynamic>{
    'flags': u.flags,
    'scratch_unknown': u.scratchUnknown,
    'budget_bytes': u.budgetBytes,
    'total_live': u.totalLive,
    'total_peak': u.totalPeak,
    'reserved_live': u.reservedLive,
    'reserved_peak': u.reservedPeak,
    'source_live': u.sourceLive,
    'decoded_live': u.decodedLive,
    'working_live': u.workingLive,
    'cache_live': u.cacheLive,
    'output_live': u.outputLive,
    'job_live': u.jobLive,
    'source_peak': u.sourcePeak,
    'decoded_peak': u.decodedPeak,
    'working_peak': u.workingPeak,
    'cache_peak': u.cachePeak,
    'output_peak': u.outputPeak,
    'job_peak': u.jobPeak,
    'scratch_peak_bytes': u.scratchPeakBytes,
  };

  Map<String, dynamic> pathJson(ImageViewPath p) => <String, dynamic>{
    'path': p.path,
    'fallback': p.fallback,
    'native_region': p.nativeRegion,
    'working_bytes': p.workingBytes,
    'output_bytes': p.outputBytes,
    'scan_rows': p.scanRows,
  };

  int maxRss = 0;
  int maxNativePeak = 0;
  int? appliedBudgetBytes;

  if (opt['budget'] is Map) {
    final Map<String, dynamic> b =
        (opt['budget'] as Map).cast<String, dynamic>();
    if (b['totalBytes'] is num) {
      final int total = (b['totalBytes'] as num).toInt();
      await session.setMemoryBudget(total);
      appliedBudgetBytes = total;
    }
    if (b.containsKey('source') ||
        b.containsKey('decoded') ||
        b.containsKey('working') ||
        b.containsKey('output') ||
        b.containsKey('cache') ||
        b.containsKey('liveJobs')) {
      await session.setBudget(ImageBudget(
        maxSourceBytes: intOf(b['source'], 0),
        maxDecodedBytes: intOf(b['decoded'], 0),
        maxWorkingBytes: intOf(b['working'], 0),
        maxOutputBytes: intOf(b['output'], 0),
        maxCacheBytes: intOf(b['cache'], 0),
        maxLiveJobs: intOf(b['liveJobs'], 0),
      ));
    }
    final ImageMemoryUsage u = await session.memoryUsage();
    appliedBudgetBytes = u.budgetBytes;
  }

  List<int> intListOf(Object? v, int n, String field) {
    if (v is List && v.length == n) {
      return v.map((dynamic e) => (e as num).toInt()).toList(growable: false);
    }
    throw FormatException('$field must be a list of $n integers');
  }

  ImageViewRequest requestOf(Map<String, dynamic> s) {
    final List<int> vp = intListOf(s['viewport'], 2, 'viewport');
    final List<int> tile = s['tile'] == null
        ? <int>[0, 0, 0, 0]
        : intListOf(s['tile'], 4, 'tile');
    int scaleNum = 1;
    int scaleDen = 1;
    final Object? scale = s['scale'];
    if (scale is List && scale.length == 2) {
      scaleNum = (scale[0] as num).toInt();
      scaleDen = (scale[1] as num).toInt();
    } else if (scale is String) {
      final List<String> p = scale.split('/');
      scaleNum = int.parse(p[0]);
      scaleDen = p.length > 1 ? int.parse(p[1]) : 1;
    } else if (scale is num) {
      scaleNum = scale.toInt();
    }
    final List<num> org =
        (s['origin'] as List?)
            ?.map((dynamic e) => e as num)
            .toList(growable: false) ??
        <num>[0, 0];
    return ImageViewRequest(
      viewportWidth: vp[0],
      viewportHeight: vp[1],
      tileX: tile[0],
      tileY: tile[1],
      tileWidth: tile[2],
      tileHeight: tile[3],
      scaleNumerator: scaleNum,
      scaleDenominator: scaleDen,
      originXQ32: q32FromPixels(org[0]),
      originYQ32: q32FromPixels(org[1]),
      frame: intOf(s['frame'], 0),
    );
  }

  Map<String, dynamic> requestJson(ImageViewRequest r) => <String, dynamic>{
    'frame': r.frame,
    'viewport': <int>[r.viewportWidth, r.viewportHeight],
    'tile': <int>[r.tileX, r.tileY, r.tileWidth, r.tileHeight],
    'scale': <int>[r.scaleNumerator, r.scaleDenominator],
    'origin_px': <int>[r.originXQ32 >> 32, r.originYQ32 >> 32],
  };

  Map<String, dynamic> accountingJson(ImageAccounting a) => <String, dynamic>{
    'flags': a.flags,
    'scratch_unknown': a.scratchUnknown,
    'scratch_peak_bytes': a.scratchPeakBytes,
    'source_live': a.sourceLive,
    'source_peak': a.sourcePeak,
    'decoded_live': a.decodedLive,
    'decoded_peak': a.decodedPeak,
    'working_live': a.workingLive,
    'working_peak': a.workingPeak,
    'cache_live': a.cacheLive,
    'cache_peak': a.cachePeak,
    'output_live': a.outputLive,
    'output_peak': a.outputPeak,
    'job_metadata_live': a.jobMetadataLive,
    'job_metadata_peak': a.jobMetadataPeak,
    'cache_hits': a.cacheHits,
    'cache_misses': a.cacheMisses,
    'cache_evictions': a.cacheEvictions,
    'decode_calls': a.decodeCalls,
    'copy_calls': a.copyCalls,
  };

  Map<String, dynamic> cacheJson(ImageCacheStats s) => <String, dynamic>{
    'hits': s.hits,
    'misses': s.misses,
    'evictions': s.evictions,
    'entries': s.entries,
    'bytes': s.bytes,
    'peak_bytes': s.peakBytes,
    'stores': s.stores,
    'rejected_too_large': s.rejectedTooLarge,
    'invalidations': s.invalidations,
    'max_bytes': s.maxBytes,
    'max_entries': s.maxEntries,
    'max_entry_bytes': s.maxEntryBytes,
  };

  try {
    for (int i = 0; i < stepList.length; i++) {
      final Map<String, dynamic> s = (stepList[i] as Map)
          .cast<String, dynamic>();
      final String op = s['op'] as String? ?? '';
      final Map<String, dynamic> rec = <String, dynamic>{
        'index': i,
        'op': op,
        'ok': true,
      };
      stepMaxGap = 0;
      final Stopwatch sw = Stopwatch()..start();
      try {
        switch (op) {
          case 'open':
            final String name = s['name'] as String;
            final Uint8List bytes = File(
              resolvePath(s['file'] as String),
            ).readAsBytesSync();
            final BrowseInput input = await session.openInput(bytes);
            inputs[name] = input;
            rec['name'] = name;
            rec['file'] = s['file'];
            rec['format'] = input.info.format;
            rec['width'] = input.info.displayWidth;
            rec['height'] = input.info.displayHeight;
            rec['frames'] = input.info.frameCount;
            rec['content_tag'] = input.info.contentTag;
            rec['limitations'] = input.info.limitations;
            rec['bytes'] = bytes.length;
            rec['host_bytes_read'] = bytes.length;
            rec['reader_backed'] = input.info.readerBacked;
            rec['total_bytes'] = input.info.totalBytes;
          case 'open_file':
            final String name = s['name'] as String;
            final String file = s['file'] as String;
            final BrowseInput input = await session.openInputFile(
              resolvePath(file),
            );
            inputs[name] = input;
            rec['name'] = name;
            rec['file'] = file;
            rec['format'] = input.info.format;
            rec['width'] = input.info.displayWidth;
            rec['height'] = input.info.displayHeight;
            rec['stored_width'] = input.info.storedWidth;
            rec['stored_height'] = input.info.storedHeight;
            rec['frames'] = input.info.frameCount;
            rec['content_tag'] = input.info.contentTag;
            rec['content_tag_known'] = input.info.contentTagKnown;
            rec['reader_backed'] = input.info.readerBacked;
            rec['limitations'] = input.info.limitations;
            rec['total_bytes'] = input.info.totalBytes;
            rec['requested_bytes'] = input.info.requestedBytes;
            rec['read_bytes'] = input.info.readBytes;
            rec['host_bytes_read'] = 0;
          case 'view':
          case 'switch':
            final String name = s['name'] as String;
            final BrowseInput input = inputs[s['input'] as String]!;
            final String orient = s['orientation'] as String? ?? 'apply';
            final BrowseView view = await session.createView(
              input,
              orientation: orient == 'stored'
                  ? ImageOrientationPolicy.stored
                  : ImageOrientationPolicy.apply,
              revision: intOf(s['revision'], 0),
            );
            views[name] = view;
            viewInput[name] = s['input'] as String;
            activeView = name;
            rec['name'] = name;
            rec['input'] = s['input'];
            rec['revision'] = view.revision;
            rec['orientation'] = view.orientation.name;
          case 'request':
          case 'pan':
          case 'zoom':
          case 'prefetch':
            final String viewName = (s['view'] as String?) ?? activeView!;
            final BrowseView view = views[viewName]!;
            final ImageViewRequest req = requestOf(s);
            final bool prefetch = op == 'prefetch' || s['prefetch'] == true;
            final String name = s['name'] as String? ?? 'job$i';
            final BrowseOwnedJob job = await view.submitOwned(req, prefetch: prefetch);
            // Time from step start to the submit acknowledgement; the final
            // rec['ms'] also includes the (tiny) map bookkeeping.  The
            // verifier adds submit_ms + the await step's deliver_ms to get the
            // SDK request->pixels latency without our hashing/dump overhead.
            rec['submit_ms'] = sw.elapsedMilliseconds;
            jobsSubmitted++;
            jobs[name] = job;
            // Mark the result future as observed now: a superseded job may
            // complete with stale before the manifest reaches its await step,
            // and an unobserved errored Future would be an unhandled error.
            // The real await still receives the same error.
            unawaited(job.result.then<void>((_) {}, onError: (Object _) {}));
            jobInput[name] = viewInput[viewName] ?? '';
            rec['name'] = name;
            rec['view'] = viewName;
            rec['prefetch'] = prefetch;
            rec['request'] = requestJson(req);
          case 'cancel':
            final String name = s['job'] as String;
            jobs[name]!.cancel();
            rec['job'] = name;
          case 'cancel_and_await':
            final String name = s['job'] as String;
            final BrowseOwnedJob job = jobs[name]!;
            final Stopwatch cancelWatch = Stopwatch()..start();
            job.cancel();
            rec['job'] = name;
            try {
              final OwnedImageViewResult r = await job.result;
              rec['deliver_ms'] = cancelWatch.elapsedMilliseconds;
              rec['outcome'] = 'delivered';
              rec['width'] = r.width;
              rec['height'] = r.height;
              rec['from_cache'] = r.fromCache;
              rec['decoded_bytes'] = r.decodedBytes;
              rec['output_bytes'] = r.outputBytes;
              rec['terminal_state'] = job.terminalState?.name;
              ownedDelivered++;
              r.dispose();
              ownedReleased++;
            } on ImageSdkException catch (e) {
              rec['deliver_ms'] = cancelWatch.elapsedMilliseconds;
              rec['outcome'] = e.code.name;
              rec['detail'] = e.detail;
            }
            rec['terminal_state'] = job.terminalState?.name;
            rec['cancel_confirm_ms'] = cancelWatch.elapsedMilliseconds;
            jobs.remove(name);
          case 'await':
            final String name = s['job'] as String;
            final BrowseOwnedJob job = jobs[name]!;
            try {
              final OwnedImageViewResult r = await job.result;
              // Deliver time inside this await step, before the verifier
              // hash/dump below: the timing checks use submit_ms + deliver_ms.
              rec['deliver_ms'] = sw.elapsedMilliseconds;
              rec['job'] = name;
              rec['outcome'] = 'delivered';
              rec['width'] = r.width;
              rec['height'] = r.height;
              rec['frame'] = r.frame;
              rec['flags'] = r.flags;
              rec['from_cache'] = r.fromCache;
              rec['generation'] = r.generation;
              rec['decoded_bytes'] = r.decodedBytes;
              rec['working_bytes'] = r.workingBytes;
              rec['output_bytes'] = r.outputBytes;
              rec['cache_bytes'] = r.cacheBytes;
              rec['terminal_state'] = job.terminalState?.name;
              rec['rgba_sha256'] = sha256Hex(r.rgba);
              if (s['dump'] is String) {
                final String dumpPath = resolvePath(s['dump'] as String);
                final File dumpFile = File(dumpPath);
                dumpFile.parent.createSync(recursive: true);
                dumpFile.writeAsBytesSync(r.rgba);
                rec['dump'] = dumpPath;
              }
              ownedDelivered++;
              r.dispose();
              ownedReleased++;
            } on ImageSdkException catch (e) {
              rec['deliver_ms'] = sw.elapsedMilliseconds;
              rec['job'] = name;
              rec['outcome'] = e.code.name;
              rec['detail'] = e.detail;
              rec['terminal_state'] = job.terminalState?.name;
            }
            // Release the job (and with it the delivered Dart-owned raster)
            // so a long replay does not accumulate results in the manifest's
            // job table.
            jobs.remove(name);
          case 'path':
            final String viewName = (s['view'] as String?) ?? activeView!;
            final ImageViewRequest req = requestOf(s);
            final ImageViewPath p = await views[viewName]!.path(req);
            rec['view'] = viewName;
            rec['request'] = requestJson(req);
            rec['path'] = pathJson(p);
          case 'estimate':
            final String viewName = (s['view'] as String?) ?? activeView!;
            final ImageViewRequest req = requestOf(s);
            final ImageViewCost c = await views[viewName]!.estimate(req);
            rec['view'] = viewName;
            rec['request'] = requestJson(req);
            rec['cost'] = <String, dynamic>{
              'frame': c.frame,
              'flags': c.flags,
              'decoded_width': c.decodedWidth,
              'decoded_height': c.decodedHeight,
              'display_width': c.displayWidth,
              'display_height': c.displayHeight,
              'scaled_width': c.scaledWidth,
              'scaled_height': c.scaledHeight,
              'output_width': c.outputWidth,
              'output_height': c.outputHeight,
              'decoded_bytes': c.decodedBytes,
              'working_bytes': c.workingBytes,
              'output_bytes': c.outputBytes,
              'cache_bytes': c.cacheBytes,
            };
          case 'reader_stats':
            final String inputName = s['input'] as String;
            final ImageReaderStats rs = await inputs[inputName]!.readerStats(
              reset: s['reset'] == true,
            );
            rec['input'] = inputName;
            rec['reader'] = readerJson(rs);
          case 'memory_usage':
            final ImageMemoryUsage u = await session.memoryUsage();
            rec['memory'] = memoryJson(u);
            if (u.totalPeak > maxNativePeak) maxNativePeak = u.totalPeak;
          case 'set_memory_budget':
            final int total = intOf(s['totalBytes'], 0);
            await session.setMemoryBudget(total);
            final ImageMemoryUsage u = await session.memoryUsage();
            rec['memory'] = memoryJson(u);
            if (u.totalPeak > maxNativePeak) maxNativePeak = u.totalPeak;
          case 'set_budget':
            await session.setBudget(ImageBudget(
              maxSourceBytes: intOf(s['source'], 0),
              maxDecodedBytes: intOf(s['decoded'], 0),
              maxWorkingBytes: intOf(s['working'], 0),
              maxOutputBytes: intOf(s['output'], 0),
              maxCacheBytes: intOf(s['cache'], 0),
              maxLiveJobs: intOf(s['liveJobs'], 0),
            ));
            final ImageMemoryUsage u = await session.memoryUsage();
            rec['memory'] = memoryJson(u);
            if (u.totalPeak > maxNativePeak) maxNativePeak = u.totalPeak;
          case 'sleep':
            await Future<void>.delayed(
              Duration(milliseconds: intOf(s['ms'], 0)),
            );
            rec['ms_slept'] = intOf(s['ms'], 0);
          case 'drain':
            rec['drained'] = await session.drain(
              timeoutMs: intOf(s['timeoutMs'], 0),
            );
            rec['ok'] = rec['drained'] == true;
          case 'accounting':
            finalAccounting = accountingJson(await session.accounting());
            rec['accounting'] = finalAccounting;
          case 'cache_stats':
            finalCache = cacheJson(await session.cacheStats());
            rec['cache'] = finalCache;
          case 'clear_cache':
            await session.clearCache();
          case 'invalidate_source':
            await session.invalidateSource(intOf(s['tag'], 0));
          case 'invalidate_revision':
            await session.invalidateRevision(intOf(s['revision'], 0));
          case 'close':
            final String what = s['what'] as String? ?? 'session';
            if (what == 'view') {
              final String name = s['name'] as String;
              await views[name]!.close();
              views.remove(name);
            } else if (what == 'input') {
              final String name = s['name'] as String;
              await inputs[name]!.close();
              inputs.remove(name);
            } else {
              await session.close(
                timeoutMs: s['timeoutMs'] is num
                    ? (s['timeoutMs'] as num).toInt()
                    : null,
              );
              sessionClosed = true;
            }
            rec['what'] = what;
            rec['name'] = s['name'];
          default:
            throw FormatException('unknown op "$op"');
        }
      } on ImageSdkException catch (e) {
        final bool expected = _errorMatches(s['expect_error'], e.code.name, e.detail);
        rec['ok'] = expected;
        if (expected) {
          rec['expected_error'] = true;
        } else {
          stepFailures++;
        }
        rec['error'] = <String, dynamic>{
          'code': e.code.name,
          'detail': e.detail,
          'operation': e.operation,
          'message': e.message,
        };
      } on FormatException catch (e) {
        stepFailures++;
        rec['ok'] = false;
        rec['error'] = <String, dynamic>{
          'code': 'format',
          'message': e.message,
        };
      } on FileSystemException catch (e) {
        stepFailures++;
        rec['ok'] = false;
        rec['error'] = <String, dynamic>{'code': 'io', 'message': e.message};
      }
      if (op == 'await' || op == 'cancel_and_await') {
        final Object? expectedOutcome = s['expect_outcome'];
        if (expectedOutcome != null && rec['outcome'] != expectedOutcome) {
          rec['ok'] = false;
          rec['expectation_failed'] =
              'expected outcome $expectedOutcome, got ${rec['outcome']}';
          stepFailures++;
        }
        if (rec['outcome'] != 'delivered' && s['expect_error'] != null) {
          if (!_errorMatches(
            s['expect_error'],
            rec['outcome'] as String?,
            rec['detail'] as String?,
          )) {
            rec['ok'] = false;
            rec['expectation_failed'] = 'expected error ${s['expect_error']}';
            stepFailures++;
          } else {
            rec['expected_error'] = true;
          }
        }
      }
      rec['ms'] = sw.elapsedMilliseconds;
      rec['timer_max_gap_ms'] = stepMaxGap;
      final int rss = ProcessInfo.currentRss;
      rec['rss_bytes'] = rss;
      if (rss > maxRss) maxRss = rss;
      // Per-step reader counters for the input a read-producing step touched
      // (sampled with reset so each step reports only its own traffic).
      String? readerName;
      if (op == 'open_file') {
        readerName = s['name'] as String;
      } else if (op == 'await') {
        readerName = jobInput[s['job'] as String];
      } else if (op == 'path' || op == 'estimate') {
        final String? vn = (s['view'] as String?) ?? activeView;
        if (vn != null) readerName = viewInput[vn];
      }
      if (readerName != null &&
          rec['ok'] != false &&
          inputs.containsKey(readerName)) {
        try {
          rec['reader'] = readerJson(
            await inputs[readerName]!.readerStats(reset: true),
          );
        } on ImageSdkException catch (e) {
          rec['reader_error'] = '${e.code.name}:${e.detail}';
        }
      }
      if (accountingEveryStep && !session.isClosed) {
        try {
          final ImageMemoryUsage u = await session.memoryUsage();
          rec['memory'] = memoryJson(u);
          if (u.totalPeak > maxNativePeak) maxNativePeak = u.totalPeak;
          rec['accounting'] = accountingJson(await session.accounting());
          rec['cache'] = cacheJson(await session.cacheStats());
        } on ImageSdkException catch (e) {
          rec['sample_error'] = '${e.code.name}:${e.detail}';
        }
      }
      steps.add(rec);
    }

    gapTimer.cancel();
    if (!sessionClosed && !session.isClosed) {
      try {
        finalAccounting = accountingJson(await session.accounting());
        finalCache = cacheJson(await session.cacheStats());
      } on ImageSdkException {
        // a step closed the session; no final snapshot
      }
      await session.close();
    }
    totalWatch.stop();

    final Map<String, dynamic> report = <String, dynamic>{
      'library': session.libraryPath,
      'library_sha256': session.librarySha256,
      'abi_version': session.abiVersion,
      'capabilities': session.capabilities.length,
      'manifest': manifestFile.absolute.path,
      'options': opt,
      'steps': steps,
      'summary': <String, dynamic>{
        'steps': steps.length,
        'step_failures': stepFailures,
        'jobs': jobsSubmitted,
        'jobs_outstanding_at_end': jobs.length,
        'delivered': steps
            .where((Map<String, dynamic> s) => s['outcome'] == 'delivered')
            .length,
        'stale': steps
            .where((Map<String, dynamic> s) => s['outcome'] == 'stale')
            .length,
        'cancelled': steps
            .where((Map<String, dynamic> s) => s['outcome'] == 'cancelled')
            .length,
        'failed': steps
            .where((Map<String, dynamic> s) => s['outcome'] == 'failed')
            .length,
        'dart_copy_bytes': session.dartCopyBytes,
        'dart_copy_count': session.dartCopyCount,
        'owned_delivered': ownedDelivered,
        'owned_released': ownedReleased,
        'dart_input_bytes': session.dartInputBytes,
        'total_ms': totalWatch.elapsedMilliseconds,
        'cache_mode': !opt.containsKey('cacheBudget')
            ? 'auto'
            : (((opt['cacheBudget'] as num?)?.toInt() ?? 0) == 0
                ? 'disabled'
                : 'explicit'),
        'cache_budget': (opt['cacheBudget'] as num?)?.toInt(),
        'budget_bytes': appliedBudgetBytes,
        'max_rss_bytes': maxRss,
        'final_rss_bytes': ProcessInfo.currentRss,
        'max_native_total_peak': maxNativePeak,
        'reader_calls': steps.fold<int>(
          0,
          (int a, Map<String, dynamic> r) =>
              a + (((r['reader'] as Map?)?['calls'] as int?) ?? 0),
        ),
        'reader_bytes': steps.fold<int>(
          0,
          (int a, Map<String, dynamic> r) =>
              a + (((r['reader'] as Map?)?['bytes'] as int?) ?? 0),
        ),
      },
      'responsiveness': <String, dynamic>{
        'timer_ms': 2,
        'ticks': ticks,
        'max_gap_ms': maxGap,
        'elapsed_ms': totalWatch.elapsedMilliseconds,
      },
      'process': <String, dynamic>{
        'rss_before_session_bytes': rssBeforeSession,
        'rss_after_session_load_bytes': rssAfterSessionLoad,
        'rss_at_end_bytes': ProcessInfo.currentRss,
        'max_rss_bytes': maxRss,
        'max_native_total_peak_bytes': maxNativePeak,
      },
      'accounting': finalAccounting,
      'cache': finalCache,
    };
    final String json = const JsonEncoder.withIndent(' ').convert(report);
    stdout.writeln(json);
    if (outPath != null) File(outPath).writeAsStringSync('$json\n');
  } catch (e) {
    gapTimer.cancel();
    stderr.writeln('error: workload replay failed: $e');
    try {
      await session.close();
    } catch (_) {}
    exitCode = 1;
  }
}
