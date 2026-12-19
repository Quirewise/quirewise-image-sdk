// Real-library M3 tests: JPEG import/export through Image's public pixels API,
// opaque-only JPEG rule, loss/metadata/orientation diagnostics and failure
// isolation.  Fixtures are committed under tests/fixtures (generated at
// development time by tests/tools/gen_jpeg_fixtures.py; Pillow is not a
// runtime or test dependency).
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';
import 'package:test/test.dart';

import 'support.dart';

const List<List<int>> _pattern = <List<int>>[
  <int>[255, 0, 0], <int>[0, 255, 0], <int>[0, 0, 255], <int>[255, 255, 0],
  <int>[0, 0, 0], <int>[255, 255, 255], <int>[128, 128, 128], <int>[10, 20, 30],
  <int>[200, 100, 50], <int>[50, 100, 200], <int>[30, 200, 100], <int>[240, 220, 200],
];

bool _near(int actual, int expected, int tolerance) =>
    (actual - expected).abs() <= tolerance;

Future<({int width, int height, Uint8List rgba})> _render(ImageSnapshot s) async {
  final Raster raster = await s.render();
  return (width: raster.width, height: raster.height, rgba: raster.rgba);
}

Future<ImageSnapshot> _snap(ImageProject p) => p.snapshot();

Future<void> _expectOpenError(QuirewiseImageRuntime runtime, String fixture,
    ImageFailure code, String detail) async {
  final Uint8List bytes = readFixture(fixture);
  try {
    final ImageProject project = await runtime.openBytes(bytes);
    await project.close();
    fail('$fixture must be rejected');
  } on ImageSdkException catch (error) {
    expect(error, isA<ImageSdkError>(), reason: fixture);
    expect(error.code, code, reason: '$fixture: ${error.message}');
    expect(error.operation, 'qwi_open_bytes', reason: fixture);
    expect(error.detail, detail, reason: '$fixture: ${error.message}');
    expect(error.message, isNotEmpty);
  }
}

/// True when the JPEG has SOI/EOI, a frame and scan header, and no APP1..APP15
/// or COM metadata segments (APP0 JFIF is the codec's own header).
bool _jpegMetadataFree(Uint8List data) {
  if (data.length < 4 || data[0] != 0xFF || data[1] != 0xD8) {
    return false;
  }
  if (data[data.length - 2] != 0xFF || data[data.length - 1] != 0xD9) {
    return false;
  }
  int position = 2;
  bool sawSof = false;
  bool sawSos = false;
  while (position + 2 <= data.length) {
    if (data[position] != 0xFF) {
      return false;
    }
    while (position < data.length && data[position] == 0xFF) {
      position++;
    }
    if (position >= data.length) {
      return false;
    }
    final int marker = data[position++];
    if (marker == 0xD9) {
      return sawSof && sawSos;
    }
    if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) {
      continue;
    }
    if (position + 2 > data.length || marker == 0xD8) {
      return false;
    }
    final int length = (data[position] << 8) | data[position + 1];
    if (length < 2 || length > data.length - position) {
      return false;
    }
    if ((marker >= 0xE1 && marker <= 0xEF) || marker == 0xFE) {
      return false; // EXIF/ICC/XMP or COM would be metadata
    }
    if (marker == 0xDA) {
      sawSos = true;
      break;
    }
    if (marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC) {
      sawSof = true;
    }
    position += length;
  }
  return sawSof && sawSos;
}

void main() {
  group('JPEG import', () {
    late QuirewiseImageRuntime runtime;

    setUp(() {
      runtime = testRuntime();
    });

    tearDown(() async {
      await runtime.close();
    });

    test('baseline JPEG opens as one opaque RGBA8 instance with lossy provenance', () async {
      final ImageProject project = await runtime.openBytes(readFixture('jpeg-rgb-4x3.jpg'));
      try {
        final ImageSnapshot s = await _snap(project);
        try {
          expect(s.instances, hasLength(1));
          expect(s.instances.single.id, 'first');
          expect(s.instances.single.resource, 'source');
          expect(s.instanceDetails.single.order, 0);

          final SnapshotDiagnostics d = await s.diagnostics();
          expect(d.source, ImageSource.jpeg);
          expect(d.lossySource, isTrue);
          expect(d.metadataDiscarded, isFalse); // baseline fixture has APP0 only
          expect(d.exifOrientationPresent, isFalse);
          expect(d.exifOrientation, 0);
          expect(d.opaque, isTrue);

          final ({int width, int height, Uint8List rgba}) r = await _render(s);
          expect(r.width, 4);
          expect(r.height, 3);
          expect(r.rgba.length, 48);
          for (int y = 0; y < 3; y++) {
            for (int x = 0; x < 4; x++) {
              final int o = (y * 4 + x) * 4;
              final List<int> src = _pattern[y * 4 + x];
              expect(r.rgba[o + 3], 255, reason: 'JPEG pixels are opaque at ($x,$y)');
              expect(_near(r.rgba[o], src[0], 12), isTrue, reason: 'R at ($x,$y): ${r.rgba[o]} vs ${src[0]}');
              expect(_near(r.rgba[o + 1], src[1], 12), isTrue, reason: 'G at ($x,$y): ${r.rgba[o + 1]} vs ${src[1]}');
              expect(_near(r.rgba[o + 2], src[2], 12), isTrue, reason: 'B at ($x,$y): ${r.rgba[o + 2]} vs ${src[2]}');
            }
          }
        } finally {
          await s.close();
        }
      } finally {
        await project.close();
      }
    });

    test('greyscale JPEG expands to opaque grey RGBA8', () async {
      final ImageProject project = await runtime.openBytes(readFixture('jpeg-gray-2x2.jpg'));
      try {
        final ImageSnapshot s = await _snap(project);
        try {
          final SnapshotDiagnostics d = await s.diagnostics();
          expect(d.source, ImageSource.jpeg);
          expect(d.lossySource, isTrue);
          expect(d.opaque, isTrue);
          final ({int width, int height, Uint8List rgba}) r = await _render(s);
          expect(r.width, 2);
          expect(r.height, 2);
          const List<int> expected = <int>[0, 80, 160, 255];
          for (int i = 0; i < 4; i++) {
            final int o = i * 4;
            expect(r.rgba[o], r.rgba[o + 1]);
            expect(r.rgba[o + 1], r.rgba[o + 2]);
            expect(r.rgba[o + 3], 255);
            expect(_near(r.rgba[o], expected[i], 8), isTrue,
                reason: 'grey pixel $i is ${r.rgba[o]}, expected ~${expected[i]}');
          }
        } finally {
          await s.close();
        }
      } finally {
        await project.close();
      }
    });

    test('EXIF orientation is never applied; metadata and orientation are reported', () async {
      // Baseline (no EXIF) decoded pixels are the reference for the metadata-only variants.
      late Uint8List baseline;
      {
        final ImageProject p = await runtime.openBytes(readFixture('jpeg-rgb-4x3.jpg'));
        try {
          final ImageSnapshot s = await _snap(p);
          try {
            baseline = (await _render(s)).rgba;
          } finally {
            await s.close();
          }
        } finally {
          await p.close();
        }
      }

      // Orientation=6 (would mean rotate 90 CW): pixels and 4x3 dimensions are unchanged.
      {
        final ImageProject p = await runtime.openBytes(readFixture('jpeg-exif-orient6-4x3.jpg'));
        try {
          final ImageSnapshot s = await _snap(p);
          try {
            final SnapshotDiagnostics d = await s.diagnostics();
            expect(d.source, ImageSource.jpeg);
            expect(d.lossySource, isTrue);
            expect(d.exifOrientation, 6);
            expect(d.exifOrientationPresent, isTrue);
            expect(d.metadataDiscarded, isTrue);
            expect(d.opaque, isTrue);
            final ({int width, int height, Uint8List rgba}) r = await _render(s);
            expect(r.width, 4, reason: 'stored orientation retained; rotation is never applied');
            expect(r.height, 3);
            expect(r.rgba, baseline);
          } finally {
            await s.close();
          }
        } finally {
          await p.close();
        }
      }

      // Orientation=1: raw tag reported, no "would need transform" flag; EXIF still discarded.
      {
        final ImageProject p = await runtime.openBytes(readFixture('jpeg-exif-orient1-4x3.jpg'));
        try {
          final ImageSnapshot s = await _snap(p);
          try {
            final SnapshotDiagnostics d = await s.diagnostics();
            expect(d.exifOrientation, 1);
            expect(d.exifOrientationPresent, isFalse);
            expect(d.metadataDiscarded, isTrue);
            expect((await _render(s)).rgba, baseline);
          } finally {
            await s.close();
          }
        } finally {
          await p.close();
        }
      }

      // XMP (APP1, non-EXIF): metadata discarded, no EXIF orientation.
      {
        final ImageProject p = await runtime.openBytes(readFixture('jpeg-xmp-4x3.jpg'));
        try {
          final ImageSnapshot s = await _snap(p);
          try {
            final SnapshotDiagnostics d = await s.diagnostics();
            expect(d.exifOrientation, 0);
            expect(d.exifOrientationPresent, isFalse);
            expect(d.metadataDiscarded, isTrue);
            expect(d.lossySource, isTrue);
            expect((await _render(s)).rgba, baseline);
          } finally {
            await s.close();
          }
        } finally {
          await p.close();
        }
      }

      // Progressive JPEG is accepted when Image decodes it; same opaque lossy provenance.
      {
        final ImageProject p = await runtime.openBytes(readFixture('jpeg-progressive-4x3.jpg'));
        try {
          final ImageSnapshot s = await _snap(p);
          try {
            final SnapshotDiagnostics d = await s.diagnostics();
            expect(d.source, ImageSource.jpeg);
            expect(d.lossySource, isTrue);
            expect(d.opaque, isTrue);
            expect(d.exifOrientation, 0);
            expect(d.metadataDiscarded, isFalse);
            final ({int width, int height, Uint8List rgba}) r = await _render(s);
            expect(r.width, 4);
            expect(r.height, 3);
            for (int y = 0; y < 3; y++) {
              for (int x = 0; x < 4; x++) {
                final int o = (y * 4 + x) * 4;
                final List<int> src = _pattern[y * 4 + x];
                expect(r.rgba[o + 3], 255);
                expect(_near(r.rgba[o], src[0], 16), isTrue);
                expect(_near(r.rgba[o + 1], src[1], 16), isTrue);
                expect(_near(r.rgba[o + 2], src[2], 16), isTrue);
              }
            }
          } finally {
            await s.close();
          }
        } finally {
          await p.close();
        }
      }
    });

    test('malformed, truncated and unsupported JPEGs are rejected without touching existing state', () async {
      final ImageProject project = await runtime.openBytes(readFixture('jpeg-rgb-4x3.jpg'));
      try {
        final ImageSnapshot before = await _snap(project);
        try {
          final ({int width, int height, Uint8List rgba}) pixelsBefore = await _render(before);

          await _expectOpenError(runtime, 'jpeg-truncated-scan.jpg', ImageFailure.malformed, 'jpeg.decode');
          await _expectOpenError(runtime, 'jpeg-truncated-header.jpg', ImageFailure.malformed, 'jpeg.header');
          await _expectOpenError(runtime, 'jpeg-soi-only.jpg', ImageFailure.malformed, 'jpeg.header');
          await _expectOpenError(runtime, 'jpeg-zero-dims.jpg', ImageFailure.malformed, 'jpeg.header');
          await _expectOpenError(runtime, 'jpeg-corrupt-scan.jpg', ImageFailure.malformed, 'jpeg.decode');
          await _expectOpenError(runtime, 'jpeg-bad-precision.jpg', ImageFailure.unsupported, 'jpeg.precision');
          await _expectOpenError(runtime, 'not-a-png.bin', ImageFailure.unsupported, 'png.signature');

          // Empty input is malformed, not an unsupported format.
          try {
            await runtime.openBytes(Uint8List(0));
            fail('empty input must be rejected');
          } on ImageSdkException catch (error) {
            expect(error.code, ImageFailure.malformed);
            expect(error.detail, 'input.empty');
          }

          // The pre-existing project and snapshot are untouched.
          final ImageSnapshot after = await _snap(project);
          try {
            final ({int width, int height, Uint8List rgba}) pixelsAfter = await _render(after);
            expect(pixelsAfter.width, pixelsBefore.width);
            expect(pixelsAfter.height, pixelsBefore.height);
            expect(pixelsAfter.rgba, pixelsBefore.rgba);
            expect((await before.diagnostics()).opaque, isTrue);
          } finally {
            await after.close();
          }
        } finally {
          await before.close();
        }
      } finally {
        await project.close();
      }
    });

    test('context limits reject oversized JPEG input before a project is published', () async {
      {
        final QuirewiseImageRuntime limited =
            testRuntime(limits: const QuirewiseImageLimits(maxDimension: 3));
        try {
          await _expectOpenError(limited, 'jpeg-rgb-4x3.jpg', ImageFailure.tooLarge, 'limit.dimension');
        } finally {
          await limited.close();
        }
      }
      {
        final QuirewiseImageRuntime limited =
            testRuntime(limits: const QuirewiseImageLimits(maxPixels: 8));
        try {
          await _expectOpenError(limited, 'jpeg-rgb-4x3.jpg', ImageFailure.tooLarge, 'limit.pixels');
        } finally {
          await limited.close();
        }
      }
      {
        final QuirewiseImageRuntime limited =
            testRuntime(limits: const QuirewiseImageLimits(maxEncodedBytes: 200));
        try {
          await _expectOpenError(limited, 'jpeg-rgb-4x3.jpg', ImageFailure.tooLarge, 'input.too_large');
        } finally {
          await limited.close();
        }
      }
      // Exact boundary (dimension 4, pixels 12) succeeds.
      final QuirewiseImageRuntime exact = testRuntime(
          limits: const QuirewiseImageLimits(maxDimension: 4, maxPixels: 12));
      try {
        final ImageProject p = await exact.openBytes(readFixture('jpeg-rgb-4x3.jpg'));
        await p.close();
      } finally {
        await exact.close();
      }
    });
  });

  group('JPEG export and diagnostics', () {
    late QuirewiseImageRuntime runtime;

    setUp(() {
      runtime = testRuntime();
    });

    tearDown(() async {
      await runtime.close();
    });

    test('opaque canvas encodes deterministically to metadata-free JPEG and decodes back lossily', () async {
      final Uint8List red = Uint8List(16 * 16 * 4);
      for (int i = 0; i < 16 * 16; i++) {
        red[i * 4] = 255;
        red[i * 4 + 3] = 255;
      }
      final ImageProject project = await runtime.fromRgba((width: 16, height: 16, rgba: red));
      try {
        final ImageSnapshot s = await _snap(project);
        try {
          final SnapshotDiagnostics d = await s.diagnostics();
          expect(d.source, ImageSource.rgba8);
          expect(d.opaque, isTrue);
          expect(d.lossySource, isFalse);

          final Uint8List jpeg1 = await s.encode(ImageOutput.jpeg);
          final Uint8List jpeg2 = await s.encode(ImageOutput.jpeg);
          expect(jpeg1, jpeg2, reason: 'JPEG encoding is deterministic for one snapshot');
          expect(jpeg1.length, greaterThan(100));
          expect(jpeg1.sublist(0, 2), <int>[0xFF, 0xD8]);
          expect(jpeg1.sublist(jpeg1.length - 2), <int>[0xFF, 0xD9]);
          expect(_jpegMetadataFree(jpeg1), isTrue,
              reason: 'no EXIF/ICC/XMP/COM segments are written');

          // PNG remains available and lossless on the same snapshot.
          final Uint8List png = await s.encode(ImageOutput.png);
          final ImageProject fromPng = await runtime.openBytes(png);
          try {
            final ImageSnapshot ps = await _snap(fromPng);
            try {
              final ({int width, int height, Uint8List rgba}) pr = await _render(ps);
              expect(pr.rgba, red);
            } finally {
              await ps.close();
            }
          } finally {
            await fromPng.close();
          }

          // Decode the exported JPEG through the SDK: lossy but opaque, near red.
          final ImageProject reopened = await runtime.openBytes(jpeg1);
          try {
            final ImageSnapshot rs = await _snap(reopened);
            try {
              final SnapshotDiagnostics rd = await rs.diagnostics();
              expect(rd.source, ImageSource.jpeg);
              expect(rd.lossySource, isTrue);
              expect(rd.opaque, isTrue);
              expect(rd.exifOrientation, 0);
              expect(rd.metadataDiscarded, isFalse);
              final ({int width, int height, Uint8List rgba}) r = await _render(rs);
              expect(r.width, 16);
              expect(r.height, 16);
              for (int i = 0; i < 16 * 16; i++) {
                final int o = i * 4;
                expect(r.rgba[o + 3], 255);
                expect(r.rgba[o], greaterThanOrEqualTo(240), reason: 'R at pixel $i');
                expect(r.rgba[o + 1], lessThanOrEqualTo(12), reason: 'G at pixel $i');
                expect(r.rgba[o + 2], lessThanOrEqualTo(12), reason: 'B at pixel $i');
              }
            } finally {
              await rs.close();
            }
          } finally {
            await reopened.close();
          }
        } finally {
          await s.close();
        }
      } finally {
        await project.close();
      }
    });

    test('JPEG export works for opaque PNG and opaque IR projects', () async {
      // rgb-2x1.png has alpha 255 on both pixels.
      {
        final ImageProject p = await runtime.openBytes(readFixture('rgb-2x1.png'));
        try {
          final ImageSnapshot s = await _snap(p);
          try {
            final SnapshotDiagnostics d = await s.diagnostics();
            expect(d.source, ImageSource.png);
            expect(d.opaque, isTrue);
            final Uint8List jpeg = await s.encode(ImageOutput.jpeg);
            expect(jpeg.sublist(0, 2), <int>[0xFF, 0xD8]);
            final ImageProject rp = await runtime.openBytes(jpeg);
            try {
              final ImageSnapshot rs = await _snap(rp);
              try {
                expect((await rs.diagnostics()).source, ImageSource.jpeg);
                final ({int width, int height, Uint8List rgba}) r = await _render(rs);
                expect(r.width, 2);
                expect(r.height, 1);
                expect(r.rgba[3], 255);
                expect(r.rgba[7], 255);
              } finally {
                await rs.close();
              }
            } finally {
              await rp.close();
            }
          } finally {
            await s.close();
          }
        } finally {
          await p.close();
        }
      }
      // Host IR fixture: 32x16 fully opaque, two shared placements.
      for (final IrEncoding encoding in IrEncoding.values) {
        final Uint8List bytes = encoding == IrEncoding.text
            ? readFixture('host-32x16.qwir')
            : readFixture('host-32x16.qwb');
        final ImageProject p = await runtime.openIr(bytes, encoding);
        try {
          final ImageSnapshot s = await _snap(p);
          try {
            final SnapshotDiagnostics d = await s.diagnostics();
            expect(d.opaque, isTrue);
            expect(d.source, encoding == IrEncoding.text ? ImageSource.irText : ImageSource.irBinary);
            final Uint8List jpeg = await s.encode(ImageOutput.jpeg);
            expect(jpeg.length, greaterThan(100));
            final ImageProject rp = await runtime.openBytes(jpeg);
            try {
              final ImageSnapshot rs = await _snap(rp);
              try {
                final ({int width, int height, Uint8List rgba}) r = await _render(rs);
                expect(r.width, 32);
                expect(r.height, 16);
                for (int i = 0; i < 32 * 16; i++) {
                  expect(r.rgba[i * 4 + 3], 255);
                  expect(r.rgba[i * 4], greaterThanOrEqualTo(235));
                  expect(r.rgba[i * 4 + 1], lessThanOrEqualTo(15));
                  expect(r.rgba[i * 4 + 2], lessThanOrEqualTo(15));
                }
              } finally {
                await rs.close();
              }
            } finally {
              await rp.close();
            }
          } finally {
            await s.close();
          }
        } finally {
          await p.close();
        }
      }
    });

    test('non-opaque canvases fail with fidelityLoss; nothing is flattened or premultiplied', () async {
      // Transparent PNG: alphas 0, 64, 128, 255 -> rejected at pixel with alpha 0.
      {
        final ImageProject p = await runtime.openBytes(readFixture('transparent-2x2.png'));
        try {
          final ImageSnapshot s = await _snap(p);
          try {
            final Raster before = await s.render();
            final SnapshotDiagnostics d = await s.diagnostics();
            expect(d.source, ImageSource.png);
            expect(d.opaque, isFalse);
            try {
              await s.encode(ImageOutput.jpeg);
              fail('non-opaque canvas must be rejected for JPEG');
            } on ImageSdkException catch (error) {
              expect(error.code, ImageFailure.fidelityLoss);
              expect(error.operation, 'qwi_encode');
              expect(error.detail, 'encode.jpeg.alpha_not_opaque');
              expect(error.message, contains('alpha 0'));
              expect(error.message, contains('never dropped'));
              expect(error.message, contains('(0, 0)'));
            }
            // Snapshot unchanged; PNG still exact.
            final Raster after = await s.render();
            expect(after.rgba, before.rgba);
            final Uint8List png = await s.encode(ImageOutput.png);
            final ImageProject flat = await runtime.openBytes(png);
            try {
              final ImageSnapshot fs = await _snap(flat);
              try {
                expect((await _render(fs)).rgba, before.rgba);
              } finally {
                await fs.close();
              }
            } finally {
              await flat.close();
            }
          } finally {
            await s.close();
          }
        } finally {
          await p.close();
        }
      }

      // Alpha 254 at (1, 0) is enough to refuse JPEG; the message pinpoints it.
      {
        final ImageProject p = await runtime.fromRgba((
          width: 2,
          height: 2,
          rgba: Uint8List.fromList(<int>[
            255, 0, 0, 255, 0, 255, 0, 254,
            0, 0, 255, 255, 10, 20, 30, 255,
          ]),
        ));
        try {
          final ImageSnapshot s = await _snap(p);
          try {
            expect((await s.diagnostics()).opaque, isFalse);
            try {
              await s.encode(ImageOutput.jpeg);
              fail('alpha 254 must be rejected for JPEG');
            } on ImageSdkException catch (error) {
              expect(error.code, ImageFailure.fidelityLoss);
              expect(error.detail, 'encode.jpeg.alpha_not_opaque');
              expect(error.message, contains('(1, 0)'));
              expect(error.message, contains('alpha 254'));
            }
          } finally {
            await s.close();
          }
        } finally {
          await p.close();
        }
      }

      // Fully transparent single pixel: alpha 0 rejected.
      {
        final ImageProject p = await runtime.fromRgba((
          width: 1,
          height: 1,
          rgba: Uint8List.fromList(<int>[255, 0, 0, 0]),
        ));
        try {
          final ImageSnapshot s = await _snap(p);
          try {
            try {
              await s.encode(ImageOutput.jpeg);
              fail('transparent pixel must be rejected for JPEG');
            } on ImageSdkException catch (error) {
              expect(error.code, ImageFailure.fidelityLoss);
              expect(error.detail, 'encode.jpeg.alpha_not_opaque');
              expect(error.message, contains('alpha 0'));
            }
          } finally {
            await s.close();
          }
        } finally {
          await p.close();
        }
      }
    });

    test('JPEG export honours maxEncodedBytes', () async {
      final QuirewiseImageRuntime limited =
          testRuntime(limits: const QuirewiseImageLimits(maxEncodedBytes: 200));
      try {
        final Uint8List red = Uint8List(16 * 16 * 4);
        for (int i = 0; i < 16 * 16; i++) {
          red[i * 4] = 255;
          red[i * 4 + 3] = 255;
        }
        final ImageProject p = await limited.fromRgba((width: 16, height: 16, rgba: red));
        try {
          final ImageSnapshot s = await _snap(p);
          try {
            try {
              await s.encode(ImageOutput.jpeg);
              fail('JPEG above maxEncodedBytes must be rejected');
            } on ImageSdkException catch (error) {
              expect(error.code, ImageFailure.tooLarge);
              expect(error.operation, 'qwi_encode');
              expect(error.detail, 'limit.encoded_bytes');
            }
          } finally {
            await s.close();
          }
        } finally {
          await p.close();
        }
      } finally {
        await limited.close();
      }
    });

    test('encodeDiagnostics reports lossy, opaque, metadata and orientation policy per target', () async {
      final EncodeDiagnostics png = runtime.encodeDiagnostics(ImageOutput.png);
      expect(png.target, ImageOutput.png);
      expect(png.lossy, isFalse);
      expect(png.requiresOpaque, isFalse);
      expect(png.metadataFree, isTrue);
      expect(png.orientationIgnored, isTrue);

      final EncodeDiagnostics jpeg = runtime.encodeDiagnostics(ImageOutput.jpeg);
      expect(jpeg.target, ImageOutput.jpeg);
      expect(jpeg.lossy, isTrue);
      expect(jpeg.requiresOpaque, isTrue);
      expect(jpeg.metadataFree, isTrue);
      expect(jpeg.orientationIgnored, isTrue);

      // Stateless: still available after the context/runtime is closed.
      await runtime.close();
      final EncodeDiagnostics afterClose = runtime.encodeDiagnostics(ImageOutput.jpeg);
      expect(afterClose.lossy, isTrue);
      expect(afterClose.requiresOpaque, isTrue);
    });
  });

  group('snapshot diagnostics provenance and lifecycle', () {
    late QuirewiseImageRuntime runtime;

    setUp(() {
      runtime = testRuntime();
    });

    tearDown(() async {
      await runtime.close();
    });

    test('reports source for rgba8, PNG and IR; opacity reflects current canvas', () async {
      // rgba8 opaque vs transparent
      {
        final ImageProject p = await runtime.fromRgba((
          width: 1,
          height: 1,
          rgba: Uint8List.fromList(<int>[1, 2, 3, 255]),
        ));
        try {
          final ImageSnapshot s = await _snap(p);
          try {
            final SnapshotDiagnostics d = await s.diagnostics();
            expect(d.source, ImageSource.rgba8);
            expect(d.opaque, isTrue);
            expect(d.lossySource, isFalse);
            expect(d.metadataDiscarded, isFalse);
            expect(d.exifOrientationPresent, isFalse);
            expect(d.exifOrientation, 0);
            expect(d.toString(), contains('rgba8'));
          } finally {
            await s.close();
          }
        } finally {
          await p.close();
        }
      }
      {
        final ImageProject p = await runtime.fromRgba((
          width: 1,
          height: 1,
          rgba: Uint8List.fromList(<int>[1, 2, 3, 0]),
        ));
        try {
          final ImageSnapshot s = await _snap(p);
          try {
            final SnapshotDiagnostics d = await s.diagnostics();
            expect(d.source, ImageSource.rgba8);
            expect(d.opaque, isFalse);
            expect(d.lossySource, isFalse);
          } finally {
            await s.close();
          }
        } finally {
          await p.close();
        }
      }
      // PNG opaque and transparent
      {
        final ImageProject p = await runtime.openBytes(readFixture('rgb-2x1.png'));
        try {
          final ImageSnapshot s = await _snap(p);
          try {
            final SnapshotDiagnostics d = await s.diagnostics();
            expect(d.source, ImageSource.png);
            expect(d.opaque, isTrue);
          } finally {
            await s.close();
          }
        } finally {
          await p.close();
        }
        final ImageProject t = await runtime.openBytes(readFixture('transparent-2x2.png'));
        try {
          final ImageSnapshot s = await _snap(t);
          try {
            final SnapshotDiagnostics d = await s.diagnostics();
            expect(d.source, ImageSource.png);
            expect(d.opaque, isFalse);
          } finally {
            await s.close();
          }
        } finally {
          await t.close();
        }
      }
      // IR text and binary provenance
      for (final IrEncoding encoding in IrEncoding.values) {
        final Uint8List bytes = encoding == IrEncoding.text
            ? readFixture('host-32x16.qwir')
            : readFixture('host-32x16.qwb');
        final ImageProject p = await runtime.openIr(bytes, encoding);
        try {
          final ImageSnapshot s = await _snap(p);
          try {
            final SnapshotDiagnostics d = await s.diagnostics();
            expect(d.source, encoding == IrEncoding.text ? ImageSource.irText : ImageSource.irBinary);
            expect(d.opaque, isTrue);
            expect(d.lossySource, isFalse);
            expect(d.metadataDiscarded, isFalse);
            expect(d.exifOrientation, 0);
          } finally {
            await s.close();
          }
        } finally {
          await p.close();
        }
      }
    });

    test('diagnostics survive project close and fail with closed after snapshot/runtime close', () async {
      final ImageProject p = await runtime.openBytes(readFixture('jpeg-exif-orient6-4x3.jpg'));
      final ImageSnapshot s = await _snap(p);
      await p.close();
      // Snapshot remains readable and diagnosable after its project closes.
      final SnapshotDiagnostics d = await s.diagnostics();
      expect(d.source, ImageSource.jpeg);
      expect(d.exifOrientation, 6);
      expect(d.exifOrientationPresent, isTrue);
      await s.close();
      await expectLater(s.diagnostics(), throwsImageFailure(ImageFailure.closed));

      final ImageProject p2 = await runtime.fromRgba((
        width: 1,
        height: 1,
        rgba: Uint8List.fromList(<int>[1, 2, 3, 255]),
      ));
      final ImageSnapshot s2 = await _snap(p2);
      await runtime.close();
      await expectLater(s2.diagnostics(), throwsImageFailure(ImageFailure.closed));
    });
  });
}
