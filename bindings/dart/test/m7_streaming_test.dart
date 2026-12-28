// M7 real-library tests: decode path query (qwi_view_path), total session
// memory budget/usage (qwi_context_set_memory_budget / memory_usage) and the
// explicit cache modes of QuirewiseBrowseSession (auto / explicit 0 / explicit
// positive).  Byte-backed inputs are used here so the budget/path/cache
// contract is exercised without the native path reader; the file-backed
// entry is covered by open_input_file_test.dart.
import 'dart:io';
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';
import 'package:test/test.dart';

import 'support.dart';

Uint8List viewFx(String relative) =>
    File('test/fixtures/view/$relative').readAsBytesSync();

const ImageViewRequest _patternReq = ImageViewRequest(
  viewportWidth: 9,
  viewportHeight: 7,
);

const ImageViewRequest _bigReq = ImageViewRequest(
  viewportWidth: 512,
  viewportHeight: 512,
);

Matcher throwsImage(ImageFailure code, [String? detail]) => throwsA(
  isA<ImageSdkException>()
      .having((ImageSdkException e) => e.code, 'code', code)
      .having((ImageSdkException e) => e.detail, 'detail', detail ?? anything),
);

void main() {
  group('M7 view path and memory budget (sync runtime)', () {
    late QuirewiseImageRuntime rt;

    setUp(() => rt = testRuntime());
    tearDown(() => rt.close());

    test('view.path reports a concrete path and planning bytes', () async {
      final ImageInput input = await rt.openInput(
        viewFx('png/rgba-pattern-9x7.png'),
      );
      final ImageView view = await input.createView();
      final ImageViewPath p = await view.path(_patternReq);
      expect(p.path, inInclusiveRange(1, 3));
      // A library without the streaming engine reports the planned fallback
      // path (fallback != 0); consistency between the two is what is frozen.
      expect(p.available, p.fallback == 0);
      expect(p.fullDecode || p.nativeRegionPath || p.sequentialScan, isTrue);
      expect(p.outputBytes, 9 * 7 * 4);
      final ImageViewCost cost = await view.estimate(_patternReq);
      expect(p.outputBytes, cost.outputBytes);
      expect(p.workingBytes, greaterThanOrEqualTo(p.outputBytes));
      final ImageViewResult r = await view.render(_patternReq);
      expect(r.rgba.length, p.outputBytes);
      if (!p.available) {
        expect(r.postCrop, isTrue, reason: 'unavailable native path falls back to post-crop');
        expect(r.nativeRegion, isFalse);
      }
      await view.close();
      await input.close();
    });

    test(
      'default budget is 256 MiB; explicit 128 MiB tightens it; usage stays '
      'within budget and returns to zero after release',
      () async {
        final ImageMemoryUsage defaults = rt.memoryUsage();
        expect(defaults.budgetBytes, 256 * 1024 * 1024);
        expect(defaults.totalLive, 0);
        expect(defaults.reservedLive, 0);
        expect(defaults.budgetBytes, greaterThan(0));

        await rt.setMemoryBudget(128 * 1024 * 1024);
        expect(rt.memoryUsage().budgetBytes, 128 * 1024 * 1024);

        final ImageInput input = await rt.openInput(
          viewFx('png/photo_3840x2160.png'),
        );
        final ImageView view = await input.createView(revision: 2);
        final ImageViewResult r = await view.render(_bigReq);
        expect(r.width, 512);
        expect(r.height, 512);
        final ImageMemoryUsage busy = rt.memoryUsage();
        expect(busy.budgetBytes, 128 * 1024 * 1024);
        expect(busy.totalLive, lessThanOrEqualTo(busy.budgetBytes));
        expect(busy.totalPeak, greaterThanOrEqualTo(busy.totalLive));
        expect(busy.totalPeak, lessThanOrEqualTo(busy.budgetBytes));
        expect(busy.reservedLive, lessThanOrEqualTo(busy.totalLive));
        // The per-category live bytes and the reservation add up to the total.
        expect(
          busy.sourceLive +
              busy.decodedLive +
              busy.workingLive +
              busy.cacheLive +
              busy.outputLive +
              busy.jobLive +
              busy.reservedLive,
          busy.totalLive,
        );
        if (!busy.scratchUnknown) {
          expect(busy.scratchPeakBytes, lessThan(1 << 62));
        }

        await view.close();
        await input.close();
        final ImageMemoryUsage idle = rt.memoryUsage();
        expect(idle.totalLive, 0);
        expect(idle.reservedLive, 0);
        expect(idle.totalPeak, busy.totalPeak);
        expect(idle.totalPeak, lessThanOrEqualTo(idle.budgetBytes));

        // 0 restores the native default.
        await rt.setMemoryBudget(0);
        expect(rt.memoryUsage().budgetBytes, 256 * 1024 * 1024);
      },
    );

    test('a budget too small refuses the render and the runtime recovers',
        () async {
      await rt.setMemoryBudget(4 * 1024 * 1024);
      expect(rt.memoryUsage().budgetBytes, 4 * 1024 * 1024);
      final ImageInput input = await rt.openInput(
        viewFx('png/photo_3840x2160.png'),
      );
      final ImageView view = await input.createView();
      await expectLater(
        view.render(_bigReq),
        throwsA(
          isA<ImageSdkException>().having(
            (ImageSdkException e) => e.code,
            'code',
            anyOf(ImageFailure.tooLarge, ImageFailure.memory),
          ),
        ),
      );
      final ImageMemoryUsage after = rt.memoryUsage();
      expect(after.totalLive, lessThanOrEqualTo(after.budgetBytes));
      await rt.setMemoryBudget(0);
      final ImageViewResult r = await view.render(_bigReq);
      expect(r.width, 512);
      expect(r.height, 512);
      await view.close();
      await input.close();
    });

    test('a budget above the native hard ceiling is refused and unchanged',
        () async {
      await rt.setMemoryBudget(128 * 1024 * 1024);
      await expectLater(
        rt.setMemoryBudget(2 * 1024 * 1024 * 1024),
        throwsA(isA<ImageSdkException>()),
      );
      expect(rt.memoryUsage().budgetBytes, 128 * 1024 * 1024);
    });

    test('negative budgets are rejected on the caller side', () async {
      await expectLater(
        rt.setMemoryBudget(-1),
        throwsA(isA<ArgumentError>()),
      );
      expect(rt.memoryUsage().budgetBytes, 256 * 1024 * 1024);
    });
  });

  group('M7 session view path, memory budget and cache modes', () {
    test('session view.path and memoryUsage are forwarded to the worker',
        () async {
      final QuirewiseBrowseSession session = await QuirewiseBrowseSession.load(
        libraryPath: libraryPath(),
        options: const BrowseSessionOptions(workers: 2, queueDepth: 8),
      );
      addTearDown(session.close);
      final BrowseInput input = await session.openInput(
        viewFx('png/rgba-pattern-9x7.png'),
      );
      final BrowseView view = await session.createView(input);
      final ImageViewPath p = await view.path(_patternReq);
      expect(p.path, inInclusiveRange(1, 3));
      expect(p.available, p.fallback == 0);
      expect(p.outputBytes, 9 * 7 * 4);
      final ImageViewResult r = await view.render(_patternReq);
      expect(r.rgba.length, p.outputBytes);

      final ImageMemoryUsage defaults = await session.memoryUsage();
      expect(defaults.budgetBytes, 256 * 1024 * 1024);
      await session.setMemoryBudget(128 * 1024 * 1024);
      expect(
        (await session.memoryUsage()).budgetBytes,
        128 * 1024 * 1024,
      );
      final ImageMemoryUsage busy = await session.memoryUsage();
      expect(busy.totalLive, lessThanOrEqualTo(busy.budgetBytes));
      await session.setMemoryBudget(0);
      expect(
        (await session.memoryUsage()).budgetBytes,
        256 * 1024 * 1024,
      );
      await view.close();
      await input.close();
    });

    test(
      'explicit cacheBudget > 0: second identical render is a zero-decode '
      'cache hit with cache_bytes and stats, revision change misses',
      () async {
        final QuirewiseBrowseSession session =
            await QuirewiseBrowseSession.load(
          libraryPath: libraryPath(),
          options: const BrowseSessionOptions(
            workers: 2,
            queueDepth: 8,
            cacheBudget: 1 << 20,
          ),
        );
        addTearDown(session.close);
        final BrowseInput input = await session.openInput(
          viewFx('png/photo_3840x2160.png'),
        );
        final BrowseView view = await session.createView(input, revision: 1);
        final ImageViewResult r1 = await view.render(_bigReq);
        expect(r1.fromCache, isFalse);
        final ImageViewResult r2 = await view.render(_bigReq);
        expect(r2.fromCache, isTrue);
        expect(r2.decodedBytes, 0);
        expect(r2.workingBytes, 0);
        expect(r2.cacheBytes, 512 * 512 * 4);
        expect(r2.rgba, orderedEquals(r1.rgba));
        final ImageCacheStats stats = await session.cacheStats();
        expect(stats.hits, 1);
        expect(stats.misses, 1);
        expect(stats.entries, 1);
        expect(stats.bytes, 512 * 512 * 4);

        // Force eviction / invalidation: a newer revision never serves the
        // old pixels and clears the old entry from the cache.
        await session.invalidateRevision(1);
        expect((await session.cacheStats()).entries, 0);
        final ImageViewResult r3 = await view.render(_bigReq);
        expect(r3.fromCache, isFalse);
        final BrowseView view2 = await session.createView(input, revision: 2);
        final ImageViewResult r4 = await view2.render(_bigReq);
        expect(r4.fromCache, isFalse);
        expect(r4.rgba, orderedEquals(r1.rgba));
        await view.close();
        await view2.close();
        await input.close();
      },
    );

    test('explicit cacheBudget 0 is strict zero retention (no default cache)',
        () async {
      final QuirewiseBrowseSession session = await QuirewiseBrowseSession.load(
        libraryPath: libraryPath(),
        options: const BrowseSessionOptions(
          workers: 1,
          queueDepth: 8,
          cacheBudget: 0,
        ),
      );
      addTearDown(session.close);
      final BrowseInput input = await session.openInput(
        viewFx('png/photo_3840x2160.png'),
      );
      final BrowseView view = await session.createView(input, revision: 1);
      final ImageViewResult r1 = await view.render(_bigReq);
      final ImageViewResult r2 = await view.render(_bigReq);
      expect(r1.fromCache, isFalse);
      expect(r2.fromCache, isFalse);
      expect(r2.decodedBytes, greaterThan(0));
      expect(r2.cacheBytes, 0);
      expect(r2.rgba, orderedEquals(r1.rgba));
      final ImageCacheStats stats = await session.cacheStats();
      expect(stats.entries, 0);
      expect(stats.bytes, 0);
      await view.close();
      await input.close();
    });

    test('cache clear and a zero-byte cap evict and stop retention',
        () async {
      final QuirewiseBrowseSession session = await QuirewiseBrowseSession.load(
        libraryPath: libraryPath(),
        options: const BrowseSessionOptions(
          workers: 1,
          queueDepth: 8,
          cacheBudget: 1 << 20,
        ),
      );
      addTearDown(session.close);
      final BrowseInput input = await session.openInput(
        viewFx('png/photo_3840x2160.png'),
      );
      final BrowseView view = await session.createView(input, revision: 1);
      final ImageViewResult r1 = await view.render(_bigReq);
      expect((await view.render(_bigReq)).fromCache, isTrue);
      await session.clearCache();
      expect((await session.cacheStats()).entries, 0);
      final ImageViewResult r3 = await view.render(_bigReq);
      expect(r3.fromCache, isFalse);
      expect(r3.rgba, orderedEquals(r1.rgba));

      await session.setCacheBudget(0);
      expect((await session.cacheStats()).entries, 0);
      final ImageViewResult r4 = await view.render(_bigReq);
      expect(r4.fromCache, isFalse);
      expect(r4.cacheBytes, 0);
      await view.close();
      await input.close();
    });

    test('default auto mode (cacheBudget omitted) still renders correctly',
        () async {
      final QuirewiseBrowseSession session = await QuirewiseBrowseSession.load(
        libraryPath: libraryPath(),
        options: const BrowseSessionOptions(workers: 1, queueDepth: 8),
      );
      addTearDown(session.close);
      final BrowseInput input = await session.openInput(
        viewFx('png/rgba-pattern-9x7.png'),
      );
      final BrowseView view = await session.createView(input);
      final ImageViewResult r1 = await view.render(_patternReq);
      final ImageViewResult r2 = await view.render(_patternReq);
      expect(r2.rgba, orderedEquals(r1.rgba));
      expect((await session.memoryUsage()).totalLive,
          lessThanOrEqualTo(256 * 1024 * 1024));
      await view.close();
      await input.close();
    });
  });
}
