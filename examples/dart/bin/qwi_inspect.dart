// qwi_inspect - headless probe / source-info / capability dump for the
// Quirewise Image SDK read-only browse surface (M6-1).
//
// Pure Dart: the native library is loaded from the explicit --lib path (or
// QWI_LIBRARY).  Inputs are classified by content, never by file extension.
//
// Usage:
//   qwi_inspect --lib <native-library> [--json] info <file>...
//   qwi_inspect --lib <native-library> [--json] caps [format ...]
//
// `info` prints the probe classification and parse-only facts for each file
// (and, when the content is supported, the per-index frame/page facts).  It
// never decodes pixels.  Files that fail to open after a supported probe are
// reported with their stable error code/detail and do not stop other files.
//
// `caps` prints the static per-format capability records for the given format
// ids (default: png apng jpg gif webp tiff psd).
//
// Exit codes: 0 when every requested item was handled, 1 on a load/IO/usage
// failure, 2 on a usage error.  A probe verdict of unknown/unsupported/corrupt
// is data, not a process failure.
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';

const String _usage =
    '''qwi_inspect - Quirewise Image SDK probe / capability dump

Usage:
  qwi_inspect --lib <native-library> [--json] info <file>...
  qwi_inspect --lib <native-library> [--json] caps [format ...]

Options:
  --lib <path>   explicit path to the quirewise_image_sdk shared library
                 (QWI_LIBRARY is accepted when --lib is absent)
  --json         print one machine-readable JSON document instead of text

info   classify each file by content (detect: unknown | supported |
       knownUnsupported | corrupt) and print parse-only source and frame facts.
caps   print the static per-format capability record (default ids:
       png apng jpg gif webp tiff psd).
''';

// Bit values of QWI_SOURCE_FLAG_* / QWI_OP_* / QWI_LIMIT_* from the frozen
// browse header (quirewise/image_sdk/qwi_browse.h).  They are part of the
// stable ABI 1 contract, so the example repeats them instead of importing the
// binding's internal constants.
const List<(int, String)> _flagBits = <(int, String)>[
  (1 << 0, 'animated'),
  (1 << 1, 'multi_page'),
  (1 << 2, 'layered'),
  (1 << 3, 'has_cover'),
  (1 << 4, 'has_embedded_thumbnail'),
  (1 << 5, 'orientation_applied'),
  (1 << 6, 'orientation_will_apply'),
  (1 << 7, 'content_tag_known'),
  (1 << 8, 'reader_backed'),
  (1 << 9, 'borrowed_bytes'),
];
const List<(int, String)> _operationBits = <(int, String)>[
  (1 << 0, 'decode.full'),
  (1 << 1, 'decode.frame'),
  (1 << 2, 'timing'),
  (1 << 3, 'thumbnail'),
  (1 << 4, 'orientation'),
  (1 << 5, 'reduced_scale'),
  (1 << 6, 'embedded_thumb'),
  (1 << 7, 'region_native'),
];
const List<(int, String)> _limitationBits = <(int, String)>[
  (1 << 0, 'alpha.not_preserved'),
  (1 << 1, 'colour.unmanaged'),
  (1 << 2, 'bit_depth.reduced'),
];

String _names(int value, List<(int, String)> bits) => <String>[
  for (final (int bit, String name) in bits)
    if ((value & bit) != 0) name,
].join(' ');

String _flagNames(int flags) => _names(flags, _flagBits);

String _operationNames(int operations) => _names(operations, _operationBits);

String _limitationNames(int limitations) =>
    _names(limitations, _limitationBits);

String _hex64(int value) =>
    '0x${value.toUnsigned(64).toRadixString(16).padLeft(16, '0')}';

Map<String, dynamic> _infoJson(ImageSourceInfo i) => <String, dynamic>{
  'detect': i.detect.name,
  'format': i.format,
  'sequence_kind': i.sequenceKind.name,
  'default_role': i.defaultRole.name,
  'stored_width': i.storedWidth,
  'stored_height': i.storedHeight,
  'display_width': i.displayWidth,
  'display_height': i.displayHeight,
  'orientation': i.orientation,
  'bit_depth': i.bitDepth,
  'channels': i.channels,
  'alpha': i.alpha.name,
  'colour_policy': i.colourPolicy.name,
  'frame_count': i.frameCount,
  'animation_frame_count': i.animationFrameCount,
  'page_count': i.pageCount,
  'layer_count': i.layerCount,
  'has_cover': i.hasCover,
  'has_embedded_thumbnail': i.hasEmbeddedThumbnail,
  'flags': i.flags,
  'flags_names': _flagNames(i.flags),
  'operations': i.operations,
  'operations_names': _operationNames(i.operations),
  'limitations': i.limitations,
  'limitations_names': _limitationNames(i.limitations),
  'total_bytes': i.totalBytes,
  'content_tag': _hex64(i.contentTag),
  'content_tag_known': i.contentTagKnown,
  'requested_bytes': i.requestedBytes,
  'read_bytes': i.readBytes,
};

Map<String, dynamic> _frameJson(ImageFrameInfo f) => <String, dynamic>{
  'index': f.index,
  'kind': f.kind.name,
  'x': f.x,
  'y': f.y,
  'width': f.width,
  'height': f.height,
  'display_width': f.displayWidth,
  'display_height': f.displayHeight,
  'delay_ms': f.delayMs,
  'loops': f.loops,
  'has_loop': f.hasLoop,
};

String _infoText(ImageSourceInfo i) {
  final StringBuffer b = StringBuffer();
  b.writeln(
    'detect: ${i.detect.name}   format: ${i.format.isEmpty ? '-' : i.format}   '
    'sequence: ${i.sequenceKind.name}   default role: ${i.defaultRole.name}',
  );
  b.writeln(
    'stored: ${i.storedWidth}x${i.storedHeight}   '
    'display: ${i.displayWidth}x${i.displayHeight}   '
    'orientation: ${i.orientation} (will apply: ${i.orientationWillApply}, '
    'already applied: ${i.orientationApplied})',
  );
  b.writeln(
    'bit depth: ${i.bitDepth}   channels: ${i.channels}   alpha: ${i.alpha.name}   '
    'colour policy: ${i.colourPolicy.name}',
  );
  b.writeln(
    'frames: ${i.frameCount} (animation ${i.animationFrameCount}, '
    'pages ${i.pageCount}, layers ${i.layerCount})   cover: ${i.hasCover}   '
    'embedded thumbnail: ${i.hasEmbeddedThumbnail}',
  );
  b.writeln('operations: ${_operationNames(i.operations)}');
  b.writeln('limitations: ${_limitationNames(i.limitations)}');
  b.writeln(
    'bytes: ${i.totalBytes}   content tag: ${i.contentTagKnown ? _hex64(i.contentTag) : 'n/a'}   '
    'requested: ${i.requestedBytes}   read: ${i.readBytes}',
  );
  return b.toString();
}

String _frameText(ImageFrameInfo f) =>
    'frame ${f.index}: kind=${f.kind.name} rect=(${f.x},${f.y}) '
    '${f.width}x${f.height} canvas=${f.displayWidth}x${f.displayHeight} '
    'delay=${f.delayMs}ms loops=${f.loops} hasLoop=${f.hasLoop}';

Future<void> main(List<String> args) async {
  exitCode = await _run(args);
}

Future<int> _run(List<String> args) async {
  String? lib;
  bool json = false;
  final List<String> rest = <String>[];
  for (int i = 0; i < args.length; i++) {
    final String a = args[i];
    if (a == '--lib') {
      if (i + 1 >= args.length) {
        stderr.writeln('error: --lib requires a path');
        return 2;
      }
      lib = args[++i];
    } else if (a == '--json') {
      json = true;
    } else if (a == '--help' || a == '-h' || a == 'help') {
      stdout.write(_usage);
      return 0;
    } else {
      rest.add(a);
    }
  }
  lib ??= Platform.environment['QWI_LIBRARY'];
  if (lib == null || lib.isEmpty) {
    stderr.write('error: --lib <path> or QWI_LIBRARY is required\n\n$_usage');
    return 2;
  }
  if (rest.isEmpty) {
    stderr.write(_usage);
    return 2;
  }
  final String command = rest.first;
  final List<String> operands = rest.sublist(1);

  final QuirewiseImageRuntime runtime;
  try {
    runtime = QuirewiseImageRuntime.load(libraryPath: lib);
  } on ImageSdkException catch (e) {
    stderr.writeln('error: ${e.code.name}: ${e.message}');
    return 1;
  }

  try {
    if (command == 'info') {
      if (operands.isEmpty) {
        stderr.write(_usage);
        return 2;
      }
      final List<Map<String, dynamic>> jsonFiles = <Map<String, dynamic>>[];
      int failures = 0;
      for (final String path in operands) {
        final Map<String, dynamic> entry = <String, dynamic>{'path': path};
        Uint8List bytes;
        try {
          bytes = File(path).readAsBytesSync();
        } on FileSystemException catch (e) {
          stderr.writeln('error: $path: $e');
          failures++;
          continue;
        }
        try {
          final ImageSourceInfo info = await runtime.probe(bytes);
          entry['probe'] = _infoJson(info);
          final List<Map<String, dynamic>> frames = <Map<String, dynamic>>[];
          final List<ImageFrameInfo> frameObjects = <ImageFrameInfo>[];
          if (info.detect == ImageDetection.supported) {
            try {
              final ImageInput input = await runtime.openInput(bytes);
              try {
                final ImageSourceInfo opened = await input.info();
                entry['opened'] = _infoJson(opened);
                for (int index = 0; index < opened.frameCount; index++) {
                  final ImageFrameInfo frame = await input.frameInfo(index);
                  frames.add(_frameJson(frame));
                  frameObjects.add(frame);
                }
              } finally {
                await input.close();
              }
            } on ImageSdkException catch (e) {
              entry['open_error'] = <String, dynamic>{
                'code': e.code.name,
                'detail': e.detail,
                'operation': e.operation,
                'message': e.message,
              };
            }
          }
          entry['frames'] = frames;
          if (!json) {
            stdout.writeln('== $path');
            stdout.write(_infoText(info));
            if (entry.containsKey('open_error')) {
              stdout.writeln('open error: ${entry['open_error']}');
            }
            for (final ImageFrameInfo f in frameObjects) {
              stdout.writeln('  ${_frameText(f)}');
            }
          }
        } on ImageSdkException catch (e) {
          entry['probe_error'] = <String, dynamic>{
            'code': e.code.name,
            'detail': e.detail,
            'operation': e.operation,
            'message': e.message,
          };
          failures++;
          if (!json) {
            stderr.writeln(
              'error: $path: ${e.code.name}: ${e.message} '
              '[${e.detail}]',
            );
          }
        }
        jsonFiles.add(entry);
      }
      if (json) {
        stdout.writeln(
          const JsonEncoder.withIndent(' ').convert(<String, dynamic>{
            'library': runtime.libraryPath,
            'library_sha256': runtime.librarySha256,
            'abi_version': runtime.abiVersion,
            'version': runtime.versionString,
            'files': jsonFiles,
          }),
        );
      }
      return failures == 0 ? 0 : 1;
    } else if (command == 'caps') {
      final List<String> formats = operands.isEmpty
          ? <String>['png', 'apng', 'jpg', 'gif', 'webp', 'tiff', 'psd']
          : operands;
      final List<Map<String, dynamic>> records = <Map<String, dynamic>>[];
      int failures = 0;
      for (final String format in formats) {
        try {
          final ImageFormatCapabilities caps = runtime.formatCapabilities(
            format,
          );
          records.add(<String, dynamic>{
            'format': caps.format,
            'flags': caps.flags,
            'flags_names': _flagNames(caps.flags),
            'operations': caps.operations,
            'operations_names': _operationNames(caps.operations),
            'limitations': caps.limitations,
            'limitations_names': _limitationNames(caps.limitations),
            'colour_policy': caps.colourPolicy.name,
          });
          if (!json) {
            stdout.writeln(
              '${caps.format}: operations=[${_operationNames(caps.operations)}] '
              'limitations=[${_limitationNames(caps.limitations)}]',
            );
          }
        } on ImageSdkException catch (e) {
          failures++;
          if (!json) {
            stderr.writeln(
              'error: $format: ${e.code.name}: ${e.message} '
              '[${e.detail}]',
            );
          } else {
            records.add(<String, dynamic>{
              'format': format,
              'error': <String, dynamic>{
                'code': e.code.name,
                'detail': e.detail,
              },
            });
          }
        }
      }
      if (json) {
        stdout.writeln(
          const JsonEncoder.withIndent(' ').convert(<String, dynamic>{
            'library': runtime.libraryPath,
            'library_sha256': runtime.librarySha256,
            'formats': records,
          }),
        );
      }
      return failures == 0 ? 0 : 1;
    } else {
      stderr.write('error: unknown command "$command"\n\n$_usage');
      return 2;
    }
  } finally {
    await runtime.close();
  }
}
