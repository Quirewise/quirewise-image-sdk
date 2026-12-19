// qwi_editor - a pure Dart command-line image project editor for the
// Quirewise Image SDK.
//
// It is an ordinary Dart program: the native library is loaded through
// `QuirewiseImageRuntime.load(libraryPath: ...)` from the explicit `--lib`
// path (or the QWI_LIBRARY environment variable), and all file I/O is done
// here with dart:io.  The SDK itself performs no file I/O and never searches
// for a library.
//
// Usage:
//   dart run bin/qwi_editor.dart --lib /path/to/libquirewise_image_sdk.so capabilities
//   dart run bin/qwi_editor.dart --lib ... inspect <project-or-png>
//   dart run bin/qwi_editor.dart --lib ... edit <project-or-png> \
//       [--out edited.png] [--ir edited.qwir] [--encoding text|binary] \
//       [--duplicate-first] [--gray <instance-id>] [--undo]
//   dart run bin/qwi_editor.dart --lib ... demo [--out-dir <directory>]
import 'dart:io';
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';

const String _usage = '''
qwi_editor - Quirewise Image SDK pure Dart CLI editor

Usage:
  qwi_editor --lib <path-to-native-library> <command> [options]

Commands:
  capabilities
      Print native ABI, identity, version, library SHA-256 and capabilities.
  inspect <file>
      Open a PNG, JPEG or QWIR/QWB project (detected from content), print
      instances and canvas size, and render it once.
  edit <file> [options]
      Open a PNG, JPEG or QWIR/QWB project, optionally edit it, then export.
      Options:
        --out <file.png>       write the rendered canvas as PNG
        --jpeg-out <file.jpg>  write the rendered canvas as JPEG (opaque only;
                               any alpha != 255 fails with fidelityLoss)
        --ir <file>            write a self-contained project as QWIR/QWB
        --encoding text|binary IR encoding for --ir (default: text)
        --duplicate-first      duplicate the "first" instance to its right
        --gray <instance-id>   apply grayscale to that instance only
        --crop <x,y,w,h>       crop the canvas to that integer rectangle
        --rotate <1|2|3>       rotate the whole canvas clockwise by 90/180/270
        --scale <num>/<den>    scale the whole canvas by the rational factor
        --undo                 undo the last edit before rendering
  demo [--out-dir <dir>]
      Run the shared-image acceptance sequence (fromRgba, duplicate,
      grayscale, snapshots, IR text/binary reopen, PNG round trip, undo) and
      optionally write the produced artifacts to <dir>.
  help
      Show this help.

The native library path must be given explicitly (--lib or QWI_LIBRARY); there
is no default library name and no fallback path.
''';

const List<int> _pngSignature = <int>[0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A];

class _Options {
  _Options(this.values, this.flags, this.positional);

  final Map<String, String> values;
  final Set<String> flags;
  final List<String> positional;

  static _Options parse(List<String> args, Set<String> valueFlags) {
    final Map<String, String> values = <String, String>{};
    final Set<String> flags = <String>{};
    final List<String> positional = <String>[];
    for (int i = 0; i < args.length; i++) {
      final String arg = args[i];
      if (arg.startsWith('--')) {
        final String name = arg.substring(2);
        if (valueFlags.contains(name)) {
          if (i + 1 >= args.length) {
            throw FormatException('missing value for --$name');
          }
          values[name] = args[++i];
        } else {
          flags.add(name);
        }
      } else {
        positional.add(arg);
      }
    }
    return _Options(values, flags, positional);
  }
}

void _expect(bool condition, String label) {
  if (!condition) {
    throw StateError('check failed: $label');
  }
}

String _describe(ImageInstance instance) =>
    '${instance.id} -> ${instance.resource} at (${instance.x}, ${instance.y}), '
    'order ${instance.order}';

Future<void> _printProject(ImageSnapshot snapshot, String label) async {
  final Raster raster = await snapshot.render();
  print('$label: canvas ${raster.width}x${raster.height}, '
      '${snapshot.instances.length} instance(s), ${raster.rgba.length} RGBA8 bytes');
  for (final ImageInstance instance in snapshot.instanceDetails) {
    print('  ${_describe(instance)}');
  }
}

Future<ImageProject> _openContent(QuirewiseImageRuntime runtime, Uint8List bytes) {
  bool isPng = bytes.length >= 8;
  if (isPng) {
    for (int i = 0; i < 8; i++) {
      if (bytes[i] != _pngSignature[i]) {
        isPng = false;
        break;
      }
    }
  }
  final bool isJpeg = bytes.length >= 2 &&
      bytes[0] == 0xFF &&
      bytes[1] == 0xD8; // JPEG SOI; Image validates the rest
  if (isPng || isJpeg) {
    return runtime.openBytes(bytes);
  }
  final bool isText = bytes.length >= 4 &&
      bytes[0] == 0x71 && // q
      bytes[1] == 0x77 && // w
      bytes[2] == 0x69 && // i
      bytes[3] == 0x72; // r
  return runtime.openIr(bytes, isText ? IrEncoding.text : IrEncoding.binary);
}

Future<void> _writeOutput(String path, Uint8List bytes) async {
  final File file = File(path);
  await file.parent.create(recursive: true);
  await file.writeAsBytes(bytes, flush: true);
  print('wrote $path (${bytes.length} bytes)');
}

Future<ImageSnapshot> _capture(ImageProject project, List<Future<void> Function()> releases) async {
  final ImageSnapshot snapshot = await project.snapshot();
  releases.add(snapshot.close);
  return snapshot;
}

Future<void> _cmdCapabilities(QuirewiseImageRuntime runtime) async {
  print('library:       ${runtime.libraryPath}');
  print('identity:      ${runtime.libraryId}');
  print('abi:           ${runtime.abiVersion}');
  print('version:       ${runtime.versionString}');
  print('sha256:        ${runtime.librarySha256}');
  print('capabilities (${runtime.capabilities.length}):');
  for (final String capability in runtime.capabilities) {
    print('  $capability');
  }
}

Future<void> _cmdInspect(QuirewiseImageRuntime runtime, _Options options) async {
  if (options.positional.length != 2) {
    throw const FormatException('inspect requires exactly one input file');
  }
  final String path = options.positional[1];
  final Uint8List bytes = await File(path).readAsBytes();
  final ImageProject project = await _openContent(runtime, bytes);
  try {
    final ImageSnapshot snapshot = await project.snapshot();
    try {
      await _printProject(snapshot, path);
    } finally {
      await snapshot.close();
    }
  } finally {
    await project.close();
  }
}

Future<void> _cmdEdit(QuirewiseImageRuntime runtime, _Options options) async {
  if (options.positional.length != 2) {
    throw const FormatException('edit requires exactly one input file');
  }
  final String inputPath = options.positional[1];
  final String? outPng = options.values['out'];
  final String? outJpeg = options.values['jpeg-out'];
  final String? outIr = options.values['ir'];
  final String encodingName = options.values['encoding'] ?? 'text';
  if (encodingName != 'text' && encodingName != 'binary') {
    throw const FormatException('--encoding must be "text" or "binary"');
  }
  final IrEncoding encoding = encodingName == 'text' ? IrEncoding.text : IrEncoding.binary;
  final String? grayInstance = options.values['gray'];

  final Uint8List bytes = await File(inputPath).readAsBytes();
  final ImageProject project = await _openContent(runtime, bytes);
  try {
    final ImageSnapshot initial = await project.snapshot();
    try {
      await _printProject(initial, 'input');
    } finally {
      await initial.close();
    }

    if (options.flags.contains('duplicate-first')) {
      final ImageSnapshot current = await project.snapshot();
      final Raster raster;
      try {
        raster = await current.render();
      } finally {
        await current.close();
      }
      final String created = await project.duplicate('first', x: raster.width, y: 0);
      print('duplicated first as $created at (${raster.width}, 0)');
    }
    if (grayInstance != null) {
      await project.apply(grayInstance, ImageOperation.grayscale);
      print('applied grayscale to $grayInstance only');
    }
    final String? cropSpec = options.values['crop'];
    if (cropSpec != null) {
      final List<int> parts = cropSpec.split(',').map(int.tryParse).map((int? v) => v ?? -1).toList();
      if (parts.length != 4) {
        throw const FormatException('--crop expects x,y,width,height');
      }
      await project.crop(x: parts[0], y: parts[1], width: parts[2], height: parts[3]);
      print('cropped canvas to (${parts[0]},${parts[1]}) ${parts[2]}x${parts[3]}');
    }
    final String? rotateSpec = options.values['rotate'];
    if (rotateSpec != null) {
      final int? quarters = int.tryParse(rotateSpec);
      if (quarters == null) {
        throw const FormatException('--rotate expects an integer quarter-turn count');
      }
      await project.rotate(quarterTurns: quarters);
      print('rotated canvas clockwise by ${quarters * 90} degrees');
    }
    final String? scaleSpec = options.values['scale'];
    if (scaleSpec != null) {
      final List<String> parts = scaleSpec.split('/');
      final int? numerator = parts.isNotEmpty ? int.tryParse(parts[0]) : null;
      final int? denominator = parts.length == 2 ? int.tryParse(parts[1]) : null;
      if (numerator == null || denominator == null) {
        throw const FormatException('--scale expects num/den');
      }
      await project.scale(numerator: numerator, denominator: denominator);
      print('scaled canvas by $numerator/$denominator');
    }
    if (options.flags.contains('undo')) {
      await project.undo();
      print('undid the last edit');
    }

    final ImageSnapshot result = await project.snapshot();
    try {
      await _printProject(result, 'result');
      if (outPng != null) {
        await _writeOutput(outPng, await result.encode(ImageOutput.png));
      }
      if (outJpeg != null) {
        await _writeOutput(outJpeg, await result.encode(ImageOutput.jpeg));
      }
      if (outIr != null) {
        await _writeOutput(outIr, await result.saveIr(encoding));
      }
    } finally {
      await result.close();
    }
  } finally {
    await project.close();
  }
}

Future<void> _cmdDemo(QuirewiseImageRuntime runtime, _Options options) async {
  final String? outDir = options.values['out-dir'];
  final List<Future<void> Function()> releases = <Future<void> Function()>[];
  try {
    // Contract-style shared image: one 1x1 red pixel duplicated to (1,0).
    final ImageProject project = await runtime.fromRgba((
      width: 1,
      height: 1,
      rgba: Uint8List.fromList(<int>[255, 0, 0, 255]),
    ));
    releases.add(project.close);
    final String first = (await _capture(project, releases)).instances.single.id;
    final String second = await project.duplicate(first, x: 1, y: 0);
    final ImageSnapshot old = await _capture(project, releases);
    _expect(old.instances.length == 2, 'two instances after duplicate');
    _expect(first != second, 'duplicate got a new id');
    _expect(old.instances[0].resource == old.instances[1].resource, 'initial sharing');
    _expect(old.instances[0].resource == 'source', 'shared resource id');
    final Raster oldPixels = await old.render();
    _expect(_same(oldPixels.rgba, <int>[255, 0, 0, 255, 255, 0, 0, 255]),
        'old snapshot is two red pixels');
    print('PASS initial: $first and $second share "${old.instances[0].resource}"');

    await project.apply(first, ImageOperation.grayscale);
    final ImageSnapshot edited = await _capture(project, releases);
    _expect(edited.instances[0].resource == 'first-gray', 'selected instance rebound');
    _expect(edited.instances[1].resource == 'source', 'other binding preserved');
    _expect(edited.instances[0].resource != edited.instances[1].resource,
        'bindings are distinct after edit');
    final Raster editedPixels = await edited.render();
    _expect(_same(editedPixels.rgba, <int>[77, 77, 77, 255, 255, 0, 0, 255]),
        'left pixel 77 grey, right pixel red');
    print('PASS edited: $first -> first-gray, $second -> source');

    for (final IrEncoding encoding in IrEncoding.values) {
      final Uint8List saved = await edited.saveIr(encoding);
      final ImageProject reopened = await runtime.openIr(saved, encoding);
      releases.add(reopened.close);
      final ImageSnapshot savedSnapshot = await _capture(reopened, releases);
      _expect(savedSnapshot.instances.length == 2, 'IR reopen keeps two instances');
      _expect(savedSnapshot.instances[0].resource != savedSnapshot.instances[1].resource,
          'IR reopen keeps distinct bindings');
      _expect(_same((await savedSnapshot.render()).rgba,
              <int>[77, 77, 77, 255, 255, 0, 0, 255]), 'IR reopen keeps pixels');
      print('PASS ${encoding.name}: save ${saved.length} bytes -> reopen keeps '
          '${savedSnapshot.instanceDetails.map(_describe).join('; ')}');
    }

    final Uint8List png = await edited.encode(ImageOutput.png);
    final ImageProject flat = await runtime.openBytes(png);
    releases.add(flat.close);
    final ImageSnapshot flatSnapshot = await _capture(flat, releases);
    _expect(_same((await flatSnapshot.render()).rgba,
            <int>[77, 77, 77, 255, 255, 0, 0, 255]), 'PNG round trip keeps pixels');
    _expect(flatSnapshot.instances.length == 1, 'PNG flattens placements to one image');
    print('PASS png: ${png.length} bytes encode -> openBytes flattens to one instance');

    await project.undo();
    final ImageSnapshot undone = await _capture(project, releases);
    _expect(undone.instances[0].resource == undone.instances[1].resource,
        'undo restores the shared resource');
    _expect(_same((await undone.render()).rgba,
            <int>[255, 0, 0, 255, 255, 0, 0, 255]), 'undo restores original pixels');
    _expect(_same((await edited.render()).rgba,
            <int>[77, 77, 77, 255, 255, 0, 0, 255]), 'edited snapshot stays immutable');
    print('PASS undo: sharing restored; old snapshots unchanged');

    if (outDir != null) {
      await _writeOutput('$outDir/original-2x1.png', await old.encode(ImageOutput.png));
      await _writeOutput('$outDir/edited-2x1.png', png);
      await _writeOutput('$outDir/edited.qwir', await edited.saveIr(IrEncoding.text));
      await _writeOutput('$outDir/edited.qwb', await edited.saveIr(IrEncoding.binary));
      await _writeOutput('$outDir/flat-2x1.png', png);
      await _writeOutput('$outDir/undone-2x1.png', await undone.encode(ImageOutput.png));
      print('artifacts written to $outDir');
    }
    print('demo: OK (ABI ${runtime.abiVersion}, ${runtime.versionString})');
  } finally {
    for (final Future<void> Function() close in releases.reversed) {
      await close();
    }
  }
}

bool _same(Uint8List actual, List<int> expected) {
  if (actual.length != expected.length) {
    return false;
  }
  for (int i = 0; i < expected.length; i++) {
    if (actual[i] != expected[i]) {
      return false;
    }
  }
  return true;
}

Future<int> _run(List<String> arguments) async {
  // --lib may appear anywhere; parse it first so help/usage still works.
  final _Options options = _Options.parse(
    arguments,
    <String>{'lib', 'out', 'ir', 'encoding', 'gray', 'out-dir', 'jpeg-out', 'crop', 'rotate', 'scale'},
  );
  if (options.positional.isEmpty || options.positional.first == 'help') {
    stdout.write(_usage);
    return 0;
  }
  final String? library = options.values['lib'] ?? Platform.environment['QWI_LIBRARY'];
  if (library == null || library.isEmpty) {
    stderr.writeln('error: pass --lib <path> (or set QWI_LIBRARY); there is no default '
        'library and no fallback');
    return 2;
  }
  final QuirewiseImageRuntime runtime = QuirewiseImageRuntime.load(libraryPath: library);
  try {
    final String command = options.positional.first;
    switch (command) {
      case 'capabilities':
        await _cmdCapabilities(runtime);
      case 'inspect':
        await _cmdInspect(runtime, options);
      case 'edit':
        await _cmdEdit(runtime, options);
      case 'demo':
        await _cmdDemo(runtime, options);
      default:
        stderr.writeln('error: unknown command "$command"');
        stdout.write(_usage);
        return 2;
    }
  } finally {
    await runtime.close();
  }
  return 0;
}

Future<void> main(List<String> arguments) async {
  try {
    exitCode = await _run(arguments);
  } on ImageSdkException catch (error) {
    stderr.writeln('error: ${error.code.name}: ${error.message}'
        '${error.detail.isEmpty ? '' : ' [${error.detail}]'}');
    exitCode = 1;
  } on FormatException catch (error) {
    stderr.writeln('error: ${error.message}');
    exitCode = 2;
  } on StateError catch (error) {
    stderr.writeln('error: ${error.message}');
    exitCode = 1;
  }
}
