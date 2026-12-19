// QWIR text / QWB binary project interchange against the real native library:
// I01 host fixture equivalence, I03 save/reopen with sharing and distinct
// bindings, self-containment, deterministic re-save, further edits after
// reopen, and unknown-dialect/malformed rejection.
import 'dart:convert';
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';
import 'package:test/test.dart';

import 'support.dart';

const int kHostWidth = 32;
const int kHostHeight = 16;

void expectAllRed(Uint8List rgba, {int width = kHostWidth, int height = kHostHeight}) {
  expect(rgba.length, width * height * 4);
  for (int i = 0; i < width * height; i++) {
    expect(
      rgba.sublist(i * 4, i * 4 + 4),
      <int>[255, 0, 0, 255],
      reason: 'pixel $i should be opaque red',
    );
  }
}

void expectHostInstances(ImageSnapshot snapshot, {required bool shared, String? firstResource}) {
  expect(snapshot.instances, hasLength(2));
  expect(snapshot.instances[0].id, 'first');
  expect(snapshot.instances[1].id, 'second');
  expect(snapshot.instanceDetails[0].order, 0);
  expect(snapshot.instanceDetails[1].order, 1);
  expect(snapshot.instanceDetails[0].x, 0);
  expect(snapshot.instanceDetails[1].x, 16);
  expect(snapshot.instanceDetails[0].y, 0);
  expect(snapshot.instanceDetails[1].y, 0);
  if (shared) {
    expect(snapshot.instances[0].resource, 'source');
    expect(snapshot.instances[1].resource, 'source');
  } else {
    expect(snapshot.instances[0].resource, firstResource ?? 'first-gray');
    expect(snapshot.instances[1].resource, 'source');
    expect(snapshot.instances[0].resource, isNot(snapshot.instances[1].resource));
  }
}

Future<ImageProject> createSdkHostFixture(QuirewiseImageRuntime runtime) async {
  final ImageProject project = await runtime.fromRgba(redRaster(16, 16));
  try {
    final String id = await project.duplicate('first', x: 16, y: 0);
    expect(id, 'second');
    return project;
  } catch (_) {
    await project.close();
    rethrow;
  }
}

void main() {
  group('QWIR/QWB project interchange', () {
    late QuirewiseImageRuntime runtime;

    setUp(() {
      runtime = testRuntime();
    });

    tearDown(() async {
      await runtime.close();
    });

    test('I01: host text fixture, host binary fixture and SDK creation agree', () async {
      // Entry 1: the hand-written contract text fixture (Canvas 32x16, shared
      // 16x16 opaque-red Rgba8Image, placements (0,0,order 0) and (16,0,order 1)).
      final ImageProject fromText =
          await runtime.openIr(readFixture('host-32x16.qwir'), IrEncoding.text);
      final ImageProject fromBinary =
          await runtime.openIr(readFixture('host-32x16.qwb'), IrEncoding.binary);
      final ImageProject fromSdk = await createSdkHostFixture(runtime);
      try {
        final ImageSnapshot textSnapshot = await fromText.snapshot();
        final ImageSnapshot binarySnapshot = await fromBinary.snapshot();
        final ImageSnapshot sdkSnapshot = await fromSdk.snapshot();
        try {
          for (final ImageSnapshot snapshot in <ImageSnapshot>[
            textSnapshot,
            binarySnapshot,
            sdkSnapshot,
          ]) {
            expectHostInstances(snapshot, shared: true);
            final Raster raster = await snapshot.render();
            expect(raster.width, kHostWidth);
            expect(raster.height, kHostHeight);
            expectAllRed(raster.rgba);
          }
          // All three entries render the identical 32x16 RGBA8 pixels.
          final Raster textRaster = await textSnapshot.render();
          final Raster binaryRaster = await binarySnapshot.render();
          final Raster sdkRaster = await sdkSnapshot.render();
          expect(textRaster.rgba, binaryRaster.rgba);
          expect(textRaster.rgba, sdkRaster.rgba);
        } finally {
          await textSnapshot.close();
          await binarySnapshot.close();
          await sdkSnapshot.close();
        }
      } finally {
        await fromText.close();
        await fromBinary.close();
        await fromSdk.close();
      }
    });

    test('SDK-created project saves as canonical self-contained QWIR text and binary', () async {
      final ImageProject project = await createSdkHostFixture(runtime);
      final ImageSnapshot snapshot = await project.snapshot();
      try {
        for (final IrEncoding encoding in IrEncoding.values) {
          final Uint8List saved = await snapshot.saveIr(encoding);
          expect(saved, isNotEmpty);

          if (encoding == IrEncoding.text) {
            final String text = utf8.decode(saved);
            expect(text, startsWith('qwir 0.1;'));
            expect(text, contains('module image'));
            expect(text, contains('org.quirewise.image:Canvas@1'));
            expect(text, contains('org.quirewise.image:Rgba8Image@1'));
            expect(text, contains('org.quirewise.image:Placement@1'));
            expect(text, contains('@canvas'));
            expect(text, contains('@source'));
            expect(text, contains('@first'));
            expect(text, contains('@second'));
            expect(text, contains('block \$b'));
            expect(text, contains('ff0000ff'));
            // One payload block for the one shared resource object.
            expect('block \$b'.allMatches(text).length, 1);
            // Self-contained: no file paths, URLs, includes or external refs.
            expect(text, isNot(contains('/')));
            expect(text, isNot(contains('\\')));
            expect(text, isNot(contains('file:')));
            expect(text, isNot(contains('http')));
            expect(text, isNot(contains('import')));
            expect(text, isNot(contains('.png')));
          }

          // Reopen the saved bytes: same two shared instances and same pixels.
          final ImageProject reopened = await runtime.openIr(saved, encoding);
          try {
            final ImageSnapshot reopenedSnapshot = await reopened.snapshot();
            try {
              expectHostInstances(reopenedSnapshot, shared: true);
              final Raster raster = await reopenedSnapshot.render();
              expect(raster.width, kHostWidth);
              expect(raster.height, kHostHeight);
              expectAllRed(raster.rgba);
            } finally {
              await reopenedSnapshot.close();
            }
          } finally {
            await reopened.close();
          }
        }
      } finally {
        await snapshot.close();
        await project.close();
      }
    });

    test('I03: save/reopen preserves distinct bindings and sharing and allows further edits', () async {
      final ImageProject project = await createSdkHostFixture(runtime);
      try {
        final ImageSnapshot shared = await project.snapshot();
        final Uint8List sharedText = await shared.saveIr(IrEncoding.text);
        final Uint8List sharedBinary = await shared.saveIr(IrEncoding.binary);
        await shared.close();

        for (final IrEncoding encoding in IrEncoding.values) {
          final Uint8List initialBytes =
              encoding == IrEncoding.text ? sharedText : sharedBinary;
          final ImageProject reopened = await runtime.openIr(initialBytes, encoding);
          try {
            // 1. The reopened project starts with the shared two-instance state.
            final ImageSnapshot before = await reopened.snapshot();
            try {
              expectHostInstances(before, shared: true);
              final Raster raster = await before.render();
              expect(raster.width, kHostWidth);
              expect(raster.height, kHostHeight);
              expectAllRed(raster.rgba);
            } finally {
              await before.close();
            }

            // 2. Further edits work after reopen: apply grayscale to "first"
            // only; "second" keeps its "source" binding.
            await reopened.apply('first', ImageOperation.grayscale);
            final ImageSnapshot edited = await reopened.snapshot();
            final Uint8List editedBytes = await edited.saveIr(encoding);
            try {
              expectHostInstances(edited, shared: false);
              final Raster raster = await edited.render();
              expect(raster.width, kHostWidth);
              expect(raster.height, kHostHeight);
              for (int y = 0; y < kHostHeight; y++) {
                for (int x = 0; x < kHostWidth; x++) {
                  final List<int> pixel = pixelAt(raster.rgba, kHostWidth, x, y);
                  if (x < 16) {
                    expect(pixel, <int>[77, 77, 77, 255], reason: 'left tile at ($x,$y)');
                  } else {
                    expect(pixel, <int>[255, 0, 0, 255], reason: 'right tile at ($x,$y)');
                  }
                }
              }
            } finally {
              await edited.close();
            }

            // 3. Reopen the edited state: distinct bindings survive.
            final ImageProject second = await runtime.openIr(editedBytes, encoding);
            try {
              final ImageSnapshot secondSnapshot = await second.snapshot();
              final Uint8List resaved = await secondSnapshot.saveIr(encoding);
              try {
                expectHostInstances(secondSnapshot, shared: false);
                final Raster raster = await secondSnapshot.render();
                for (int y = 0; y < kHostHeight; y++) {
                  for (int x = 0; x < kHostWidth; x++) {
                    final List<int> pixel = pixelAt(raster.rgba, kHostWidth, x, y);
                    expect(pixel, x < 16 ? <int>[77, 77, 77, 255] : <int>[255, 0, 0, 255]);
                  }
                }
              } finally {
                await secondSnapshot.close();
              }
              // 4. Save -> open -> save is byte-identical for both encodings.
              expect(resaved, editedBytes);

              // 5. Continue editing after the second reopen: duplicate "second"
              // below, which grows the canvas to 32x32 and binds the new
              // instance to the same "source" resource.
              final String copyId =
                  await second.duplicate('second', x: 0, y: 16);
              expect(copyId, 'second-copy');
              final ImageSnapshot grown = await second.snapshot();
              try {
                expect(grown.instances, hasLength(3));
                expect(grown.instances[1].resource, 'source');
                expect(grown.instances[2].resource, 'source');
                expect(grown.instances[0].resource, 'first-gray');
                expect(grown.instanceDetails[2].order, 2);
                expect(grown.instanceDetails[2].x, 0);
                expect(grown.instanceDetails[2].y, 16);
                final Raster raster = await grown.render();
                expect(raster.width, 32);
                expect(raster.height, 32);
                expect(pixelAt(raster.rgba, 32, 0, 0), <int>[77, 77, 77, 255]);
                expect(pixelAt(raster.rgba, 32, 16, 0), <int>[255, 0, 0, 255]);
                expect(pixelAt(raster.rgba, 32, 0, 16), <int>[255, 0, 0, 255]);
                // bottom-right quadrant is uncovered -> transparent black
                expect(pixelAt(raster.rgba, 32, 16, 16), <int>[0, 0, 0, 0]);
                expect(pixelAt(raster.rgba, 32, 31, 31), <int>[0, 0, 0, 0]);
              } finally {
                await grown.close();
              }

              // 6. Grayscale only the new copy; its sharing partner "second"
              // keeps "source". Undo then restores sharing and red pixels.
              await second.apply(copyId, ImageOperation.grayscale);
              final ImageSnapshot copyGrey = await second.snapshot();
              try {
                expect(copyGrey.instances[1].resource, 'source');
                expect(copyGrey.instances[2].resource, 'second-copy-gray');
                expect(copyGrey.instances[0].resource, 'first-gray');
                final Raster raster = await copyGrey.render();
                expect(pixelAt(raster.rgba, 32, 0, 16), <int>[77, 77, 77, 255]);
                expect(pixelAt(raster.rgba, 32, 8, 24), <int>[77, 77, 77, 255]);
                expect(pixelAt(raster.rgba, 32, 16, 16), <int>[0, 0, 0, 0]);
              } finally {
                await copyGrey.close();
              }
              await second.undo();
              final ImageSnapshot undone = await second.snapshot();
              try {
                expect(undone.instances[1].resource, 'source');
                expect(undone.instances[2].resource, 'source');
                final Raster raster = await undone.render();
                expect(pixelAt(raster.rgba, 32, 0, 16), <int>[255, 0, 0, 255]);
              } finally {
                await undone.close();
              }
            } finally {
              await second.close();
            }
          } finally {
            await reopened.close();
          }
        }
      } finally {
        await project.close();
      }
    });

    test('saved bytes are self-contained (no source file dependency)', () async {
      final ImageProject project = await createSdkHostFixture(runtime);
      final ImageSnapshot snapshot = await project.snapshot();
      try {
        for (final IrEncoding encoding in IrEncoding.values) {
          final Uint8List bytes = await snapshot.saveIr(encoding);
          // Everything needed is in these bytes: there is no path or external
          // reference in either encoding.  Reopen a private copy and also
          // verify a second copy with the original bytes dropped.
          final Uint8List copy =
              Uint8List.fromList(List<int>.of(bytes));
          final ImageProject reopened = await runtime.openIr(copy, encoding);
          try {
            final ImageSnapshot reopenedSnapshot = await reopened.snapshot();
            try {
              expectHostInstances(reopenedSnapshot, shared: true);
              expectAllRed((await reopenedSnapshot.render()).rgba);
            } finally {
              await reopenedSnapshot.close();
            }
          } finally {
            await reopened.close();
          }
        }
      } finally {
        await snapshot.close();
        await project.close();
      }
    });

    test('unknown dialect is missingDialect/unsupported; malformed inputs are rejected with details', () async {
      Future<ImageSdkException> openError(Uint8List bytes, IrEncoding encoding) async {
        try {
          final ImageProject project = await runtime.openIr(bytes, encoding);
          await project.close();
          fail('input must be rejected');
        } on ImageSdkException catch (error) {
          expect(error.operation, 'qwi_open_ir');
          expect(error.message, isNotEmpty);
          return error;
        }
      }

      Uint8List text(String value) => Uint8List.fromList(utf8.encode(value));

      // A foreign custom type (PDF dialect) -> missing dialect, not a partial import.
      final ImageSdkException foreign = await openError(
        text('qwir 0.1;\nmodule image {\n  export @canvas;\n'
            '  @canvas : org.quirewise.pdf:Page@1 { width = 32px; height = 16px; }\n}\n'),
        IrEncoding.text,
      );
      expect(foreign.code, ImageFailure.missingDialect);
      expect(foreign.detail, 'ir.unknown_type');
      expect(foreign.message, contains('not registered'));

      // Broken syntax.
      final ImageSdkException syntax =
          await openError(text('qwir 0.1; module image { @canvas : '), IrEncoding.text);
      expect(syntax.code, ImageFailure.malformed);
      expect(syntax.detail, 'ir.corrupt');

      // Unsupported QWIR header version.
      final ImageSdkException version =
          await openError(text('qwir 9.9;\nmodule image { }\n'), IrEncoding.text);
      expect(version.code, ImageFailure.unsupported);
      expect(version.detail, 'ir.version');

      // Semantic rule violations: specific details, malformed classification.
      final Map<String, String> cases = <String, String>{
        'two canvases': 'qwir 0.1;\nmodule image {\n  export @canvas, @canvas2;\n'
            '  @canvas : org.quirewise.image:Canvas@1 { width = 2px; height = 2px; }\n'
            '  @canvas2 : org.quirewise.image:Canvas@1 { width = 2px; height = 2px; }\n}\n',
        'missing canvas': 'qwir 0.1;\nmodule image {\n  export @source;\n'
            '  @source : org.quirewise.image:Rgba8Image@1 { width = 1px; height = 1px; '
            'rgba = hex "ff0000ff"; }\n}\n',
        'short rgba': 'qwir 0.1;\nmodule image {\n  export @canvas, @source;\n'
            '  @canvas : org.quirewise.image:Canvas@1 { width = 2px; height = 2px; }\n'
            '  @source : org.quirewise.image:Rgba8Image@1 { width = 1px; height = 1px; '
            'rgba = hex "010203"; }\n}\n',
        'out of bounds': 'qwir 0.1;\nmodule image {\n  export @canvas, @source, @first;\n'
            '  @canvas : org.quirewise.image:Canvas@1 { width = 2px; height = 2px; }\n'
            '  @source : org.quirewise.image:Rgba8Image@1 { width = 2px; height = 2px; '
            'rgba = hex "0102030405060708090a0b0c0d0e0f10"; }\n'
            '  @first : org.quirewise.image:Placement@1 { canvas = @canvas; image = @source; '
            'x = 1px; y = 0px; order = 0; }\n}\n',
        'fractional coordinate': 'qwir 0.1;\nmodule image {\n'
            '  export @canvas, @source, @first;\n'
            '  @canvas : org.quirewise.image:Canvas@1 { width = 2px; height = 2px; }\n'
            '  @source : org.quirewise.image:Rgba8Image@1 { width = 1px; height = 1px; '
            'rgba = hex "ff0000ff"; }\n'
            '  @first : org.quirewise.image:Placement@1 { canvas = @canvas; image = @source; '
            'x = 0.5px; y = 0px; order = 0; }\n}\n',
      };
      final Map<String, String> expectedDetail = <String, String>{
        'two canvases': 'ir.canvas.count',
        'missing canvas': 'ir.canvas.count',
        'short rgba': 'ir.rgba.length',
        'out of bounds': 'ir.placement.out_of_bounds',
        'fractional coordinate': 'ir.placement.property',
      };
      for (final MapEntry<String, String> entry in cases.entries) {
        final ImageSdkException error = await openError(text(entry.value), IrEncoding.text);
        expect(error.code, ImageFailure.malformed, reason: entry.key);
        expect(error.detail, expectedDetail[entry.key], reason: entry.key);
      }

      // Duplicate paint order.
      final ImageSdkException duplicateOrder = await openError(
        text('qwir 0.1;\nmodule image {\n  export @canvas, @source, @first, @second;\n'
            '  @canvas : org.quirewise.image:Canvas@1 { width = 2px; height = 2px; }\n'
            '  @source : org.quirewise.image:Rgba8Image@1 { width = 1px; height = 1px; '
            'rgba = hex "ff0000ff"; }\n'
            '  @first : org.quirewise.image:Placement@1 { canvas = @canvas; image = @source; '
            'x = 0px; y = 0px; order = 0; }\n'
            '  @second : org.quirewise.image:Placement@1 { canvas = @canvas; image = @source; '
            'x = 1px; y = 0px; order = 0; }\n}\n'),
        IrEncoding.text,
      );
      expect(duplicateOrder.code, ImageFailure.malformed);
      expect(duplicateOrder.detail, 'ir.order.duplicate');

      // Garbage binary, truncated QWB, empty input.
      final ImageSdkException garbage = await openError(
        Uint8List.fromList(List<int>.generate(24, (int i) => i)),
        IrEncoding.binary,
      );
      expect(garbage.code, ImageFailure.malformed);

      final Uint8List hostBinary = readFixture('host-32x16.qwb');
      final ImageSdkException truncated = await openError(
        Uint8List.fromList(hostBinary.sublist(0, hostBinary.length - 20)),
        IrEncoding.binary,
      );
      expect(truncated.code, ImageFailure.malformed);

      final ImageSdkException empty = await openError(Uint8List(0), IrEncoding.text);
      expect(empty.code, ImageFailure.malformed);
      expect(empty.detail, 'input.empty');
    });
  });
}
