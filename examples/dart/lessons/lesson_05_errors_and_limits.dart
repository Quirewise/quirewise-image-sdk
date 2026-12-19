// Lesson 5 - failures are explicit: stable ImageFailure codes, machine detail
// tokens, no half-published results, and a loader that never falls back.
//
// Run:
//   dart run lessons/05_errors_and_limits.dart --lib /path/to/libquirewise_image_sdk.so \
//       [--wrong-lib /path/to/another-library.so]
import 'dart:io';
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';

String _argValue(List<String> args, String flag) {
  final int index = args.indexOf(flag);
  return index >= 0 && index + 1 < args.length ? args[index + 1] : '';
}

String _libraryFromArgs(List<String> args) {
  final String path =
      _argValue(args, '--lib').isNotEmpty ? _argValue(args, '--lib') : (Platform.environment['QWI_LIBRARY'] ?? '');
  if (path.isEmpty) {
    stderr.writeln('usage: dart run lessons/05_errors_and_limits.dart --lib <native library> '
        '[--wrong-lib <non-SDK library>]');
    exit(2);
  }
  return path;
}

void _expect(bool ok, String what) {
  if (!ok) {
    throw StateError('FAILED: $what');
  }
  print('PASS $what');
}

Future<void> main(List<String> args) async {
  // 1. Loader errors are explicit and never fall back to another library.
  final String missingPath =
      '${Directory.systemTemp.path}${Platform.pathSeparator}qwi-definitely-missing.so';
  try {
    QuirewiseImageRuntime.load(libraryPath: missingPath);
    throw StateError('a missing library path must fail');
  } on QuirewiseLibraryLoadException catch (error) {
    _expect(error.code == ImageFailure.io, 'missing explicit path -> ImageFailure.io');
    _expect(error.message.contains('no fallback'), 'message says no fallback is attempted');
  }

  final String wrongLibrary = _argValue(args, '--wrong-lib').isNotEmpty
      ? _argValue(args, '--wrong-lib')
      : (Platform.environment['QWI_WRONG_LIBRARY'] ?? '');
  if (wrongLibrary.isNotEmpty) {
    try {
      QuirewiseImageRuntime.load(libraryPath: wrongLibrary);
      throw StateError('a non-SDK library must be rejected');
    } on QuirewiseIncompatibleLibraryException catch (error) {
      _expect(error.code == ImageFailure.incompatibleLibrary,
          'wrong library -> ImageFailure.incompatibleLibrary');
      _expect(error.message.contains('qwi_abi_version'), 'diagnosis names the missing identity symbol');
    }
  } else {
    print('SKIP wrong-library demo (pass --wrong-lib or set QWI_WRONG_LIBRARY)');
  }

  // 2. Native errors carry a stable code, operation and detail token.
  final QuirewiseImageRuntime runtime =
      QuirewiseImageRuntime.load(libraryPath: _libraryFromArgs(args));
  try {
    try {
      final ImageProject project = await runtime.openBytes(Uint8List.fromList(<int>[1, 2, 3, 4]));
      await project.close();
      throw StateError('non-PNG bytes must be rejected');
    } on ImageSdkException catch (error) {
      _expect(error.code == ImageFailure.unsupported, 'non-PNG input -> unsupported');
      _expect(error.operation == 'qwi_open_bytes', 'operation identifies the native entry point');
      _expect(error.detail == 'png.signature', 'detail token is png.signature');
    }

    final ImageProject project = await runtime.fromRgba((
      width: 1,
      height: 1,
      rgba: Uint8List.fromList(<int>[255, 0, 0, 255]),
    ));
    try {
      try {
        await project.undo();
        throw StateError('empty undo history must be rejected');
      } on ImageSdkException catch (error) {
        _expect(error.code == ImageFailure.state, 'empty undo history -> ImageFailure.state');
        _expect(error.detail == 'undo.empty', 'detail token is undo.empty');
      }
      try {
        await project.duplicate('no-such-instance', x: 0, y: 0);
        throw StateError('unknown instance must be rejected');
      } on ImageSdkException catch (error) {
        _expect(error.code == ImageFailure.notFound, 'unknown instance -> ImageFailure.notFound');
      }
      final ImageSnapshot snapshot = await project.snapshot();
      try {
        // M3: JPEG export is allowed only for fully opaque canvases.
        final Uint8List jpeg = await snapshot.encode(ImageOutput.jpeg);
        _expect(jpeg.isNotEmpty && jpeg[0] == 0xFF && jpeg[1] == 0xD8,
            'opaque canvas -> JPEG succeeds (SOI present)');
        _expect((await snapshot.diagnostics()).opaque, 'opaque diagnostics agree');
      } finally {
        await snapshot.close();
      }
    } finally {
      await project.close();
    }
    await project.close(); // idempotent
    try {
      await project.snapshot();
      throw StateError('closed project must reject operations');
    } on ImageSdkException catch (error) {
      _expect(error.code == ImageFailure.closed, 'closed project -> ImageFailure.closed');
      _expect(error.detail == 'closed.handle', 'detail token closed.handle');
    }
    // A non-opaque canvas is refused for JPEG with fidelityLoss (no silent flattening).
    final ImageProject clearProject = await runtime.fromRgba((
      width: 1,
      height: 1,
      rgba: Uint8List.fromList(<int>[255, 0, 0, 0]),
    ));
    try {
      final ImageSnapshot clearSnapshot = await clearProject.snapshot();
      try {
        try {
          await clearSnapshot.encode(ImageOutput.jpeg);
          throw StateError('non-opaque JPEG must be rejected');
        } on ImageSdkException catch (error) {
          _expect(error.code == ImageFailure.fidelityLoss,
              'non-opaque JPEG -> ImageFailure.fidelityLoss');
          _expect(error.detail == 'encode.jpeg.alpha_not_opaque',
              'detail token encode.jpeg.alpha_not_opaque');
        }
      } finally {
        await clearSnapshot.close();
      }
    } finally {
      await clearProject.close();
    }
  } finally {
    await runtime.close();
  }

  // 3. A small context limit turns oversized work into ImageFailure.tooLarge.
  final QuirewiseImageRuntime tiny =
      QuirewiseImageRuntime.load(libraryPath: _libraryFromArgs(args), limits: const QuirewiseImageLimits(maxDimension: 8));
  try {
    try {
      await tiny.fromRgba((width: 9, height: 1, rgba: Uint8List(36)));
      throw StateError('9x1 exceeds maxDimension 8');
    } on ImageSdkException catch (error) {
      _expect(error.code == ImageFailure.tooLarge, 'over maxDimension -> ImageFailure.tooLarge');
      _expect(error.detail == 'limit.dimension', 'detail token is limit.dimension');
    }
  } finally {
    await tiny.close();
  }
  print('Lesson 5 OK: explicit codes, stable detail tokens and no fallback paths.');
}
