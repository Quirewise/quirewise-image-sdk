// qwi_thumbnails - headless thumbnail generator using the Quirewise Image SDK
// read-only browse surface (M6-1).
//
// Pure Dart.  For every input file it opens a browse source by content,
// requests a fit-down NEAREST thumbnail of the selected frame in the given
// box, writes a static RGBA8 PNG and reports the native facts (source path,
// orientation applied, limitations).  Optionally composes a contact sheet.
//
// Usage:
//   qwi_thumbnails --lib <native-library> --out <dir> [options] <file>...
//
// Options:
//   --box <WxH>               thumbnail box (default 256x256; a zero side
//                             takes the other side)
//   --frame <index>           SDK-addressable frame/page index (default 0)
//   --orientation apply|stored  APPLY (default) or STORED pixels
//   --require-alpha-exact     fail inputs whose decoder flattens alpha
//                             (GIF transparency, RGBA TIFF) instead of
//                             returning a result with the limitation set
//   --out <dir>               output directory for <name>.thumb.png
//   --grid <file.png>         write a contact sheet of all thumbnails
//   --columns <n>             contact-sheet columns (default 4)
//   --gap <pixels>            contact-sheet gap (default 4)
//   --json                    print one JSON report instead of text lines
//
// Exit codes: 0 when every input produced a thumbnail, 1 on any per-file or
// load failure, 2 on a usage error.
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';
import 'package:quirewise_image_examples/png_write.dart';

const String _usage =
    '''qwi_thumbnails - Quirewise Image SDK headless thumbnail generator

Usage:
  qwi_thumbnails --lib <native-library> --out <dir> [options] <file>...

Options:
  --box <WxH>               thumbnail box (default 256x256)
  --frame <index>           SDK-addressable frame/page index (default 0)
  --orientation apply|stored  APPLY (default) or STORED pixels
  --require-alpha-exact     reject flattened-alpha inputs (alpha.unsupported)
  --out <dir>               output directory for <name>.thumb.png
  --grid <file.png>         write a contact sheet of all thumbnails
  --columns <n>             contact-sheet columns (default 4)
  --gap <pixels>            contact-sheet gap (default 4)
  --json                    one JSON report on stdout
  --help                    this text
''';

String _limitationText(ImageThumbnail t) => <String>[
  if (t.alphaNotPreserved) 'alpha.not_preserved',
  if (t.colourUnmanaged) 'colour.unmanaged',
  if (t.bitDepthReduced) 'bit_depth.reduced',
].join(' ');

Future<void> main(List<String> args) async {
  exitCode = await _run(args);
}

Future<int> _run(List<String> args) async {
  String? lib;
  String? outDir;
  String? gridPath;
  int boxWidth = 256;
  int boxHeight = 256;
  int frame = 0;
  int columns = 4;
  int gap = 4;
  bool requireAlphaExact = false;
  bool json = false;
  ImageOrientationPolicy orientation = ImageOrientationPolicy.apply;
  final List<String> files = <String>[];

  Never usageError(String message) {
    stderr.writeln('error: $message\n\n$_usage');
    exit(2);
  }

  for (int i = 0; i < args.length; i++) {
    final String a = args[i];
    String next(String option) {
      if (i + 1 >= args.length) usageError('$option requires a value');
      return args[++i];
    }

    switch (a) {
      case '--lib':
        lib = next(a);
      case '--out':
        outDir = next(a);
      case '--grid':
        gridPath = next(a);
      case '--box':
        final List<String> parts = next(a).toLowerCase().split('x');
        if (parts.length != 2) usageError('--box must be WxH');
        boxWidth = int.tryParse(parts[0]) ?? -1;
        boxHeight = int.tryParse(parts[1]) ?? -1;
        if (boxWidth < 0 ||
            boxHeight < 0 ||
            (boxWidth == 0 && boxHeight == 0)) {
          usageError('--box sides must be non-negative and not both zero');
        }
      case '--frame':
        frame = int.tryParse(next(a)) ?? -1;
        if (frame < 0) usageError('--frame must be a non-negative integer');
      case '--orientation':
        switch (next(a)) {
          case 'apply':
            orientation = ImageOrientationPolicy.apply;
          case 'stored':
            orientation = ImageOrientationPolicy.stored;
          default:
            usageError('--orientation must be apply or stored');
        }
      case '--columns':
        columns = int.tryParse(next(a)) ?? 0;
        if (columns <= 0) usageError('--columns must be positive');
      case '--gap':
        gap = int.tryParse(next(a)) ?? -1;
        if (gap < 0) usageError('--gap must be non-negative');
      case '--require-alpha-exact':
        requireAlphaExact = true;
      case '--json':
        json = true;
      case '--help':
      case '-h':
        stdout.write(_usage);
        return 0;
      default:
        if (a.startsWith('--')) usageError('unknown option $a');
        files.add(a);
    }
  }
  lib ??= Platform.environment['QWI_LIBRARY'];
  if (lib == null || lib.isEmpty) {
    usageError('--lib <path> or QWI_LIBRARY is required');
  }
  if (outDir == null || outDir.isEmpty) usageError('--out <dir> is required');
  if (files.isEmpty) usageError('at least one input file is required');

  final QuirewiseImageRuntime runtime;
  try {
    runtime = QuirewiseImageRuntime.load(libraryPath: lib);
  } on ImageSdkException catch (e) {
    stderr.writeln('error: ${e.code.name}: ${e.message}');
    return 1;
  }

  final List<Map<String, dynamic>> report = <Map<String, dynamic>>[];
  final List<({Uint8List rgba, int width, int height, String path})> produced =
      <({Uint8List rgba, int width, int height, String path})>[];
  int failures = 0;
  try {
    for (final String path in files) {
      final Map<String, dynamic> entry = <String, dynamic>{'input': path};
      try {
        final Uint8List bytes = File(path).readAsBytesSync();
        final ImageSourceInfo info = await runtime.probe(bytes);
        entry['detect'] = info.detect.name;
        entry['format'] = info.format;
        if (info.detect != ImageDetection.supported) {
          entry['error'] = <String, dynamic>{
            'code': 'unsupported',
            'detail': info.detect == ImageDetection.knownUnsupported
                ? 'probe.known_unsupported'
                : info.detect == ImageDetection.corrupt
                ? 'probe.corrupt'
                : 'probe.unknown_format',
            'message': 'probe classification ${info.detect.name}',
          };
          failures++;
        } else {
          final ImageInput input = await runtime.openInput(bytes);
          try {
            final ImageThumbnail t = await input.thumbnail(
              boxWidth: boxWidth,
              boxHeight: boxHeight,
              frame: frame,
              orientation: orientation,
              requireAlphaExact: requireAlphaExact,
            );
            final String base = path.replaceAll('\\', '/').split('/').last;
            final String target =
                '$outDir${Platform.pathSeparator}$base.thumb.png';
            await writeRgbaPng(target, t.width, t.height, t.rgba);
            entry.addAll(<String, dynamic>{
              'output': target,
              'width': t.width,
              'height': t.height,
              'frame': t.frame,
              'source': t.source.name,
              'orientation_applied': t.orientationApplied,
              'interpolation': t.interpolation.name,
              'colour_policy': t.colourPolicy.name,
              'limitations': t.limitations,
              'limitations_names': _limitationText(t),
              'decoded_bytes': t.decodedBytes,
              'output_bytes': t.outputBytes,
            });
            produced.add((
              rgba: t.rgba,
              width: t.width,
              height: t.height,
              path: target,
            ));
            if (!json) {
              stdout.writeln(
                '$path -> $target ${t.width}x${t.height} '
                'source=${t.source.name} orientationApplied=${t.orientationApplied} '
                'limitations=[${_limitationText(t)}]',
              );
            }
          } finally {
            await input.close();
          }
        }
      } on ImageSdkException catch (e) {
        failures++;
        entry['error'] = <String, dynamic>{
          'code': e.code.name,
          'detail': e.detail,
          'operation': e.operation,
          'message': e.message,
        };
        if (!json) {
          stderr.writeln(
            'error: $path: ${e.code.name}: ${e.message} [${e.detail}]',
          );
        }
      } on FileSystemException catch (e) {
        failures++;
        entry['error'] = <String, dynamic>{'code': 'io', 'message': '$e'};
        if (!json) stderr.writeln('error: $path: $e');
      }
      report.add(entry);
    }

    String? gridOut;
    if (gridPath != null && produced.isNotEmpty) {
      final int cellW = produced.map((e) => e.width).reduce(math.max);
      final int cellH = produced.map((e) => e.height).reduce(math.max);
      final int cols = math.min(columns, produced.length);
      final int rows = (produced.length + cols - 1) ~/ cols;
      final int gridW = cols * cellW + (cols + 1) * gap;
      final int gridH = rows * cellH + (rows + 1) * gap;
      final Uint8List canvas = Uint8List(gridW * gridH * 4); // transparent gaps
      for (int i = 0; i < produced.length; i++) {
        final int cx = gap + (i % cols) * (cellW + gap);
        final int cy = gap + (i ~/ cols) * (cellH + gap);
        final ({Uint8List rgba, int width, int height, String path}) t =
            produced[i];
        for (int y = 0; y < t.height; y++) {
          canvas.setRange(
            ((cy + y) * gridW + cx) * 4,
            ((cy + y) * gridW + cx + t.width) * 4,
            t.rgba,
            y * t.width * 4,
          );
        }
      }
      await writeRgbaPng(gridPath, gridW, gridH, canvas);
      gridOut = gridPath;
      if (!json) stdout.writeln('grid -> $gridPath ${gridW}x$gridH');
    }

    if (json) {
      stdout.writeln(
        const JsonEncoder.withIndent(' ').convert(<String, dynamic>{
          'library': runtime.libraryPath,
          'library_sha256': runtime.librarySha256,
          'box': <int>[boxWidth, boxHeight],
          'frame': frame,
          'orientation': orientation.name,
          'require_alpha_exact': requireAlphaExact,
          'outputs': report,
          'grid': gridOut,
        }),
      );
    }
    return failures == 0 ? 0 : 1;
  } finally {
    await runtime.close();
  }
}
