// Real-library tests for the additive owned-raster delivery path
// (qwi_job_result_owned / qwi_raster_data / qwi_raster_release).
import 'dart:async';
import 'dart:ffi';
import 'dart:io';
import 'dart:typed_data';

import 'package:ffi/ffi.dart';
import 'package:quirewise_image/quirewise_image.dart';
import 'package:test/test.dart';

import 'support.dart';

const ImageViewRequest _tinyRequest = ImageViewRequest(
  viewportWidth: 9,
  viewportHeight: 7,
);

void main() {
  group('owned view result (zero-copy)', () {
    late QuirewiseBrowseSession session;
    setUp(() async {
      session = await QuirewiseBrowseSession.load(
        libraryPath: libraryPath(),
        options: const BrowseSessionOptions(
          workers: 2,
          queueDepth: 8,
          prefetch: true,
          cacheBudget: 1 << 20,
        ),
      );
    });
    tearDown(() async {
      await session.close();
    });

    test('submitOwned delivers identical pixels without dart copies and disposes once',
        () async {
      final Uint8List bytes =
          File('test/fixtures/view/png/rgba-pattern-9x7.png').readAsBytesSync();
      final BrowseInput input = await session.openInput(bytes);
      final BrowseView view = await session.createView(input);
      final ImageViewResult copied = await view.render(_tinyRequest);
      final int copiesBefore = session.dartCopyBytes;
      final int copyCountBefore = session.dartCopyCount;

      final BrowseOwnedJob job = await view.submitOwned(_tinyRequest);
      final OwnedImageViewResult owned = await job.result;
      expect(owned.width, copied.width);
      expect(owned.height, copied.height);
      expect(owned.outputBytes, copied.outputBytes);
      // The owned job may be served from the cache (FromCache flag) while the
      // first synchronous render had to decode; the post-crop bit is shared.
      expect(owned.flags & copied.flags, copied.flags);
      expect(owned.rgba.length, copied.rgba.length);
      for (int i = 0; i < copied.rgba.length; ++i) {
        expect(owned.rgba[i], copied.rgba[i]);
      }
      expect(session.dartCopyBytes, copiesBefore);
      expect(session.dartCopyCount, copyCountBefore);
      expect(owned.isDisposed, isFalse);
      expect(owned.rasterAddress, isNot(0));
      owned.dispose();
      expect(owned.isDisposed, isTrue);
      expect(owned.rasterAddress, 0);
      // The released buffer can no longer be reached through the wrapper,
      // while metadata stays readable.
      expect(() => owned.rgba, throwsStateError);
      expect(owned.size, copied.rgba.length);
      expect(owned.width, 9);
      owned.dispose(); // idempotent
      expect(owned.rasterAddress, 0);
      expect(() => owned.rgba, throwsStateError);
      await view.close();
      await input.close();
    });

    test('stale owned job is rejected without leaking a raster', () async {
      final Uint8List bytes =
          File('test/fixtures/view/png/rgba-pattern-9x7.png').readAsBytesSync();
      final BrowseInput input = await session.openInput(bytes);
      final BrowseView view = await session.createView(input);
      final BrowseOwnedJob first = await view.submitOwned(_tinyRequest);
      final BrowseOwnedJob second = await view.submitOwned(_tinyRequest);
      // The first job is superseded by the second submission: its result
      // fails with stale and any delivered pixels are released internally.
      await expectLater(
        first.result,
        throwsA(isA<ImageSdkException>()),
      );
      final OwnedImageViewResult ok = await second.result;
      expect(ok.width, 9);
      expect(ok.height, 7);
      ok.dispose();
      await view.close();
      await input.close();
    });

    test('owned raster is readable and disposable after the session closes',
        () async {
      final Uint8List bytes =
          File('test/fixtures/view/png/rgba-pattern-9x7.png').readAsBytesSync();
      final BrowseInput input = await session.openInput(bytes);
      final BrowseView view = await session.createView(input);
      final BrowseOwnedJob job = await view.submitOwned(_tinyRequest);
      final OwnedImageViewResult owned = await job.result;
      final int first = owned.rgba[0];
      final int last = owned.rgba[owned.rgba.length - 1];
      await session.close();
      // The release entry point and the pixels do not depend on the context.
      expect(owned.rgba[0], first);
      expect(owned.rgba[owned.rgba.length - 1], last);
      owned.dispose();
      expect(owned.isDisposed, isTrue);
      expect(owned.rasterAddress, 0);
    });

    test('close fails pending owned jobs and superseded payloads are released',
        () async {
      final Uint8List bytes =
          File('test/fixtures/view/png/rgba-pattern-9x7.png').readAsBytesSync();
      final BrowseInput input = await session.openInput(bytes);
      final BrowseView view = await session.createView(input);
      final List<BrowseOwnedJob> jobs = <BrowseOwnedJob>[];
      for (int i = 0; i < 24; ++i) {
        final BrowseOwnedJob job = await view.submitOwned(_tinyRequest);
        jobs.add(job);
        if (i != 23) {
          // Earlier jobs become stale; mark errors observed so that only the
          // newest job is asserted below.
          unawaited(job.result.then<void>((_) {}, onError: (Object _) {}));
        }
      }
      final Future<void> closed = session.close();
      await expectLater(
        jobs.last.result,
        throwsA(
          isA<ImageSdkException>().having(
            (ImageSdkException e) => e.code,
            'code',
            ImageFailure.cancelled,
          ),
        ),
      );
      await closed;
    });
  });

  group('owned raster Finalizer fallback', () {
    test('an undisposed result releases its native raster on GC', () async {
      final Pointer<Uint8> memory = calloc<Uint8>(32);
      int releasedCount = 0;
      int releasedAddress = 0;
      void make() {
        final OwnedImageViewResult r = OwnedImageViewResult(
          rasterAddress: 0x5a5a,
          dataAddress: memory.address,
          size: 32,
          width: 4,
          height: 2,
          frame: 0,
          flags: 0,
          generation: 1,
          decodedBytes: 32,
          workingBytes: 32,
          outputBytes: 32,
          cacheBytes: 0,
          release: (int address) {
            releasedCount += 1;
            releasedAddress = address;
          },
        );
        r.rgba[0] = 7;
      }

      make();
      final Stopwatch watch = Stopwatch()..start();
      final List<Uint8List> pressure = <Uint8List>[];
      while (releasedCount == 0 && watch.elapsed < const Duration(seconds: 20)) {
        pressure.add(Uint8List(8 << 20));
        if (pressure.length > 4) pressure.removeAt(0);
        await Future<void>.delayed(const Duration(milliseconds: 5));
      }
      expect(releasedCount, 1);
      expect(releasedAddress, 0x5a5a);
      pressure.clear();
      calloc.free(memory);
    }, timeout: const Timeout(Duration(seconds: 40)));
  });
}
