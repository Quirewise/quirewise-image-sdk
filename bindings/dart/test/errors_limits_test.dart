// Context limits, structured error mapping and closed-handle behaviour against
// the real native library.
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';
import 'package:test/test.dart';

import 'support.dart';

void main() {
  group('limits', () {
    test('maxDimension rejects oversized PNG/IR/fromRgba input with tooLarge', () async {
      final QuirewiseImageRuntime runtime =
          testRuntime(limits: const QuirewiseImageLimits(maxDimension: 8));
      try {
        await expectLater(
          runtime.openIr(readFixture('host-32x16.qwir'), IrEncoding.text),
          throwsA(isA<ImageSdkException>()
              .having((ImageSdkException e) => e.code, 'code', ImageFailure.tooLarge)
              .having((ImageSdkException e) => e.detail, 'detail', 'limit.dimension')),
        );
        await expectLater(
          runtime.fromRgba(redRaster(9, 1)),
          throwsA(isA<ImageSdkException>()
              .having((ImageSdkException e) => e.code, 'code', ImageFailure.tooLarge)
              .having((ImageSdkException e) => e.detail, 'detail', 'limit.dimension')),
        );
        // An 8x1 raster is inside the configured limit.
        final ImageProject small = await runtime.fromRgba(redRaster(8, 1));
        await small.close();
      } finally {
        await runtime.close();
      }
    });

    test('maxPixels, maxEncodedBytes and maxInstances are enforced', () async {
      final QuirewiseImageRuntime pixelRuntime =
          testRuntime(limits: const QuirewiseImageLimits(maxPixels: 3));
      try {
        await expectLater(
          pixelRuntime.fromRgba(redRaster(2, 2)),
          throwsA(isA<ImageSdkException>()
              .having((ImageSdkException e) => e.code, 'code', ImageFailure.tooLarge)
              .having((ImageSdkException e) => e.detail, 'detail', 'limit.pixels')),
        );
      } finally {
        await pixelRuntime.close();
      }

      final QuirewiseImageRuntime byteRuntime =
          testRuntime(limits: const QuirewiseImageLimits(maxEncodedBytes: 64));
      try {
        await expectLater(
          byteRuntime.openIr(readFixture('host-32x16.qwir'), IrEncoding.text),
          throwsA(isA<ImageSdkException>()
              .having((ImageSdkException e) => e.code, 'code', ImageFailure.tooLarge)
              .having((ImageSdkException e) => e.detail, 'detail', 'input.too_large')),
        );
        final ImageProject project = await byteRuntime.fromRgba(redRaster(1, 1));
        try {
          final ImageSnapshot snapshot = await project.snapshot();
          try {
            await expectLater(
              snapshot.saveIr(IrEncoding.text),
              throwsA(isA<ImageSdkException>()
                  .having((ImageSdkException e) => e.code, 'code', ImageFailure.tooLarge)
                  .having((ImageSdkException e) => e.detail, 'detail', 'limit.encoded_bytes')),
            );
          } finally {
            await snapshot.close();
          }
        } finally {
          await project.close();
        }
      } finally {
        await byteRuntime.close();
      }

      final QuirewiseImageRuntime instanceRuntime =
          testRuntime(limits: const QuirewiseImageLimits(maxInstances: 2));
      try {
        final ImageProject project = await instanceRuntime.fromRgba(redRaster(1, 1));
        try {
          await project.duplicate('first', x: 1, y: 0);
          await expectLater(
            project.duplicate('first', x: 0, y: 0),
            throwsA(isA<ImageSdkException>()
                .having((ImageSdkException e) => e.code, 'code', ImageFailure.tooLarge)
                .having((ImageSdkException e) => e.detail, 'detail', 'limit.instance_count')),
          );
          // The failed duplicate did not change the project: still 2 instances.
          final ImageSnapshot snapshot = await project.snapshot();
          try {
            expect(snapshot.instances, hasLength(2));
          } finally {
            await snapshot.close();
          }
        } finally {
          await project.close();
        }
      } finally {
        await instanceRuntime.close();
      }
    });

    test('maxUndoDepth bounds the undo history', () async {
      final QuirewiseImageRuntime runtime =
          testRuntime(limits: const QuirewiseImageLimits(maxUndoDepth: 1));
      try {
        final ImageProject project = await runtime.fromRgba(redRaster(1, 1));
        try {
          await project.duplicate('first', x: 1, y: 0);
          await project.apply('first', ImageOperation.grayscale);
          await project.undo(); // restores the state right before grayscale
          await expectLater(project.undo(), throwsImageFailure(ImageFailure.state));
          final ImageSnapshot snapshot = await project.snapshot();
          try {
            expect(snapshot.instances, hasLength(2));
            expect(snapshot.instances[0].resource, 'source');
            expect(snapshot.instances[1].resource, 'source');
          } finally {
            await snapshot.close();
          }
        } finally {
          await project.close();
        }
      } finally {
        await runtime.close();
      }
    });

    test('invalid context limits are rejected at load', () {
      expect(
        () => QuirewiseImageRuntime.load(
          libraryPath: libraryPath(),
          limits: const QuirewiseImageLimits(maxDimension: -1),
        ),
        throwsA(isA<ImageSdkException>()
            .having((ImageSdkException e) => e.code, 'code', ImageFailure.invalidArgument)
            .having((ImageSdkException e) => e.detail, 'detail', 'options.max_dimension')),
      );
      expect(
        () => QuirewiseImageRuntime.load(
          libraryPath: libraryPath(),
          limits: const QuirewiseImageLimits(maxDimension: 99999),
        ),
        throwsA(isA<ImageSdkException>()
            .having((ImageSdkException e) => e.code, 'code', ImageFailure.outOfRange)
            .having((ImageSdkException e) => e.detail, 'detail', 'options.max_dimension')),
      );
      expect(
        () => QuirewiseImageRuntime.load(
          libraryPath: libraryPath(),
          limits: const QuirewiseImageLimits(maxInstances: 5000),
        ),
        throwsA(isA<ImageSdkException>()
            .having((ImageSdkException e) => e.code, 'code', ImageFailure.outOfRange)
            .having((ImageSdkException e) => e.detail, 'detail', 'options.max_instances')),
      );
    });
  });

  group('structured errors', () {
    late QuirewiseImageRuntime runtime;

    setUp(() {
      runtime = testRuntime();
    });

    tearDown(() async {
      await runtime.close();
    });

    Matcher nativeError(ImageFailure code, String detail, String operation) =>
        throwsA(isA<ImageSdkException>()
            .having((ImageSdkException e) => e.code, 'code', code)
            .having((ImageSdkException e) => e.detail, 'detail', detail)
            .having((ImageSdkException e) => e.operation, 'operation', operation)
            .having((ImageSdkException e) => e.message, 'message', isNotEmpty));

    test('fromRgba validation maps to outOfRange/tooLarge with native details', () async {
      await expectLater(
        runtime.fromRgba((width: 0, height: 1, rgba: Uint8List(4))),
        nativeError(ImageFailure.outOfRange, 'geometry.dimension', 'qwi_from_rgba'),
      );
      await expectLater(
        runtime.fromRgba((width: 1, height: 1, rgba: Uint8List(5))),
        nativeError(ImageFailure.outOfRange, 'argument.size', 'qwi_from_rgba'),
      );
      await expectLater(
        runtime.fromRgba((width: 8193, height: 1, rgba: Uint8List(4))),
        nativeError(ImageFailure.tooLarge, 'limit.dimension', 'qwi_from_rgba'),
      );
      await expectLater(
        runtime.fromRgba((width: 8192, height: 4096, rgba: Uint8List(4))),
        nativeError(ImageFailure.tooLarge, 'limit.pixels', 'qwi_from_rgba'),
      );
      // A real ImageSdkError carries status/statusName as well as the interface fields.
      try {
        await runtime.fromRgba((width: 0, height: 1, rgba: Uint8List(4)));
        fail('expected an error');
      } on ImageSdkException catch (error) {
        expect(error, isA<ImageSdkError>());
        final ImageSdkError native = error as ImageSdkError;
        expect(native.status, isNot(0));
        expect(native.statusName, 'out_of_range');
        expect(native.code, ImageFailure.outOfRange);
      }
    });

    test('edit errors map to notFound/outOfRange/state', () async {
      final ImageProject project = await runtime.fromRgba(redRaster(1, 1));
      try {
        await expectLater(project.undo(), nativeError(ImageFailure.state, 'undo.empty', 'qwi_undo'));
        await expectLater(
          project.duplicate('missing', x: 0, y: 0),
          nativeError(ImageFailure.notFound, 'instance.not_found', 'qwi_duplicate'),
        );
        await expectLater(
          project.duplicate('first', x: -1, y: 0),
          nativeError(ImageFailure.outOfRange, 'geometry.negative', 'qwi_duplicate'),
        );
        await expectLater(
          project.apply('missing', ImageOperation.grayscale),
          nativeError(ImageFailure.notFound, 'instance.not_found', 'qwi_apply'),
        );
      } finally {
        await project.close();
      }
    });
  });

  group('closed handles and lifetimes', () {
    test('project close is idempotent; snapshots stay readable until their own close', () async {
      final QuirewiseImageRuntime runtime = testRuntime();
      try {
        final ImageProject project = await runtime.fromRgba(redRaster(1, 1));
        await project.duplicate('first', x: 1, y: 0);
        final ImageSnapshot snapshot = await project.snapshot();
        await project.close();
        await project.close(); // idempotent

        // Snapshot is independent of the closed project.
        final Raster raster = await snapshot.render();
        expect(raster.width, 2);
        expect(raster.rgba, <int>[255, 0, 0, 255, 255, 0, 0, 255]);
        expect(snapshot.instances, hasLength(2));
        expect(await snapshot.encode(ImageOutput.png), isNotEmpty);
        expect(await snapshot.saveIr(IrEncoding.text), isNotEmpty);

        // Operations on the closed project fail with ImageFailure.closed.
        await expectLater(project.snapshot(), throwsImageFailure(ImageFailure.closed));
        await expectLater(
          project.duplicate('first', x: 0, y: 0),
          throwsImageFailure(ImageFailure.closed),
        );
        await expectLater(
          project.apply('first', ImageOperation.grayscale),
          throwsImageFailure(ImageFailure.closed),
        );
        await expectLater(project.undo(), throwsImageFailure(ImageFailure.closed));

        // Closing the snapshot twice is safe; operations then report closed.
        await snapshot.close();
        await snapshot.close();
        await expectLater(snapshot.render(), throwsImageFailure(ImageFailure.closed));
        await expectLater(
          snapshot.encode(ImageOutput.png),
          throwsImageFailure(ImageFailure.closed),
        );
        await expectLater(
          snapshot.saveIr(IrEncoding.binary),
          throwsImageFailure(ImageFailure.closed),
        );
      } finally {
        await runtime.close();
      }
    });

    test('runtime close is idempotent and closes tracked projects/snapshots', () async {
      final QuirewiseImageRuntime runtime = testRuntime();
      final ImageProject project = await runtime.fromRgba(redRaster(1, 1));
      final ImageSnapshot snapshot = await project.snapshot();
      expect(runtime.isClosed, isFalse);
      await runtime.close();
      await runtime.close(); // idempotent
      expect(runtime.isClosed, isTrue);

      await expectLater(project.snapshot(), throwsImageFailure(ImageFailure.closed));
      await expectLater(snapshot.render(), throwsImageFailure(ImageFailure.closed));
      await expectLater(
        runtime.fromRgba(redRaster(1, 1)),
        throwsImageFailure(ImageFailure.closed),
      );
      await expectLater(
        runtime.openBytes(Uint8List.fromList(<int>[1, 2, 3])),
        throwsImageFailure(ImageFailure.closed),
      );
      await expectLater(
        runtime.openIr(Uint8List.fromList(<int>[1, 2, 3]), IrEncoding.text),
        throwsImageFailure(ImageFailure.closed),
      );
      // Closing the already-closed wrappers remains a no-op.
      await project.close();
      await snapshot.close();
    });

    test('a snapshot stays readable after its runtime project is closed and undo is not available', () async {
      final QuirewiseImageRuntime runtime = testRuntime();
      try {
        final ImageProject project = await runtime.fromRgba(redRaster(1, 1));
        final ImageSnapshot snapshot = await project.snapshot();
        try {
          await expectLater(project.undo(), throwsImageFailure(ImageFailure.state));
          await project.close();
          await expectLater(project.snapshot(), throwsImageFailure(ImageFailure.closed));
          expect((await snapshot.render()).rgba, <int>[255, 0, 0, 255]);
        } finally {
          await snapshot.close();
        }
      } finally {
        await runtime.close();
      }
    });
  });
}
