// qwi_browse_workload - headless M6-3 async browse workload replayer.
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
// Exit codes: 0 when the manifest was replayed (job outcomes are recorded),
// 1 on a manifest/load error, 2 usage error.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';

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

  final QuirewiseBrowseSession session;
  try {
    session = await QuirewiseBrowseSession.load(
      libraryPath: lib,
      options: BrowseSessionOptions(
        workers: (opt['workers'] as num?)?.toInt() ?? 1,
        queueDepth: (opt['queueDepth'] as num?)?.toInt() ?? 32,
        prefetch: opt['prefetch'] == true,
        cacheBudget: (opt['cacheBudget'] as num?)?.toInt() ?? 0,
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

  final Map<String, BrowseInput> inputs = <String, BrowseInput>{};
  final Map<String, BrowseView> views = <String, BrowseView>{};
  final Map<String, BrowseJob> jobs = <String, BrowseJob>{};
  final List<Map<String, dynamic>> steps = <Map<String, dynamic>>[];
  String? activeView;
  bool sessionClosed = false;
  int stepFailures = 0;
  Map<String, dynamic>? finalAccounting;
  Map<String, dynamic>? finalCache;
  final Stopwatch totalWatch = Stopwatch()..start();

  // Caller-isolate responsiveness: a 2 ms timer records the largest gap
  // between two ticks while the workload (and any awaited job) runs.
  int ticks = 0;
  int lastTick = 0;
  int maxGap = 0;
  final Timer gapTimer = Timer.periodic(const Duration(milliseconds: 2), (_) {
    final int now = totalWatch.elapsedMilliseconds;
    final int gap = now - lastTick;
    if (gap > maxGap) maxGap = gap;
    lastTick = now;
    ticks++;
  });

  int intOf(Object? v, int fallback) => v is num ? v.toInt() : fallback;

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
            final BrowseJob job = await view.submit(req, prefetch: prefetch);
            jobs[name] = job;
            rec['name'] = name;
            rec['view'] = viewName;
            rec['prefetch'] = prefetch;
            rec['request'] = requestJson(req);
          case 'cancel':
            final String name = s['job'] as String;
            jobs[name]!.cancel();
            rec['job'] = name;
          case 'await':
            final String name = s['job'] as String;
            final BrowseJob job = jobs[name]!;
            try {
              final ImageViewResult r = await job.result;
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
            } on ImageSdkException catch (e) {
              rec['job'] = name;
              rec['outcome'] = e.code.name;
              rec['detail'] = e.detail;
              rec['terminal_state'] = job.terminalState?.name;
            }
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
        stepFailures++;
        rec['ok'] = false;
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
      rec['ms'] = sw.elapsedMilliseconds;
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
        'jobs': jobs.length,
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
        'dart_input_bytes': session.dartInputBytes,
        'total_ms': totalWatch.elapsedMilliseconds,
      },
      'responsiveness': <String, dynamic>{
        'timer_ms': 2,
        'ticks': ticks,
        'max_gap_ms': maxGap,
        'elapsed_ms': totalWatch.elapsedMilliseconds,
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
