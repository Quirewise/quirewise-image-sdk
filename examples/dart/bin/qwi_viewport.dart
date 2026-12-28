// qwi_viewport - headless M6-2 viewport renderer using the Quirewise Image
// SDK read-only view surface (qwi_view_*).
//
// Pure Dart.  For every input file it opens a browse source, creates a view,
// asks the view to estimate the request and renders the whole viewport or one
// tile into a Dart-owned RGBA8 copy, writes a static RGBA8 PNG and reports the
// geometry, the view flags and the byte counters.  With --split it renders
// every tile of an even grid, stitches them, compares the stitch with the
// whole render byte-for-byte and writes the individual tiles as PNGs.
//
// Usage:
//   qwi_viewport --lib <native-library> --out <dir> [options] <file>...
//
// Options:
//   --frame <index>             SDK-addressable frame/page index (default 0)
//   --orientation apply|stored  APPLY (default; display pixels) or STORED
//   --scale <num>/<den>         positive rational scale (default 1/1)
//   --origin <x>,<y>            origin in scaled-display pixels (default 0,0;
//                               may be fractional or negative, Q32.32 floor)
//   --viewport <w>,<h>          viewport in output pixels (default: scaled
//                               display dimensions of the requested frame)
//   --tile <x>,<y>,<w>,<h>      render one tile inside the viewport
//                               (default: the whole viewport)
//   --split <cols>x<rows>       render an even grid of tiles, compare the
//                               stitched result with the whole render and
//                               write the tiles under <name>.tiles/
//   --budget-source <bytes>     context budget cap (0 = default)
//   --budget-decoded <bytes>
//   --budget-working <bytes>
//   --budget-output <bytes>
//   --budget-cache <bytes>
//   --budget-jobs <n>
//   --out <dir>                 output directory (required)
//   --json                      one JSON report on stdout
//   --help                      this text
//
// Exit codes: 0 when every input produced a view, 1 on any per-file or load
// failure, 2 on a usage error.
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';
import 'package:quirewise_image_examples/png_write.dart';

const String _usage =
    '''qwi_viewport - Quirewise Image SDK headless viewport renderer

Usage:
  qwi_viewport --lib <native-library> --out <dir> [options] <file>...

Options:
  --frame <index>              frame/page index (default 0)
  --orientation apply|stored   APPLY (default) or STORED pixels
  --scale <num>/<den>          rational scale (default 1/1)
  --origin <x>,<y>             origin in scaled-display pixels (default 0,0)
  --viewport <w>,<h>           viewport in output pixels (default: scaled dims)
  --tile <x>,<y>,<w>,<h>       render one tile inside the viewport
  --split <cols>x<rows>        render all tiles of an even grid and stitch
  --budget-source <bytes>      context budget cap (0 = default)
  --budget-decoded <bytes>
  --budget-working <bytes>
  --budget-output <bytes>
  --budget-cache <bytes>
  --budget-jobs <n>
  --out <dir>                  output directory (required)
  --json                       one JSON report on stdout
  --help                       this text
''';

List<String> _flagNames(ImageViewResult r) => <String>[
  if (r.nativeRegion) 'native_region',
  if (r.postCrop) 'post_crop',
  if (r.fromCache) 'from_cache',
  if (r.orientationApplied) 'orientation_applied',
  if (r.scaled) 'scaled',
];

List<String> _costFlagNames(ImageViewCost c) => <String>[
  if (c.nativeRegion) 'native_region',
  if (c.postCrop) 'post_crop',
  if (c.fromCache) 'from_cache',
  if (c.orientationApplied) 'orientation_applied',
  if (c.scaled) 'scaled',
];

Map<String, dynamic> _resultJson(ImageViewResult r) => <String, dynamic>{
  'width': r.width,
  'height': r.height,
  'frame': r.frame,
  'flags': r.flags,
  'flags_names': _flagNames(r),
  'generation': r.generation,
  'decoded_bytes': r.decodedBytes,
  'working_bytes': r.workingBytes,
  'output_bytes': r.outputBytes,
  'cache_bytes': r.cacheBytes,
};

Map<String, dynamic> _costJson(ImageViewCost c) => <String, dynamic>{
  'frame': c.frame,
  'flags': c.flags,
  'flags_names': _costFlagNames(c),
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

Future<void> main(List<String> args) async {
  exitCode = await _run(args);
}

Future<int> _run(List<String> args) async {
  String? lib;
  String? outDir;
  int frame = 0;
  ImageOrientationPolicy orientation = ImageOrientationPolicy.apply;
  int scaleNum = 1;
  int scaleDen = 1;
  num originX = 0;
  num originY = 0;
  List<int>? viewport;
  List<int>? tile;
  List<int>? split;
  bool json = false;
  int budgetSource = 0;
  int budgetDecoded = 0;
  int budgetWorking = 0;
  int budgetOutput = 0;
  int budgetCache = 0;
  int budgetJobs = 0;
  bool anyBudget = false;
  final List<String> files = <String>[];

  Never usageError(String message) {
    stderr.writeln('error: $message\n\n$_usage');
    exit(2);
  }

  List<int> parseInts(String text, int count, String option) {
    final List<String> parts = text.split(',');
    if (parts.length != count) {
      usageError('$option needs $count comma-separated integers');
    }
    final List<int> out = <int>[];
    for (final String p in parts) {
      final int? v = int.tryParse(p.trim());
      if (v == null) usageError('$option: "$p" is not an integer');
      out.add(v);
    }
    return out;
  }

  num parseNum(String text, String option) {
    final int? i = int.tryParse(text.trim());
    if (i != null) return i;
    final double? d = double.tryParse(text.trim());
    if (d == null || !d.isFinite) {
      usageError('$option: "$text" is not a number');
    }
    return d;
  }

  int parseNonNegative(String text, String option) {
    final int? v = int.tryParse(text.trim());
    if (v == null || v < 0) {
      usageError('$option must be a non-negative integer');
    }
    return v;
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
      case '--scale':
        final String text = next(a);
        final List<String> parts = text.split('/');
        if (parts.length == 1) {
          final int? n = int.tryParse(parts[0]);
          if (n == null || n <= 0) {
            usageError('--scale: numerator must be a positive integer');
          }
          scaleNum = n;
          scaleDen = 1;
        } else if (parts.length == 2) {
          final int? n = int.tryParse(parts[0]);
          final int? d = int.tryParse(parts[1]);
          if (n == null || d == null || n <= 0 || d <= 0) {
            usageError(
              '--scale must be positive num/den (for example 3/2 or 2)',
            );
          }
          scaleNum = n;
          scaleDen = d;
        } else {
          usageError('--scale must be num/den or a positive integer');
        }
      case '--origin':
        final List<String> parts = next(a).split(',');
        if (parts.length != 2) usageError('--origin needs x,y');
        originX = parseNum(parts[0], '--origin');
        originY = parseNum(parts[1], '--origin');
      case '--viewport':
        viewport = parseInts(next(a), 2, '--viewport');
        if (viewport[0] <= 0 || viewport[1] <= 0) {
          usageError('--viewport sides must be positive');
        }
      case '--tile':
        tile = parseInts(next(a), 4, '--tile');
      case '--split':
        final String text = next(a).toLowerCase();
        final List<String> parts = text.split('x');
        if (parts.length != 2) usageError('--split must be COLSxROWS');
        final int? c = int.tryParse(parts[0]);
        final int? r = int.tryParse(parts[1]);
        if (c == null || r == null || c <= 0 || r <= 0) {
          usageError('--split needs positive COLSxROWS');
        }
        split = <int>[c, r];
      case '--budget-source':
        budgetSource = parseNonNegative(next(a), a);
        anyBudget = true;
      case '--budget-decoded':
        budgetDecoded = parseNonNegative(next(a), a);
        anyBudget = true;
      case '--budget-working':
        budgetWorking = parseNonNegative(next(a), a);
        anyBudget = true;
      case '--budget-output':
        budgetOutput = parseNonNegative(next(a), a);
        anyBudget = true;
      case '--budget-cache':
        budgetCache = parseNonNegative(next(a), a);
        anyBudget = true;
      case '--budget-jobs':
        budgetJobs = parseNonNegative(next(a), a);
        anyBudget = true;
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

  if (tile != null && split != null) {
    usageError('--tile and --split cannot be combined');
  }
  lib ??= Platform.environment['QWI_LIBRARY'];
  if (lib == null || lib.isEmpty) {
    usageError('--lib <path> or QWI_LIBRARY is required');
  }
  if (outDir == null || outDir.isEmpty) usageError('--out <dir> is required');
  if (files.isEmpty) usageError('at least one input file is required');
  Directory(outDir).createSync(recursive: true);

  final QuirewiseImageRuntime runtime;
  try {
    runtime = QuirewiseImageRuntime.load(libraryPath: lib);
  } on ImageSdkException catch (e) {
    stderr.writeln('error: ${e.code.name}: ${e.message}');
    return 1;
  }

  final List<Map<String, dynamic>> report = <Map<String, dynamic>>[];
  int failures = 0;
  try {
    if (anyBudget) {
      try {
        await runtime.setBudget(
          ImageBudget(
            maxSourceBytes: budgetSource,
            maxDecodedBytes: budgetDecoded,
            maxWorkingBytes: budgetWorking,
            maxOutputBytes: budgetOutput,
            maxCacheBytes: budgetCache,
            maxLiveJobs: budgetJobs,
          ),
        );
      } on ImageSdkException catch (e) {
        stderr.writeln(
          'error: budget: ${e.code.name}: ${e.message} [${e.detail}]',
        );
        return 1;
      }
    }

    final int originXQ32 = q32FromPixels(originX);
    final int originYQ32 = q32FromPixels(originY);
    final int originXPx = originXQ32 >> 32;
    final int originYPx = originYQ32 >> 32;

    for (final String path in files) {
      final Map<String, dynamic> entry = <String, dynamic>{'input': path};
      try {
        final Uint8List bytes = File(path).readAsBytesSync();
        final ImageInput input = await runtime.openInput(bytes);
        try {
          final ImageSourceInfo info = await input.info();
          final ImageView view = await input.createView(
            orientation: orientation,
          );
          try {
            final bool apply = orientation == ImageOrientationPolicy.apply;
            final int dw = apply ? info.displayWidth : info.storedWidth;
            final int dh = apply ? info.displayHeight : info.storedHeight;
            final int sw = math.max(
              1,
              (dw * scaleNum + scaleDen ~/ 2) ~/ scaleDen,
            );
            final int sh = math.max(
              1,
              (dh * scaleNum + scaleDen ~/ 2) ~/ scaleDen,
            );
            final int vw = viewport == null ? sw : viewport[0];
            final int vh = viewport == null ? sh : viewport[1];
            entry.addAll(<String, dynamic>{
              'format': info.format,
              'frame': frame,
              'orientation': orientation.name,
              'scale': <int>[scaleNum, scaleDen],
              'origin_px': <int>[originXPx, originYPx],
              'origin_q32': <int>[originXQ32, originYQ32],
              'viewport': <int>[vw, vh],
              'scaled_display': <int>[sw, sh],
            });
            final String base = path.replaceAll('\\', '/').split('/').last;

            ImageViewRequest request(int x, int y, int w, int h) =>
                ImageViewRequest(
                  viewportWidth: vw,
                  viewportHeight: vh,
                  tileX: x,
                  tileY: y,
                  tileWidth: w,
                  tileHeight: h,
                  scaleNumerator: scaleNum,
                  scaleDenominator: scaleDen,
                  originXQ32: originXQ32,
                  originYQ32: originYQ32,
                  frame: frame,
                );

            if (tile != null) {
              final ImageViewRequest req = request(
                tile[0],
                tile[1],
                tile[2],
                tile[3],
              );
              final ImageViewCost cost = await view.estimate(req);
              final ImageViewResult r = await view.render(req);
              final String target =
                  '$outDir${Platform.pathSeparator}$base.tile.png';
              await writeRgbaPng(target, r.width, r.height, r.rgba);
              entry.addAll(<String, dynamic>{
                'mode': 'tile',
                'tile': tile,
                'output': target,
                ..._resultJson(r),
                'estimate': _costJson(cost),
                'estimate_matches_render':
                    cost.outputWidth == r.width &&
                    cost.outputHeight == r.height &&
                    cost.outputBytes == r.outputBytes &&
                    cost.decodedBytes == r.decodedBytes &&
                    cost.workingBytes == r.workingBytes &&
                    cost.flags == r.flags,
              });
              if (!json) {
                stdout.writeln(
                  '$path -> $target ${r.width}x${r.height} frame=${r.frame} '
                  'tile=[${tile.join(',')}] flags=[${_flagNames(r).join(' ')}] gen=${r.generation}',
                );
              }
            } else if (split != null) {
              final int cols = split[0];
              final int rows = split[1];
              if (cols > vw || rows > vh) {
                usageError(
                  '--split ${cols}x$rows does not fit the ${vw}x$vh viewport',
                );
              }
              final ImageViewRequest wholeReq = request(0, 0, 0, 0);
              final ImageViewCost wholeCost = await view.estimate(wholeReq);
              final ImageViewResult whole = await view.render(wholeReq);
              final Uint8List stitched = Uint8List(vw * vh * 4);
              final List<Map<String, dynamic>> tileFacts =
                  <Map<String, dynamic>>[];
              final String tileDir =
                  '$outDir${Platform.pathSeparator}$base.tiles';
              Directory(tileDir).createSync(recursive: true);
              bool allCropsMatch = true;
              for (int r = 0; r < rows; r++) {
                final int y0 = vh * r ~/ rows;
                final int y1 = vh * (r + 1) ~/ rows;
                for (int c = 0; c < cols; c++) {
                  final int x0 = vw * c ~/ cols;
                  final int x1 = vw * (c + 1) ~/ cols;
                  final int tw = x1 - x0;
                  final int th = y1 - y0;
                  final ImageViewResult t = await view.render(
                    request(x0, y0, tw, th),
                  );
                  bool cropMatches = true;
                  for (int y = 0; y < th; y++) {
                    final int dst = ((y0 + y) * vw + x0) * 4;
                    final int src = y * tw * 4;
                    stitched.setRange(dst, dst + tw * 4, t.rgba, src);
                    if (!_sameRange(whole.rgba, dst, t.rgba, src, tw * 4)) {
                      cropMatches = false;
                    }
                  }
                  if (!cropMatches) allCropsMatch = false;
                  final String tilePath =
                      '$tileDir${Platform.pathSeparator}r${r}c$c.png';
                  await writeRgbaPng(tilePath, t.width, t.height, t.rgba);
                  tileFacts.add(<String, dynamic>{
                    'row': r,
                    'col': c,
                    'tile': <int>[x0, y0, tw, th],
                    'output': tilePath,
                    ..._resultJson(t),
                    'matches_whole_crop': cropMatches,
                  });
                }
              }
              final bool stitchedEqualsWhole = _sameBytes(stitched, whole.rgba);
              final String target =
                  '$outDir${Platform.pathSeparator}$base.view.png';
              await writeRgbaPng(target, vw, vh, whole.rgba);
              entry.addAll(<String, dynamic>{
                'mode': 'split',
                'split': <int>[cols, rows],
                'output': target,
                'whole': <String, dynamic>{
                  ..._resultJson(whole),
                  'estimate': _costJson(wholeCost),
                },
                'tiles': tileFacts,
                'all_tile_crops_match_whole': allCropsMatch,
                'stitched_equals_whole': stitchedEqualsWhole,
                'estimate_matches_render':
                    wholeCost.outputWidth == whole.width &&
                    wholeCost.outputHeight == whole.height &&
                    wholeCost.outputBytes == whole.outputBytes &&
                    wholeCost.decodedBytes == whole.decodedBytes &&
                    wholeCost.workingBytes == whole.workingBytes &&
                    wholeCost.flags == whole.flags,
              });
              if (!json) {
                stdout.writeln(
                  '$path -> $target ${whole.width}x${whole.height} frame=${whole.frame} '
                  'split=${cols}x$rows tiles=${tileFacts.length} '
                  'stitched==whole:$stitchedEqualsWhole crops==whole:$allCropsMatch '
                  'flags=[${_flagNames(whole).join(' ')}]',
                );
              }
            } else {
              final ImageViewRequest req = request(0, 0, 0, 0);
              final ImageViewCost cost = await view.estimate(req);
              final ImageViewResult r = await view.render(req);
              final String target =
                  '$outDir${Platform.pathSeparator}$base.view.png';
              await writeRgbaPng(target, r.width, r.height, r.rgba);
              entry.addAll(<String, dynamic>{
                'mode': 'whole',
                'output': target,
                ..._resultJson(r),
                'estimate': _costJson(cost),
                'estimate_matches_render':
                    cost.outputWidth == r.width &&
                    cost.outputHeight == r.height &&
                    cost.outputBytes == r.outputBytes &&
                    cost.decodedBytes == r.decodedBytes &&
                    cost.workingBytes == r.workingBytes &&
                    cost.flags == r.flags,
              });
              if (!json) {
                stdout.writeln(
                  '$path -> $target ${r.width}x${r.height} frame=${r.frame} '
                  'flags=[${_flagNames(r).join(' ')}] gen=${r.generation}',
                );
              }
            }
          } finally {
            await view.close();
          }
        } finally {
          await input.close();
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

    if (json) {
      stdout.writeln(
        const JsonEncoder.withIndent(' ').convert(<String, dynamic>{
          'library': runtime.libraryPath,
          'library_sha256': runtime.librarySha256,
          'request': <String, dynamic>{
            'frame': frame,
            'orientation': orientation.name,
            'scale': <int>[scaleNum, scaleDen],
            'origin_px': <int>[originXPx, originYPx],
            'origin_q32': <int>[originXQ32, originYQ32],
            'viewport': viewport,
            'tile': tile,
            'split': split,
          },
          'budget': anyBudget
              ? <String, dynamic>{
                  'max_source_bytes': budgetSource,
                  'max_decoded_bytes': budgetDecoded,
                  'max_working_bytes': budgetWorking,
                  'max_output_bytes': budgetOutput,
                  'max_cache_bytes': budgetCache,
                  'max_live_jobs': budgetJobs,
                }
              : null,
          'items': report,
        }),
      );
    }
    return failures == 0 ? 0 : 1;
  } finally {
    await runtime.close();
  }
}

bool _sameRange(Uint8List a, int aStart, Uint8List b, int bStart, int length) {
  for (int i = 0; i < length; i++) {
    if (a[aStart + i] != b[bStart + i]) return false;
  }
  return true;
}

bool _sameBytes(Uint8List a, Uint8List b) {
  if (a.length != b.length) return false;
  for (int i = 0; i < a.length; i++) {
    if (a[i] != b[i]) return false;
  }
  return true;
}
