// M6-3 real-library tests: executor/jobs, output cache, accounting, shutdown
// (sync wrappers) and the asynchronous QuirewiseBrowseSession (worker isolate,
// cancel, generation/stale, close-during-flip, cache, accounting, Dart copy
// counters, caller-isolate responsiveness).
import 'dart:async';
import 'dart:io';
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';
import 'package:quirewise_image/src/constants.dart';
import 'package:test/test.dart';

import 'support.dart';

Uint8List viewFx(String relative) =>
    File('test/fixtures/view/$relative').readAsBytesSync();

Matcher throwsImage(ImageFailure code, String detail) => throwsA(
  isA<ImageSdkException>()
      .having((ImageSdkException e) => e.code, 'code', code)
      .having((ImageSdkException e) => e.detail, 'detail', detail),
);

const ImageViewRequest _patternReq = ImageViewRequest(
  viewportWidth: 9,
  viewportHeight: 7,
);
const ImageViewRequest _bigReq = ImageViewRequest(
  viewportWidth: 512,
  viewportHeight: 512,
);

void main() {
  group('M6-3 sync cache and executor wrappers', () {
    late QuirewiseImageRuntime runtime;
    setUp(() => runtime = testRuntime());
    tearDown(() => runtime.close());

    test(
      'view cache: a miss stores the output; a hit is FROM_CACHE with zero decoded/working bytes',
      () async {
        final input = await runtime.openInput(
          viewFx('png/rgba-pattern-9x7.png'),
        );
        final cache = runtime.createCache(maxBytes: 1 << 20);
        final view = await input.createView(cache: cache, revision: 7);
        final r1 = await view.render(_patternReq);
        expect(r1.flags, qwiViewFlagPostCrop);
        expect(r1.fromCache, isFalse);
        expect(r1.decodedBytes, 9 * 7 * 4);
        expect(r1.workingBytes, 9 * 7 * 4);
        expect(r1.outputBytes, 9 * 7 * 4);
        expect(r1.cacheBytes, 9 * 7 * 4);
        expect(r1.generation, 1);
        final r2 = await view.render(_patternReq);
        expect(r2.flags, qwiViewFlagPostCrop | qwiViewFlagFromCache);
        expect(r2.fromCache, isTrue);
        expect(r2.decodedBytes, 0);
        expect(r2.workingBytes, 0);
        expect(r2.outputBytes, 9 * 7 * 4);
        expect(r2.cacheBytes, 9 * 7 * 4);
        expect(r2.generation, 2);
        expect(r2.rgba, orderedEquals(r1.rgba));

        final ImageCacheStats s = cache.stats();
        expect(s.hits, 1);
        expect(s.misses, 1);
        expect(s.stores, 1);
        expect(s.entries, 1);
        expect(s.bytes, 9 * 7 * 4);
        expect(s.peakBytes, 9 * 7 * 4);
        expect(s.evictions, 0);
        expect(s.rejectedTooLarge, 0);
        expect(s.invalidations, 0);
        expect(s.maxBytes, 1 << 20);

        // A different caller revision is a different cache key: it misses.
        final ImageView other = await input.createView(
          cache: cache,
          revision: 8,
        );
        final r3 = await other.render(_patternReq);
        expect(r3.flags, qwiViewFlagPostCrop);
        expect(r3.fromCache, isFalse);
        expect(r3.decodedBytes, 9 * 7 * 4);
        expect(r3.generation, 1);
        expect(cache.stats().misses, 2);
        expect(cache.stats().entries, 2);

        await view.close();
        await other.close();
        await input.close();
      },
    );

    test(
      'cache key follows source content: new bytes at the same dims never serve the old output',
      () async {
        final inputA = await runtime.openInput(
          viewFx('png/rgba-pattern-9x7.png'),
        );
        final inputB = await runtime.openInput(
          viewFx('png/rgba-pattern-9x7-alt.png'),
        );
        final infoA = await inputA.info();
        final infoB = await inputB.info();
        expect(infoA.contentTag, isNot(infoB.contentTag));
        final cache = runtime.createCache(maxBytes: 1 << 20);
        final viewA = await inputA.createView(cache: cache, revision: 2);
        final a1 = await viewA.render(_patternReq);
        expect(a1.fromCache, isFalse);
        final a2 = await viewA.render(_patternReq);
        expect(a2.fromCache, isTrue);
        expect(a2.rgba, orderedEquals(a1.rgba));

        final viewB = await inputB.createView(cache: cache, revision: 2);
        final b1 = await viewB.render(_patternReq);
        expect(
          b1.fromCache,
          isFalse,
          reason: 'changed content must not hit the old tag',
        );
        expect(b1.decodedBytes, 9 * 7 * 4);
        expect(b1.cacheBytes, 9 * 7 * 4);
        expect(b1.rgba, isNot(orderedEquals(a1.rgba)));
        final ImageCacheStats st = cache.stats();
        expect(st.entries, 2);
        expect(st.hits, 1);
        expect(st.misses, 2);
        await viewA.close();
        await viewB.close();
        await inputA.close();
        await inputB.close();
      },
    );

    test(
      'cache invalidation: source tag, revision, clear, setBudget(0); new content/clear honors limits',
      () async {
        final input = await runtime.openInput(
          viewFx('png/rgba-pattern-9x7.png'),
        );
        final info = await input.info();
        final cache = runtime.createCache(maxBytes: 1 << 20);
        final view = await input.createView(cache: cache, revision: 12);
        await view.render(_patternReq); // miss, store
        await view.render(_patternReq); // hit
        var s = cache.stats();
        expect(s.hits, 1);
        expect(s.misses, 1);

        cache.invalidateRevision(12);
        s = cache.stats();
        expect(s.entries, 0);
        expect(s.bytes, 0);
        expect(s.invalidations, 1);
        expect((await view.render(_patternReq)).fromCache, isFalse);
        await view.render(_patternReq); // hit again
        cache.invalidateSource(info.contentTag);
        expect(cache.stats().entries, 0);
        expect(cache.stats().invalidations, 2);
        expect((await view.render(_patternReq)).fromCache, isFalse);

        // clear drops entries/bytes but keeps cumulative counters and peak_bytes.
        final ImageCacheStats before = cache.stats();
        cache.clear();
        final ImageCacheStats after = cache.stats();
        expect(after.entries, 0);
        expect(after.bytes, 0);
        expect(after.peakBytes, before.peakBytes);
        expect(after.stores, before.stores);
        expect(after.hits, before.hits);

        // maxEntryBytes too small: the output is decoded but not retained.
        cache.setBudget(0);
        final zero = await view.render(_patternReq);
        expect(zero.fromCache, isFalse);
        expect(zero.cacheBytes, 0);
        expect(cache.stats().entries, 0);

        cache.setBudget(1 << 20);
        final again = await view.render(_patternReq);
        expect(again.cacheBytes, 9 * 7 * 4);
        final hit = await view.render(_patternReq);
        expect(hit.fromCache, isTrue);
        await view.close();
        await input.close();
      },
    );

    test(
      'executor: current submit supersedes an older current job; stale yields no pixels',
      () async {
        final input = await runtime.openInput(
          viewFx('png/rgba-pattern-9x7.png'),
        );
        final view = await input.createView();
        final exec = runtime.createExecutor(workers: 2, queueDepth: 8);
        final job1 = exec.submit(view, _patternReq);
        final job2 = exec.submit(view, _patternReq);
        expect(job1.wait(timeoutMs: 5000), ImageJobState.succeeded);
        expect(job2.wait(timeoutMs: 5000), ImageJobState.succeeded);
        expect(
          () => job1.result(),
          throwsImage(ImageFailure.stale, 'job.stale'),
        );
        final r2 = job2.result();
        expect(r2.width, 9);
        expect(r2.height, 7);
        expect(r2.generation, 2); // the newer submit's generation is current
        expect(r2.flags & qwiViewFlagPostCrop, isNonZero);
        // Every result call returns a fresh copy of the same pixels.
        final r2b = job2.result();
        expect(r2b.rgba, orderedEquals(r2.rgba));
        await job1.close();
        await job2.close();
        expect(
          () => job2.poll(),
          throwsImage(ImageFailure.closed, 'closed.handle'),
        );
        await exec.close();
        expect(
          () => exec.submit(view, _patternReq),
          throwsImage(ImageFailure.closed, 'closed.handle'),
        );
        await view.close();
        await input.close();
      },
    );

    test(
      'prefetch is opt-in; it does not bump the generation and warms the cache for a current render',
      () async {
        final input = await runtime.openInput(
          viewFx('png/rgba-pattern-9x7.png'),
        );
        final cache = runtime.createCache(maxBytes: 1 << 20);
        final view = await input.createView(cache: cache, revision: 3);
        final off = runtime.createExecutor(workers: 1, queueDepth: 4);
        expect(
          () => off.submit(view, _patternReq, prefetch: true),
          throwsImage(ImageFailure.unsupported, 'view.prefetch_disabled'),
        );
        await off.close();

        final exec = runtime.createExecutor(
          workers: 1,
          queueDepth: 4,
          prefetch: true,
        );
        final prefetch = exec.submit(view, _patternReq, prefetch: true);
        expect(prefetch.wait(timeoutMs: 5000), ImageJobState.succeeded);
        final pr = prefetch.result();
        expect(pr.fromCache, isFalse);
        expect(pr.decodedBytes, 9 * 7 * 4);
        expect(pr.cacheBytes, 9 * 7 * 4);
        expect(
          pr.generation,
          0,
          reason: 'prefetch never bumps the view generation',
        );
        expect(cache.stats().entries, 1);
        await prefetch.close();

        final current = await view.render(_patternReq);
        expect(current.fromCache, isTrue);
        expect(current.decodedBytes, 0);
        expect(current.workingBytes, 0);
        expect(current.cacheBytes, 9 * 7 * 4);
        expect(current.generation, 1);

        exec.setPrefetch(false);
        expect(
          () => exec.submit(view, _patternReq, prefetch: true),
          throwsImage(ImageFailure.unsupported, 'view.prefetch_disabled'),
        );
        await exec.close();
        await view.close();
        await input.close();
      },
    );

    test(
      'live-jobs / queue limits are enforced at submit; executor options are validated; drain works',
      () async {
        final input = await runtime.openInput(
          viewFx('png/photo_3840x2160.png'),
        );
        final view = await input.createView();
        expect(
          () => runtime.createExecutor(workers: 65),
          throwsA(
            isA<ImageSdkException>()
                .having(
                  (ImageSdkException e) => e.code,
                  'code',
                  ImageFailure.outOfRange,
                )
                .having(
                  (ImageSdkException e) => e.detail,
                  'detail',
                  'executor.options',
                ),
          ),
        );
        final exec = runtime.createExecutor(
          workers: 1,
          queueDepth: 4,
          maxLiveJobs: 1,
        );
        final job1 = exec.submit(view, _bigReq);
        expect(
          () => exec.submit(view, _bigReq),
          throwsImage(ImageFailure.tooLarge, 'budget.live_jobs'),
        );
        expect(exec.drain(timeoutMs: 0), isFalse);
        job1.cancel();
        expect(job1.wait(timeoutMs: 5000)?.isTerminal, isTrue);
        expect(
          () => job1.result(),
          throwsImage(ImageFailure.cancelled, 'job.cancelled'),
        );
        await job1.close();
        expect(exec.drain(timeoutMs: 5000), isTrue);
        await exec.close();
        await view.close();
        await input.close();
      },
    );

    test(
      'accounting: live/peak categories, counters and the scratch-unknown flag',
      () async {
        final before = runtime.accounting();
        expect(before.flags & qwiAccountingFlagScratchUnknown, isNonZero);
        expect(before.scratchUnknown, isTrue);
        expect(
          before.scratchPeakBytes,
          -1,
        ); // UINT64_MAX through the 64-bit FFI int
        expect(before.sourceLive, 0);

        final input = await runtime.openInput(
          viewFx('png/rgba-pattern-9x7.png'),
        );
        final info = await input.info();
        expect(runtime.accounting().sourceLive, info.totalBytes);
        final cache = runtime.createCache(maxBytes: 1 << 20);
        final view = await input.createView(cache: cache, revision: 1);
        final a0 = runtime.accounting();
        final r1 = await view.render(_patternReq);
        final a1 = runtime.accounting();
        expect(a1.decodeCalls, greaterThan(a0.decodeCalls));
        expect(a1.copyCalls, greaterThan(a0.copyCalls));
        expect(a1.decodedPeak, greaterThanOrEqualTo(9 * 7 * 4));
        expect(a1.workingPeak, greaterThanOrEqualTo(9 * 7 * 4));
        expect(a1.outputPeak, greaterThanOrEqualTo(r1.outputBytes));
        expect(a1.cacheLive, 9 * 7 * 4);
        expect(a1.cachePeak, greaterThanOrEqualTo(9 * 7 * 4));
        expect(a1.sourceLive, info.totalBytes);
        expect(a1.sourcePeak, greaterThanOrEqualTo(info.totalBytes));

        final r2 = await view.render(_patternReq);
        expect(r2.fromCache, isTrue);
        final a2 = runtime.accounting();
        expect(a2.cacheHits, greaterThan(a1.cacheHits));
        expect(a2.cacheMisses, a1.cacheMisses);
        expect(
          a2.decodeCalls,
          a1.decodeCalls,
          reason: 'a cache hit never decodes',
        );
        expect(a2.cacheLive, 9 * 7 * 4);

        // job metadata: a live job handle is accounted while it exists.
        final exec = runtime.createExecutor(workers: 1, queueDepth: 4);
        final job = exec.submit(
          view,
          const ImageViewRequest(viewportWidth: 10, viewportHeight: 8),
        );
        final a3 = runtime.accounting();
        expect(a3.jobMetadataPeak, greaterThan(0));
        await job.close();
        await exec.close();
        final a4 = runtime.accounting();
        expect(a4.jobMetadataLive, 0);
        await view.close();
        await input.close();
      },
    );

    test(
      'context shutdown refuses new work, cancels jobs; accounting stays usable; repeatable',
      () async {
        final input = await runtime.openInput(
          viewFx('png/photo_3840x2160.png'),
        );
        final view = await input.createView();
        final exec = runtime.createExecutor(workers: 1, queueDepth: 4);
        final job = exec.submit(view, _bigReq);
        final bool first = runtime.shutdown(timeoutMs: 0);
        // With a 4K job still pending the zero-timeout attempt usually times
        // out; either way the context is now shut down.
        expect(first, isA<bool>());
        await expectLater(
          view.render(_bigReq),
          throwsImage(ImageFailure.closed, 'context.closed'),
        );
        expect(
          () => exec.submit(view, _bigReq),
          throwsImage(ImageFailure.closed, 'context.closed'),
        );
        await expectLater(
          runtime.openInput(viewFx('png/rgba-pattern-9x7.png')),
          throwsImage(ImageFailure.closed, 'context.closed'),
        );
        expect(
          () => runtime.createCache(),
          throwsImage(ImageFailure.closed, 'context.closed'),
        );

        final bool drained = runtime.shutdown(timeoutMs: 5000);
        expect(drained, isTrue);
        expect(
          runtime.shutdown(timeoutMs: 5000),
          isTrue,
        ); // repeatable / idempotent
        final state = job.wait(timeoutMs: 5000);
        expect(state, ImageJobState.cancelled);
        expect(
          () => job.result(),
          throwsImage(ImageFailure.cancelled, 'job.cancelled'),
        );
        final acc = runtime.accounting();
        expect(acc.scratchUnknown, isTrue);
        await job.close();
        await exec.close();
        await view.close();
        await input.close();
      },
    );
  });

  group('M6-3 async browse session', () {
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

    test(
      'probe/open/info/frameInfo/thumbnail run in the worker and match the synchronous runtime',
      () async {
        final bytes = viewFx('png/rgba-pattern-9x7.png');
        final ImageSourceInfo info = await session.probe(bytes);
        expect(info.detect, ImageDetection.supported);
        expect(info.format, 'png');
        expect(info.displayWidth, 9);
        final BrowseInput input = await session.openInput(bytes);
        expect(input.info.totalBytes, 227);
        expect(input.info.contentTag, info.contentTag);
        final frame = await input.frameInfo(0);
        expect(frame.index, 0);
        expect(frame.kind, ImageFrameKind.defaultImage);
        final ImageThumbnail thumb = await input.thumbnail(
          boxWidth: 256,
          boxHeight: 256,
        );
        expect(thumb.width, 9);
        expect(thumb.height, 7);
        expect(session.dartCopyBytes, greaterThanOrEqualTo(thumb.rgba.length));
        expect(session.dartCopyCount, greaterThanOrEqualTo(1));

        final sync = testRuntime();
        try {
          final syncThumb = await (await sync.openInput(
            bytes,
          )).thumbnail(boxWidth: 256, boxHeight: 256);
          expect(thumb.rgba, orderedEquals(syncThumb.rgba));
          final syncInfo = await sync.probe(bytes);
          expect(info.contentTag, syncInfo.contentTag);
        } finally {
          await sync.close();
        }
        final caps = await session.formatCapabilities('png');
        expect(caps.format, 'png');
        expect(caps.operations, isNot(0));
        await input.close();
        await expectLater(
          input.frameInfo(0),
          throwsImage(ImageFailure.closed, 'closed.handle'),
        );
      },
    );

    test(
      'session render equals the synchronous view; outputs are Dart-owned copies counted separately',
      () async {
        final bytes = viewFx('png/rgba-pattern-9x7.png');
        final BrowseInput input = await session.openInput(bytes);
        final BrowseView view = await session.createView(input);
        final ImageViewCost cost = await view.estimate(_patternReq);
        expect(cost.outputWidth, 9);
        expect(cost.outputHeight, 7);
        final int before = session.dartCopyBytes;
        final ImageViewResult result = await view.render(_patternReq);
        expect(result.width, 9);
        expect(result.height, 7);
        expect(session.dartCopyBytes, before + result.rgba.length);
        expect(session.dartCopyCount, 1);

        final sync = testRuntime();
        try {
          final ImageView sv = await (await sync.openInput(bytes)).createView();
          final ImageViewResult sr = await sv.render(_patternReq);
          expect(result.rgba, orderedEquals(sr.rgba));
        } finally {
          await sync.close();
        }
        final Uint8List kept = result.rgba;
        await session.close();
        expect(kept.length, 9 * 7 * 4); // still a Dart-owned buffer after close
      },
    );

    test(
      'the caller isolate stays responsive during a 4K job (timer gap measurement)',
      () async {
        final input = await session.openInput(
          viewFx('png/photo_3840x2160.png'),
        );
        final view = await session.createView(input);
        final Stopwatch watch = Stopwatch()..start();
        int last = watch.elapsedMilliseconds;
        int ticks = 0;
        final List<int> gaps = <int>[];
        final Timer timer = Timer.periodic(const Duration(milliseconds: 2), (
          _,
        ) {
          final int now = watch.elapsedMilliseconds;
          gaps.add(now - last);
          last = now;
          ticks++;
        });
        final ImageViewResult result = await view.render(_bigReq);
        timer.cancel();
        final int maxGap = gaps.isEmpty
            ? 0
            : gaps.reduce((a, b) => a > b ? a : b);
        // ignore: avoid_print
        print(
          'M6-3 responsiveness: 4K render ${watch.elapsedMilliseconds}ms, timer ticks=$ticks, maxGap=${maxGap}ms',
        );
        expect(result.width, 512);
        expect(result.height, 512);
        expect(
          ticks,
          greaterThan(0),
          reason: 'the caller event loop must run during the 4K job',
        );
        expect(
          maxGap,
          lessThan(200),
          reason: 'the caller isolate must not block on the 4K decode',
        );
        expect(session.dartCopyBytes, greaterThanOrEqualTo(result.rgba.length));
        await view.close();
        await input.close();
      },
    );

    test(
      'queued cancel is immediate and delivers no pixels while the worker is busy',
      () async {
        final input = await session.openInput(
          viewFx('png/photo_3840x2160.png'),
        );
        final view = await session.createView(input);
        final BrowseJob a = await view.submit(_bigReq);
        final BrowseJob b = await view.submit(
          const ImageViewRequest(viewportWidth: 513, viewportHeight: 512),
        );
        // b is queued behind a's 4K decode on the single worker is not guaranteed
        // with two workers, but cancelling it must be prompt either way.
        final Stopwatch watch = Stopwatch()..start();
        b.cancel();
        await expectLater(
          b.result,
          throwsImage(ImageFailure.cancelled, 'job.cancelled'),
        );
        final int elapsed = watch.elapsedMilliseconds;
        // ignore: avoid_print
        print('M6-3 queued cancel: ${elapsed}ms');
        expect(elapsed, lessThan(1000));
        // a was superseded by b's submit even though b was cancelled: stale.
        await expectLater(
          a.result,
          throwsA(
            anyOf(
              isA<ImageSdkException>().having(
                (ImageSdkException e) => e.code,
                'code',
                ImageFailure.stale,
              ),
              isA<ImageSdkException>().having(
                (ImageSdkException e) => e.code,
                'code',
                ImageFailure.cancelled,
              ),
            ),
          ),
        );
        final r = await view.render(_patternReq);
        expect(r.width, 9);
        await view.close();
        await input.close();
      },
    );

    test(
      'queued cancel on a single-worker session is immediate (state queued, then cancelled)',
      () async {
        final QuirewiseBrowseSession s = await QuirewiseBrowseSession.load(
          libraryPath: libraryPath(),
          options: const BrowseSessionOptions(
            workers: 1,
            queueDepth: 8,
            cacheBudget: 0,
          ),
        );
        try {
          final input = await s.openInput(viewFx('png/photo_3840x2160.png'));
          final view = await s.createView(input);
          final BrowseJob a = await view.submit(_bigReq);
          final Stopwatch startWait = Stopwatch()..start();
          while ((await a.poll()) != ImageJobState.running &&
              startWait.elapsedMilliseconds < 5000) {
            await Future<void>.delayed(const Duration(milliseconds: 1));
          }
          expect(await a.poll(), ImageJobState.running);
          final BrowseJob b = await view.submit(
            const ImageViewRequest(viewportWidth: 513, viewportHeight: 512),
          );
          expect(
            await b.poll(),
            ImageJobState.queued,
            reason: 'the only worker is busy with a',
          );
          final Stopwatch watch = Stopwatch()..start();
          b.cancel();
          await expectLater(
            b.result,
            throwsImage(ImageFailure.cancelled, 'job.cancelled'),
          );
          final int elapsed = watch.elapsedMilliseconds;
          // ignore: avoid_print
          print('M6-3 queued-only cancel: ${elapsed}ms');
          expect(elapsed, lessThan(1000));
          await expectLater(
            a.result,
            throwsA(
              anyOf(
                isA<ImageSdkException>().having(
                  (ImageSdkException e) => e.code,
                  'code',
                  ImageFailure.stale,
                ),
                isA<ImageSdkException>().having(
                  (ImageSdkException e) => e.code,
                  'code',
                  ImageFailure.cancelled,
                ),
              ),
            ),
          );
          final r = await view.render(_patternReq);
          expect(r.width, 9);
          await view.close();
          await input.close();
        } finally {
          await s.close();
        }
      },
    );

    test(
      'running cancel aborts a 4K job (cooperative), reports cancelled and no pixels',
      () async {
        final input = await session.openInput(
          viewFx('png/photo_3840x2160.png'),
        );
        final view = await session.createView(input);
        final BrowseJob job = await view.submit(
          const ImageViewRequest(viewportWidth: 600, viewportHeight: 400),
        );
        final Stopwatch waitState = Stopwatch()..start();
        while ((await job.poll()) != ImageJobState.running &&
            waitState.elapsedMilliseconds < 5000) {
          await Future<void>.delayed(const Duration(milliseconds: 1));
        }
        expect((await job.poll()), ImageJobState.running);
        final int copiesBefore = session.dartCopyCount;
        final Stopwatch watch = Stopwatch()..start();
        job.cancel();
        await expectLater(
          job.result,
          throwsImage(ImageFailure.cancelled, 'job.cancelled'),
        );
        final int elapsed = watch.elapsedMilliseconds;
        // ignore: avoid_print
        print('M6-3 running cancel: ${elapsed}ms');
        expect(elapsed, lessThan(2000));
        expect(
          session.dartCopyCount,
          copiesBefore,
          reason: 'cancelled jobs deliver no pixels',
        );
        final r = await view.render(_patternReq);
        expect(r.width, 9);
        await view.close();
        await input.close();
      },
    );

    test(
      'A→B→A: the later jobs win; a job that finished first but was superseded is stale',
      () async {
        final input = await session.openInput(
          viewFx('png/photo_3840x2160.png'),
        );
        final view = await session.createView(input);
        const ImageViewRequest small = ImageViewRequest(
          viewportWidth: 16,
          viewportHeight: 16,
        );
        const ImageViewRequest heavy = ImageViewRequest(
          viewportWidth: 1024,
          viewportHeight: 1024,
        );
        // Warm the cache for "small" so B is a fast cache hit.
        await view.render(small);
        // A: slow 4K decode.  Then B: fast cache hit.  Then A again, submitted
        // synchronously before any await so main-side latest-seq is updated
        // before B's result message can be processed.
        // Attach both error matchers before yielding to the next submission.
        // A cache hit can complete with job.stale before submit returns A2.
        final BrowseJob a = await view.submit(heavy);
        final staleA = expectLater(
          a.result,
          throwsImage(ImageFailure.stale, 'job.stale'),
        );
        final BrowseJob b = await view.submit(small);
        final staleB = expectLater(
          b.result,
          throwsImage(ImageFailure.stale, 'job.stale'),
        );
        final BrowseJob a2 = await view.submit(heavy);

        await staleB;
        // B's worker state succeeded, yet its pixels were suppressed: it was
        // superseded before delivery.  At that point A had not finished.
        expect(b.terminalState, ImageJobState.succeeded);
        expect(
          a.terminalState,
          isNull,
          reason: 'A (slow) is still running when fast B finished',
        );
        await staleA;
        final ImageViewResult r = await a2.result;
        expect(r.width, 1024);
        expect(r.height, 1024);
        expect(r.generation, greaterThan(0));
        expect(r.rgba.length, 1024 * 1024 * 4);
        await view.close();
        await input.close();
      },
    );

    test(
      'close during flip fails pending jobs with cancelled, delivers no late pixels, is idempotent',
      () async {
        final input = await session.openInput(
          viewFx('png/photo_3840x2160.png'),
        );
        final view = await session.createView(input);
        final BrowseJob job = await view.submit(_bigReq);
        final Future<ImageEditOutcome> outcome = _capture(job.result);
        final int copiesBefore = session.dartCopyBytes;
        await session.close();
        final ImageEditOutcome res = await outcome;
        expect(res.error?.code, ImageFailure.cancelled);
        expect(res.error?.detail, 'job.cancelled');
        expect(session.isClosed, isTrue);
        expect(session.outstandingJobs, 0);
        await Future<void>.delayed(const Duration(milliseconds: 100));
        expect(
          session.dartCopyBytes,
          copiesBefore,
          reason: 'no late pixel delivery after close',
        );
        await session.close(); // second close is fine
        await expectLater(
          session.cacheStats(),
          throwsImage(ImageFailure.closed, 'closed.handle'),
        );
        await expectLater(
          session.openInput(viewFx('png/rgba-pattern-9x7.png')),
          throwsImage(ImageFailure.closed, 'closed.handle'),
        );
      },
    );

    test(
      'cache via session: hit after miss; new content and invalidations are never served; stats',
      () async {
        final bytesA = viewFx('png/rgba-pattern-9x7.png');
        final bytesB = viewFx('png/rgba-pattern-9x7-alt.png');
        final inputA = await session.openInput(bytesA);
        final inputB = await session.openInput(bytesB);
        final viewA = await session.createView(inputA, revision: 5);
        final r1 = await viewA.render(_patternReq);
        expect(r1.fromCache, isFalse);
        expect(r1.cacheBytes, 9 * 7 * 4);
        final r2 = await viewA.render(_patternReq);
        expect(r2.fromCache, isTrue);
        expect(r2.decodedBytes, 0);
        expect(r2.workingBytes, 0);
        expect(r2.cacheBytes, 9 * 7 * 4);
        var stats = await session.cacheStats();
        expect(stats.hits, 1);
        expect(stats.misses, 1);
        expect(stats.entries, 1);

        final viewB = await session.createView(inputB, revision: 5);
        final rb = await viewB.render(_patternReq);
        expect(
          rb.fromCache,
          isFalse,
          reason: 'same path/new bytes must not hit the old cache entry',
        );
        expect(rb.rgba, isNot(orderedEquals(r1.rgba)));
        stats = await session.cacheStats();
        expect(stats.entries, 2);
        expect(stats.misses, 2);

        await session.invalidateSource(inputA.info.contentTag);
        expect((await session.cacheStats()).entries, 1);
        expect((await viewA.render(_patternReq)).fromCache, isFalse);
        await session.invalidateRevision(5);
        expect((await session.cacheStats()).entries, 0);
        await viewA.render(_patternReq);
        await viewA.render(_patternReq);
        expect((await session.cacheStats()).hits, greaterThanOrEqualTo(2));
        await session.clearCache();
        expect((await session.cacheStats()).entries, 0);
        await session.setCacheBudget(0);
        final zero = await viewA.render(_patternReq);
        expect(zero.cacheBytes, 0);
        expect(zero.fromCache, isFalse);
        await session.setCacheBudget(1 << 20);
        final re = await viewA.render(_patternReq);
        expect(re.cacheBytes, 9 * 7 * 4);
        expect((await viewA.render(_patternReq)).fromCache, isTrue);
        await viewA.close();
        await viewB.close();
        await inputA.close();
        await inputB.close();
      },
    );

    test(
      'prefetch warms the cache for a later current render; prefetch is opt-in and togglable',
      () async {
        final input = await session.openInput(
          viewFx('png/rgba-pattern-9x7.png'),
        );
        final view = await session.createView(input, revision: 2);
        final BrowseJob prefetch = await view.submit(
          _patternReq,
          prefetch: true,
        );
        final ImageViewResult pr = await prefetch.result;
        expect(pr.flags, qwiViewFlagPostCrop);
        expect(pr.generation, 0);
        expect(pr.cacheBytes, 9 * 7 * 4);
        final ImageViewResult cur = await view.render(_patternReq);
        expect(cur.fromCache, isTrue);
        expect(cur.flags, qwiViewFlagPostCrop | qwiViewFlagFromCache);
        expect(cur.decodedBytes, 0);
        expect(cur.workingBytes, 0);
        expect(cur.cacheBytes, 9 * 7 * 4);
        expect(cur.generation, 1);

        await session.setPrefetch(false);
        await expectLater(
          view.submit(_patternReq, prefetch: true),
          throwsImage(ImageFailure.unsupported, 'view.prefetch_disabled'),
        );
        await session.setPrefetch(true);
        final BrowseJob p2 = await view.submit(_patternReq, prefetch: true);
        final ImageViewResult p2r = await p2.result;
        expect(p2r.fromCache, isTrue);
        expect(
          p2r.generation,
          1,
          reason: 'prefetch never bumps the generation',
        );
        expect(await session.drain(timeoutMs: 5000), isTrue);
        await view.close();
        await input.close();
      },
    );

    test(
      'prefetch is OFF by default (separate session): submit prefetch fails view.prefetch_disabled',
      () async {
        final QuirewiseBrowseSession s = await QuirewiseBrowseSession.load(
          libraryPath: libraryPath(),
        );
        try {
          final input = await s.openInput(viewFx('png/rgba-pattern-9x7.png'));
          final view = await s.createView(input);
          await expectLater(
            view.submit(_patternReq, prefetch: true),
            throwsImage(ImageFailure.unsupported, 'view.prefetch_disabled'),
          );
          // cache budget 0 = disabled: the same render twice is never FROM_CACHE.
          final a = await view.render(_patternReq);
          final b = await view.render(_patternReq);
          expect(a.fromCache, isFalse);
          expect(b.fromCache, isFalse);
          expect(b.cacheBytes, 0);
          await view.close();
          await input.close();
        } finally {
          await s.close();
        }
      },
    );

    test(
      'accounting categories, Dart copy counters and no double counting',
      () async {
        final input = await session.openInput(
          viewFx('png/rgba-pattern-9x7.png'),
        );
        final view = await session.createView(input);
        final ImageAccounting a0 = await session.accounting();
        expect(a0.scratchUnknown, isTrue);
        expect(a0.scratchPeakBytes, -1);
        expect(a0.sourceLive, 227);
        expect(session.dartCopyBytes, 0);
        final ImageViewResult r = await view.render(_patternReq);
        final ImageAccounting a1 = await session.accounting();
        expect(a1.decodeCalls, greaterThan(a0.decodeCalls));
        expect(a1.cacheLive, r.cacheBytes);
        expect(a1.cachePeak, greaterThanOrEqualTo(r.cacheBytes));
        expect(a1.decodedPeak, greaterThanOrEqualTo(r.decodedBytes));
        expect(a1.workingPeak, greaterThanOrEqualTo(r.workingBytes));
        expect(a1.outputPeak, greaterThanOrEqualTo(r.outputBytes));
        expect(a1.sourcePeak, greaterThanOrEqualTo(a1.sourceLive));
        expect(session.dartCopyBytes, r.rgba.length);
        expect(session.dartCopyCount, 1);
        final ImageViewResult hit = await view.render(_patternReq);
        expect(hit.fromCache, isTrue);
        final ImageAccounting a2 = await session.accounting();
        expect(a2.cacheHits, greaterThan(a1.cacheHits));
        expect(a2.decodeCalls, a1.decodeCalls);
        expect(session.dartCopyBytes, r.rgba.length + hit.rgba.length);
        await view.close();
        await input.close();
      },
    );

    test(
      'session budget live jobs and setBudget: second submit is refused budget.live_jobs',
      () async {
        final QuirewiseBrowseSession s = await QuirewiseBrowseSession.load(
          libraryPath: libraryPath(),
          options: const BrowseSessionOptions(
            workers: 1,
            queueDepth: 4,
            prefetch: true,
            maxLiveJobs: 1,
            cacheBudget: 0,
          ),
        );
        try {
          final input = await s.openInput(viewFx('png/photo_3840x2160.png'));
          final view = await s.createView(input);
          final BrowseJob a = await view.submit(_bigReq);
          await expectLater(
            view.submit(_bigReq),
            throwsImage(ImageFailure.tooLarge, 'budget.live_jobs'),
          );
          final out = await _capture(a.result);
          // The first job might have been superseded or completed; either way it
          // is terminal and its handle can go away.
          expect(
            out.error == null ||
                out.error!.code == ImageFailure.stale ||
                out.error!.code == ImageFailure.cancelled,
            isTrue,
          );
          expect(await s.drain(timeoutMs: 5000), isTrue);
          // After the job is gone a fresh submit is accepted.
          final BrowseJob b = await view.submit(
            const ImageViewRequest(viewportWidth: 32, viewportHeight: 32),
          );
          final ImageViewResult br = await b.result;
          expect(br.width, 32);
          await view.close();
          await input.close();
        } finally {
          await s.close();
        }
      },
    );
  });
}

class ImageEditOutcome {
  ImageEditOutcome({this.value, this.error});
  final ImageViewResult? value;
  final ImageSdkException? error;
}

Future<ImageEditOutcome> _capture(Future<ImageViewResult> future) async {
  try {
    return ImageEditOutcome(value: await future);
  } on ImageSdkException catch (e) {
    return ImageEditOutcome(error: e);
  }
}
