// qwi_frames - walk animation timelines / pages and optionally render frames.
//
// For each input file:
//   * reports parse facts (frameCount, animationFrameCount, pageCount, hasCover)
//   * animated APNG/GIF/WebP: creates an ImageTimeline and reports timing facts
//     (animation frames only, cover excluded), per-frame delays / start_ms /
//     view_frame_index, and host-clock positions (--positions ms list, and an
//     optional deterministic --step-ms playback simulation)
//   * static / multi-page TIFF: timeline.not_animated is reported and the
//     static frame / page list is walked instead
//   * with --out <dir>: renders every walked frame through the public view
//     API and writes RGBA8 PNG files (timeline frames use viewFrameIndex:
//     animation index + 1 for a separate APNG cover, otherwise equal).
//
// Usage:
//   qwi_frames --lib <native-library> [--json] [--out <dir>]
//              [--positions 0,99,100,750,2250] [--step-ms 50] <file>...
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';
import 'package:quirewise_image_examples/png_write.dart';

const String _usage =
    '''qwi_frames - Quirewise Image SDK M6-4 timeline / frame walker

Usage:
  qwi_frames --lib <native-library> [--json] [--out <dir>]
             [--positions ms,ms,...] [--step-ms <ms>] <file>...

Options:
  --lib <path>       native shared library (or QWI_LIBRARY)
  --json             print one JSON report to stdout
  --out <dir>        write each walked frame as a PNG (and list it in the report)
  --positions <list> comma-separated absolute playback times in milliseconds
  --step-ms <n>      deterministic host-clock playback simulation in steps of n ms
  --help             this text
''';

String _base(String path) {
  final String name = File(path).uri.pathSegments.last;
  final int dot = name.lastIndexOf('.');
  return dot > 0 ? name.substring(0, dot) : name;
}

String _varName(String s) => s.replaceAll(RegExp(r'[^A-Za-z0-9]+'), '_');

Map<String, Object?> _positionJson(ImageTimelinePosition p) =>
    <String, Object?>{
      'animationFrame': p.frameIndex,
      'iteration': p.iteration,
      'localMs': p.localMs,
      'frameLocalMs': p.frameLocalMs,
      'frameDelayMs': p.frameDelayMs,
      'frameStartMs': p.frameStartMs,
      'iterationStartMs': p.iterationStartMs,
    };

Map<String, Object?> _errorJson(ImageSdkException e) => <String, Object?>{
  'code': e.code.name,
  'detail': e.detail,
  'operation': e.operation,
  'message': e.message,
};

Future<Map<String, Object?>> _walkFile(
  String libPath,
  String path,
  List<int> positions,
  int? stepMs,
  Directory? outDir,
) async {
  final Map<String, Object?> report = <String, Object?>{
    'file': path,
    'positions': <Map<String, Object?>>[],
  };
  final QuirewiseImageRuntime runtime = QuirewiseImageRuntime.load(
    libraryPath: libPath,
  );
  try {
    final ImageInput input = await runtime.openInput(
      File(path).readAsBytesSync(),
    );
    final ImageSourceInfo info = await input.info();
    report['format'] = info.format;
    report['source'] = <String, Object?>{
      'displayWidth': info.displayWidth,
      'displayHeight': info.displayHeight,
      'frameCount': info.frameCount,
      'animationFrameCount': info.animationFrameCount,
      'pageCount': info.pageCount,
      'hasCover': info.hasCover,
      'isAnimated': info.isAnimated,
    };
    final ImageView view = await input.createView();

    Future<String?> writeFrame(
      String label,
      int viewFrame,
      int width,
      int height,
      Uint8List rgba,
    ) async {
      if (outDir == null) return null;
      final String file = '${outDir.path}${Platform.pathSeparator}$label.png';
      await writeRgbaPng(file, width, height, rgba);
      return file;
    }

    ImageTimeline? timeline;
    try {
      timeline = await input.timeline();
    } on ImageSdkException catch (e) {
      if (e.code != ImageFailure.unsupported ||
          e.detail != 'timeline.not_animated') {
        rethrow;
      }
      report['timelineError'] = _errorJson(e);
    }

    if (timeline != null) {
      final ImageTimeline tl = timeline;
      final ImageTimelineInfo ti = await tl.info();
      report['animated'] = true;
      report['timeline'] = <String, Object?>{
        'frameCount': ti.frameCount,
        'hasLoop': ti.hasLoop,
        'loops': ti.loops,
        'totalDurationMs': ti.totalDurationMs,
        'isInfinite': ti.isInfinite,
      };
      final List<ImageTimelineFrame> frames = await tl.frames();
      final List<Map<String, Object?>> frameReports = <Map<String, Object?>>[];
      for (final ImageTimelineFrame f in frames) {
        final Map<String, Object?> fr = <String, Object?>{
          'animationFrame': f.frameIndex,
          'viewFrameIndex': f.viewFrameIndex,
          'delayMs': f.delayMs,
          'startMs': f.startMs,
        };
        if (outDir != null) {
          final int w = info.displayWidth;
          final int h = info.displayHeight;
          final ImageViewResult r = await view.render(
            ImageViewRequest(
              viewportWidth: w,
              viewportHeight: h,
              frame: f.viewFrameIndex,
            ),
          );
          final String? file = await writeFrame(
            '${_varName(_base(path))}__anim${f.frameIndex}__view${f.viewFrameIndex}',
            f.viewFrameIndex,
            w,
            h,
            r.rgba,
          );
          fr['rendered'] = file;
          fr['flags'] = r.flags;
        }
        frameReports.add(fr);
      }
      report['frames'] = frameReports;

      final List<int> times = positions.isNotEmpty
          ? positions
          : <int>[0, ...frames.map((f) => f.startMs)];
      final List<Map<String, Object?>> posReports = <Map<String, Object?>>[];
      for (final int t in times) {
        try {
          final ImageTimelinePosition p = await tl.positionAt(t);
          posReports.add(<String, Object?>{
            'timeMs': t,
            'ok': true,
            ..._positionJson(p),
          });
        } on ImageSdkException catch (e) {
          posReports.add(<String, Object?>{
            'timeMs': t,
            'ok': false,
            'error': _errorJson(e),
          });
        }
      }
      // Always report seekIndex positions for every animation frame.
      final List<Map<String, Object?>> seeks = <Map<String, Object?>>[];
      for (int i = 0; i < ti.frameCount; i++) {
        final ImageTimelinePosition p = await tl.seekIndex(i);
        seeks.add(<String, Object?>{
          'index': i,
          'ok': true,
          ..._positionJson(p),
        });
      }
      report['positions'] = posReports;
      report['seekIndex'] = seeks;

      if (stepMs != null && stepMs > 0) {
        final ImagePlayback playback = ImagePlayback(tl);
        final List<Map<String, Object?>> steps = <Map<String, Object?>>[];
        final int? iterations = ti.iterationCount;
        while (true) {
          try {
            final ImageTimelinePosition p = await playback.advance(stepMs);
            steps.add(<String, Object?>{
              'timeMs': playback.elapsedMs,
              'animationFrame': p.frameIndex,
              'iteration': p.iteration,
              'frameLocalMs': p.frameLocalMs,
            });
            if (iterations == null &&
                playback.elapsedMs >= ti.totalDurationMs * 2) {
              break;
            }
            if (steps.length >= 4096) break;
          } on ImageSdkException catch (e) {
            steps.add(<String, Object?>{
              'timeMs': playback.elapsedMs,
              'error': _errorJson(e),
            });
            break;
          }
        }
        report['playback'] = <String, Object?>{
          'stepMs': stepMs,
          'steps': steps,
        };
      }
      await tl.close();
    } else {
      report['animated'] = false;
      // Non-animated: a static default frame or independent TIFF pages; walk
      // the SDK frame index space and render each page at its own display size.
      final List<Map<String, Object?>> frames = <Map<String, Object?>>[];
      for (int i = 0; i < info.frameCount; i++) {
        final ImageFrameInfo f = await input.frameInfo(i);
        final int w = f.displayWidth > 0 ? f.displayWidth : info.displayWidth;
        final int h = f.displayHeight > 0
            ? f.displayHeight
            : info.displayHeight;
        final Map<String, Object?> fr = <String, Object?>{
          'frameIndex': i,
          'viewFrameIndex': i,
          'kind': f.kind.name,
          'width': w,
          'height': h,
          'delayMs': f.delayMs,
        };
        if (outDir != null) {
          final ImageViewResult r = await view.render(
            ImageViewRequest(viewportWidth: w, viewportHeight: h, frame: i),
          );
          final String? file = await writeFrame(
            '${_varName(_base(path))}__frame$i',
            i,
            w,
            h,
            r.rgba,
          );
          fr['rendered'] = file;
          fr['flags'] = r.flags;
        }
        frames.add(fr);
      }
      report['frames'] = frames;
      report['note'] =
          'static or independent pages: no animation timeline (timeline.not_animated)';
    }

    await view.close();
    await input.close();
    report['ok'] = true;
  } on ImageSdkException catch (e) {
    report['ok'] = false;
    report['error'] = _errorJson(e);
  } finally {
    await runtime.close();
  }
  return report;
}

Future<void> main(List<String> args) async {
  String? lib;
  bool json = false;
  String? outPath;
  String? positionsArg;
  int? stepMs;
  final List<String> files = <String>[];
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
      case '--json':
        json = true;
      case '--out':
        outPath = next();
      case '--positions':
        positionsArg = next();
      case '--step-ms':
        stepMs = int.parse(next());
      case '--help':
      case '-h':
        stdout.write(_usage);
        return;
      default:
        if (a.startsWith('--')) {
          stderr.writeln('error: unknown option $a\n$_usage');
          exit(2);
        }
        files.add(a);
    }
  }
  lib ??= Platform.environment['QWI_LIBRARY'];
  if (lib == null || lib.isEmpty) {
    stderr.writeln('error: --lib or QWI_LIBRARY is required\n$_usage');
    exit(2);
  }
  if (files.isEmpty) {
    stderr.writeln('error: at least one input file is required\n$_usage');
    exit(2);
  }
  final List<int> positions =
      positionsArg == null || positionsArg.trim().isEmpty
      ? <int>[]
      : positionsArg.split(',').map((String s) => int.parse(s.trim())).toList();
  final Directory? outDir = outPath == null
      ? null
      : (Directory(outPath)..createSync(recursive: true));

  final List<Map<String, Object?>> reports = <Map<String, Object?>>[];
  bool anyError = false;
  for (final String file in files) {
    final Map<String, Object?> report = await _walkFile(
      lib,
      file,
      positions,
      stepMs,
      outDir,
    );
    reports.add(report);
    if (report['ok'] != true) anyError = true;
  }
  final Map<String, Object?> result = <String, Object?>{
    'library': lib,
    'files': reports,
  };
  if (json) {
    stdout.writeln(const JsonEncoder.withIndent(' ').convert(result));
  } else {
    for (final Map<String, Object?> r in reports) {
      stdout.writeln(
        '${r['file']}: format=${r['format'] ?? '?'} ok=${r['ok']} '
        'animated=${r['animated'] ?? '-'}',
      );
      if (r['timeline'] is Map) {
        final Map<Object?, Object?> t = r['timeline'] as Map;
        stdout.writeln(
          '  timeline: frames=${t['frameCount']} total=${t['totalDurationMs']}ms '
          'loops=${t['loops']} hasLoop=${t['hasLoop']} infinite=${t['isInfinite']}',
        );
      }
      if (r['timelineError'] is Map) {
        final Map<Object?, Object?> e = r['timelineError'] as Map;
        stdout.writeln('  timeline: unsupported (${e['detail']})');
      }
      if (r['frames'] is List) {
        for (final Object? f in (r['frames'] as List)) {
          final Map<Object?, Object?> fr = f as Map;
          final String timing = fr['delayMs'] != null && r['animated'] == true
              ? ' delay=${fr['delayMs']}ms start=${fr['startMs']}ms viewFrame=${fr['viewFrameIndex']}'
              : ' viewFrame=${fr['viewFrameIndex']} kind=${fr['kind']}';
          stdout.writeln(
            '  frame/anim ${fr['animationFrame'] ?? fr['frameIndex']}$timing'
            '${fr['rendered'] != null ? ' → ${fr['rendered']}' : ''}',
          );
        }
      }
      if (r['positions'] is List) {
        for (final Object? p in (r['positions'] as List)) {
          final Map<Object?, Object?> pr = p as Map;
          if (pr['ok'] == true) {
            stdout.writeln(
              '  t=${pr['timeMs']}ms → frame ${pr['animationFrame']} '
              'iteration ${pr['iteration']} local ${pr['localMs']} frameLocal ${pr['frameLocalMs']}',
            );
          } else {
            final Map<Object?, Object?> e = pr['error'] as Map;
            stdout.writeln(
              '  t=${pr['timeMs']}ms → ${e['code']}/${e['detail']}',
            );
          }
        }
      }
      if (r['playback'] is Map) {
        final Map<Object?, Object?> p = r['playback'] as Map;
        final List<Object?> steps = p['steps'] as List;
        stdout.writeln(
          '  playback step=${p['stepMs']}ms: '
          '${steps.map((s) => (s as Map)['error'] != null ? (s['error'] as Map)['detail'] : s['animationFrame']).join(' ')}',
        );
      }
      if (r['error'] != null) {
        final Map<Object?, Object?> e = r['error'] as Map;
        stdout.writeln('  error: ${e['code']}/${e['detail']}: ${e['message']}');
      }
    }
  }
  if (anyError) exitCode = 1;
}
