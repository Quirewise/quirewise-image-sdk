// Shared helpers for the Dart FFI test suite.
//
// Every test runs against a real native shared library loaded from an explicit
// path.  Required environment (the runner script sets all of them):
//   QWI_LIBRARY              real quirewise_image_sdk shared library under test
//   QWI_WRONG_LIBRARY        a different library (e.g. libquirewise_ir.so) that
//                            must be rejected by the loader, never used
//   QWI_FAKE_WRONG_ABI       test fake reporting ABI 99
//   QWI_FAKE_WRONG_IDENTITY  test fake reporting the wrong identity string
// Optional:
//   QWI_EXPECT_SHA256        expected SHA-256 of QWI_LIBRARY
//   QWI_FIXTURE_DIR          tests/fixtures (falls back to relative paths)
import 'dart:io';
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';
import 'package:test/test.dart';

/// Reads a required environment variable or fails the calling test loudly.
String requireEnv(String name) {
  final String? value = Platform.environment[name];
  if (value == null || value.isEmpty) {
    throw StateError(
      'Environment variable $name is required for this test suite. '
      'Run tests through tests/scripts/run_dart_tests.sh or set it to the '
      'real artefact path as described in bindings/dart/README.md.',
    );
  }
  return value;
}

String optionalEnv(String name) => Platform.environment[name] ?? '';

/// Absolute path of the real ABI 1 shared library under test.
String libraryPath() => File(requireEnv('QWI_LIBRARY')).absolute.path;

/// Absolute path of a non-SDK library used only for wrong-library rejection.
String wrongLibraryPath() => File(requireEnv('QWI_WRONG_LIBRARY')).absolute.path;

/// Absolute path of the wrong-ABI fake shared object.
String fakeWrongAbiPath() => File(requireEnv('QWI_FAKE_WRONG_ABI')).absolute.path;

/// Absolute path of the wrong-identity fake shared object.
String fakeWrongIdentityPath() =>
    File(requireEnv('QWI_FAKE_WRONG_IDENTITY')).absolute.path;

/// Capability ids published by ABI 1 (only tested features are listed).
const List<String> expectedCapabilities = <String>[
  'open.rgba8',
  'open.png.static8',
  'open.ir.text',
  'open.ir.binary',
  'snapshot.immutable',
  'edit.duplicate',
  'edit.grayscale',
  'edit.undo',
  'render.rgba8',
  'encode.png',
  'save.ir.text',
  'save.ir.binary',
  'open.jpeg',
  'encode.jpeg',
  'edit.crop',
  'edit.rotate',
  'edit.scale',
  'diagnostics.source',
  'diagnostics.encode',
  'render.region',
  'preview.indexed',
  'preview.rows',
  // M6-1 browse capabilities appended by the read-only browse header.
  'probe.info',
  'probe.locatable',
  // M7 appended browse capabilities.
  'probe.locatable.file',
  'reader.stats',
  'thumbnail',
  'orientation.apply',
  'format.capabilities',
  // M6-2 view/budget capabilities appended by the view header.
  'view',
  // M7 appended view/budget capabilities.
  'view.path',
  'view.cache.default',
  'view.scale',
  'view.estimate',
  'view.orientation',
  'budget.set',
  'memory.budget',
  // M6-3 async/cache/accounting capabilities appended by the async header.
  'executor',
  'job.cancel',
  'job.generation',
  'prefetch',
  'cache',
  'accounting',
  'context.shutdown',
  'timeline',
  'png16.decode',
  'png16.encode',
  'png16.edit',
  'loss.decode_report',
  'metadata.read',
  'metadata.edit',
  'apng.write',
];

/// Loads a fresh runtime from the explicit [QWI_LIBRARY] path.
QuirewiseImageRuntime testRuntime({
  QuirewiseImageLimits limits = const QuirewiseImageLimits(),
}) {
  return QuirewiseImageRuntime.load(libraryPath: libraryPath(), limits: limits);
}

/// Verifies the optional QWI_EXPECT_SHA256 pin against the runtime-reported
/// SHA-256 of the loaded file.
void expectLibraryIdentity(QuirewiseImageRuntime runtime) {
  final String expected = optionalEnv('QWI_EXPECT_SHA256').toLowerCase();
  if (expected.isNotEmpty) {
    expect(
      runtime.librarySha256,
      expected,
      reason: 'SHA-256 of ${runtime.libraryPath} does not match QWI_EXPECT_SHA256',
    );
  }
}

/// Absolute path of the committed test fixture directory.
String fixtureDirectory() {
  final String env = optionalEnv('QWI_FIXTURE_DIR');
  if (env.isNotEmpty) {
    final Directory directory = Directory(env);
    if (!directory.existsSync()) {
      throw StateError('QWI_FIXTURE_DIR does not exist: ${directory.absolute.path}');
    }
    return directory.absolute.path;
  }
  for (final String candidate in <String>[
    '../../tests/fixtures',
    'tests/fixtures',
    '../tests/fixtures',
  ]) {
    final Directory directory = Directory(candidate);
    if (directory.existsSync()) {
      return directory.absolute.path;
    }
  }
  throw StateError(
    'fixture directory not found; set QWI_FIXTURE_DIR or run from bindings/dart',
  );
}

/// Reads a committed binary fixture into a fresh Uint8List.
Uint8List readFixture(String name) {
  final File file = File('${fixtureDirectory()}/$name');
  if (!file.existsSync()) {
    throw StateError('fixture not found: ${file.path}');
  }
  return file.readAsBytesSync();
}

/// Builds an opaque-red tight RGBA8 raster (width * height pixels).
Raster redRaster(int width, int height) {
  final Uint8List rgba = Uint8List(width * height * 4);
  for (int i = 0; i < width * height; i++) {
    rgba[i * 4 + 0] = 255;
    rgba[i * 4 + 1] = 0;
    rgba[i * 4 + 2] = 0;
    rgba[i * 4 + 3] = 255;
  }
  return (width: width, height: height, rgba: rgba);
}

/// Renders and returns the pixels plus dimensions, checking tight packing.
Future<({int width, int height, Uint8List rgba})> renderChecked(
  ImageSnapshot snapshot, {
  int? expectedWidth,
  int? expectedHeight,
}) async {
  final Raster raster = await snapshot.render();
  expect(raster.rgba.length, raster.width * raster.height * 4,
      reason: 'render must be tightly packed RGBA8');
  if (expectedWidth != null) {
    expect(raster.width, expectedWidth);
  }
  if (expectedHeight != null) {
    expect(raster.height, expectedHeight);
  }
  return (width: raster.width, height: raster.height, rgba: raster.rgba);
}

/// Reads an RGBA pixel with explicit coordinates from a packed raster.
List<int> pixelAt(Uint8List rgba, int width, int x, int y) {
  final int offset = (y * width + x) * 4;
  return <int>[rgba[offset], rgba[offset + 1], rgba[offset + 2], rgba[offset + 3]];
}

/// Matcher for an [ImageSdkException] with an exact [ImageFailure] code.
Matcher throwsImageFailure(ImageFailure code) => throwsA(
      isA<ImageSdkException>().having((ImageSdkException error) => error.code, 'code', code),
    );
