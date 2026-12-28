// M7 real-library tests: file-backed positional browse input
// (`QuirewiseBrowseSession.openInputFile`), Dart reader counters and their
// agreement with the native source counters, handle/session lifecycle,
// error mapping and caller-isolate responsiveness.  Every test runs against
// the real installed library named by QWI_LIBRARY; nothing is simulated.
import 'dart:async';
import 'dart:io';
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';
import 'package:test/test.dart';

import 'support.dart';

Uint8List viewFx(String relative) =>
    File('test/fixtures/view/$relative').readAsBytesSync();

String viewFxPath(String relative) =>
    File('test/fixtures/view/$relative').absolute.path;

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
  group('M7 openInputFile', () {
    late QuirewiseBrowseSession session;

    setUp(() async {
      session = await QuirewiseBrowseSession.load(
        libraryPath: libraryPath(),
        options: const BrowseSessionOptions(
          workers: 2,
          queueDepth: 8,
          cacheBudget: 1 << 20,
        ),
      );
    });

    tearDown(() async {
      await session.close();
    });

    test(
      'a file-backed input matches the byte-backed input: facts and pixels',
      () async {
        final QuirewiseImageRuntime sync = testRuntime();
        addTearDown(sync.close);
        final ImageInput syncInput = await sync.openInput(
          viewFx('png/rgba-pattern-9x7.png'),
        );
        final ImageView syncView = await syncInput.createView();
        final ImageViewResult expected = await syncView.render(_patternReq);
        await syncView.close();
        await syncInput.close();

        final BrowseInput input = await session.openInputFile(
          viewFxPath('png/rgba-pattern-9x7.png'),
        );
        final ImageSourceInfo info = input.info;
        expect(info.format, 'png');
        expect(info.storedWidth, 9);
        expect(info.storedHeight, 7);
        expect(info.displayWidth, 9);
        expect(info.displayHeight, 7);
        expect(info.frameCount, 1);
        expect(info.bitDepth, 8);
        expect(info.channels, 4);
        expect(info.requestedBytes, greaterThan(0));
        expect(info.readBytes, info.requestedBytes);

        final BrowseView view = await session.createView(input, revision: 3);
        final ImageViewResult got = await view.render(_patternReq);
        expect(got.width, 9);
        expect(got.height, 7);
        expect(got.rgba, orderedEquals(expected.rgba));
        expect(got.generation, 1);
        await view.close();
        await input.close();
      },
    );

    test(
      'file open reads only what native calls request; Dart reader counters '
      'agree with native requested/read counters; reset clears them',
      () async {
        final BrowseInput input = await session.openInputFile(
          viewFxPath('png/photo_3840x2160.png'),
        );
        final int fileBytes = File(viewFxPath('png/photo_3840x2160.png'))
            .lengthSync();
        expect(input.info.readerBacked, isTrue);
        final ImageReaderStats opened = await input.readerStats();
        expect(opened.calls, greaterThan(0));
        expect(opened.requestedBytes, greaterThan(0));
        expect(opened.bytes, greaterThan(0));
        expect(
          opened.bytes,
          lessThan(fileBytes),
          reason: 'opening must not preload the whole encoded file',
        );
        expect(opened.maxRequest, greaterThan(0));
        expect(opened.shortReads, 0);
        expect(opened.minOffset, greaterThanOrEqualTo(0));
        expect(opened.maxEnd, greaterThanOrEqualTo(opened.minOffset));
        expect(opened.maxEnd, lessThanOrEqualTo(fileBytes));
        expect(opened.requestedBytes, greaterThanOrEqualTo(opened.bytes));

        final ImageSourceInfo openInfo = await input.refreshInfo();
        expect(
          openInfo.readBytes,
          opened.bytes,
          reason: 'native read_bytes must equal Dart supplied bytes',
        );
        expect(openInfo.requestedBytes, opened.bytes);

        final BrowseView view = await session.createView(input, revision: 1);
        final ImageViewResult r = await view.render(_bigReq);
        expect(r.width, 512);
        expect(r.height, 512);
        final ImageSourceInfo midInfo = await input.refreshInfo();
        // readerStats(reset: true) snapshots everything since the input was
        // opened (or since the last reset) before clearing.  refreshInfo does
        // not read the source, so the snapshot equals the native cumulative
        // requested/read counters.
        final ImageReaderStats rendered = await input.readerStats(reset: true);
        expect(rendered.calls, greaterThan(0));
        expect(rendered.bytes, greaterThan(0));
        final ImageSourceInfo afterInfo = await input.refreshInfo();
        expect(rendered.bytes, midInfo.readBytes);
        expect(midInfo.readBytes, greaterThan(opened.bytes));
        expect(afterInfo.readBytes, 0);
        // One sequential scan may read at most 1.05x the compressed stream
        // (M7-0 read-amplification bound); the snapshot above is cumulative
        // from open, so subtract the open-phase bytes.
        expect(
          rendered.bytes - opened.bytes,
          lessThanOrEqualTo((fileBytes * 1.05).ceil()),
          reason: 'a viewport scan must stay within 1.05x the compressed stream',
        );

        // Cache hit: no reader traffic at all.
        final ImageViewResult hit = await view.render(_bigReq);
        final ImageReaderStats cached = await input.readerStats(reset: true);
        expect(cached.calls, 0);
        expect(cached.bytes, 0);
        expect(cached.requestedBytes, 0);
        expect(cached.minOffset, -1);
        expect(cached.maxEnd, 0);
        expect(hit.fromCache, isTrue);
        expect(hit.rgba, orderedEquals(r.rgba));

        // A byte-backed input has no positional reader: zero calls.
        final BrowseInput memoryInput = await session.openInput(
          viewFx('png/rgba-pattern-9x7.png'),
        );
        final ImageReaderStats none = await memoryInput.readerStats();
        expect(none.calls, 0);

        await view.close();
        await input.close();
        await memoryInput.close();
      },
    );

    test('a missing file is an io error, not a worker crash', () async {
      final String missing =
          '${Directory.systemTemp.path}${Platform.pathSeparator}qwi-m7-'
          'no-such-file-${DateTime.now().microsecondsSinceEpoch}.png';
      await expectLater(
        session.openInputFile(missing),
        throwsImage(ImageFailure.notFound, 'input.open_file'),
      );
      // The session still works afterwards.
      final BrowseInput input = await session.openInputFile(
        viewFxPath('png/rgba-pattern-9x7.png'),
      );
      expect(input.info.format, 'png');
      await input.close();
    });

    test('a directory path is an io error and leaves no handle', () async {
      final Directory dir = Directory.systemTemp.createTempSync('qwi-m7-dir-');
      addTearDown(() {
        if (dir.existsSync()) dir.deleteSync(recursive: true);
      });
      // Windows rejects opening a directory at open (notFound/input.open_file);
      // on Linux fopen() succeeds on a directory and the positional read then
      // fails as an IO short read.  Both are accurate diagnoses, never a
      // worker crash and never a successful open.
      await expectLater(
        session.openInputFile(dir.path),
        throwsA(
          isA<ImageSdkException>()
              .having(
                (ImageSdkException e) => e.code,
                'code',
                anyOf(ImageFailure.notFound, ImageFailure.io),
              )
              .having(
                (ImageSdkException e) => e.detail,
                'detail',
                anyOf('input.open_file', 'source.short_read'),
              ),
        ),
      );
    });

    test(
      'closing the input releases the file handle; closing the session '
      'releases handles of inputs the caller never closed',
      () async {
        final Directory dir = Directory.systemTemp.createTempSync('qwi-m7-fh-');
        addTearDown(() {
          if (dir.existsSync()) dir.deleteSync(recursive: true);
        });
        final String a =
            '${dir.path}${Platform.pathSeparator}a-${DateTime.now().microsecondsSinceEpoch}.png';
        final String b =
            '${dir.path}${Platform.pathSeparator}b-${DateTime.now().microsecondsSinceEpoch}.png';
        File(viewFxPath('png/rgba-pattern-9x7.png')).copySync(a);
        File(viewFxPath('png/rgba-pattern-9x7.png')).copySync(b);

        final BrowseInput inputA = await session.openInputFile(a);
        final BrowseView viewA = await session.createView(inputA);
        await viewA.close();
        await inputA.close();
        // On Windows an open handle blocks deletion; a successful delete
        // proves the worker closed the file when the input was closed.
        File(a).deleteSync();
        expect(File(a).existsSync(), isFalse);

        // An input that is never closed by the caller must be released by
        // session.close().
        final BrowseInput inputB = await session.openInputFile(b);
        expect(inputB.info.format, 'png');
        await session.close();
        File(b).deleteSync();
        expect(File(b).existsSync(), isFalse);
      },
    );

    test('concurrent file opens stay ordered and all succeed', () async {
      final List<Future<BrowseInput>> pending = <Future<BrowseInput>>[
        for (int i = 0; i < 6; i++)
          session.openInputFile(
            viewFxPath(
              i.isEven ? 'png/rgba-pattern-9x7.png' : 'jpg/orient1-32x20.jpg',
            ),
          ),
      ];
      final List<BrowseInput> inputs = await Future.wait(pending);
      for (int i = 0; i < inputs.length; i++) {
        expect(inputs[i].info.format, i.isEven ? 'png' : 'jpg');
      }
      for (final BrowseInput input in inputs) {
        await input.close();
      }
    });

    test('caller isolate stays responsive while a file-backed 4K job runs',
        () async {
      final BrowseInput input = await session.openInputFile(
        viewFxPath('png/photo_3840x2160.png'),
      );
      final BrowseView view = await session.createView(input, revision: 1);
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
          : gaps.reduce((int a, int b) => a > b ? a : b);
      // ignore: avoid_print
      print(
        'M7 openInputFile responsiveness: 4K render '
        '${watch.elapsedMilliseconds}ms, ticks=$ticks, maxGap=${maxGap}ms',
      );
      expect(result.width, 512);
      expect(result.height, 512);
      expect(
        ticks,
        greaterThanOrEqualTo(5),
        reason: 'the caller event loop must keep getting timer turns',
      );
      expect(maxGap, lessThan(500));
      await view.close();
      await input.close();
    });

    test('a closed session or closed input rejects readerStats', () async {
      final BrowseInput input = await session.openInputFile(
        viewFxPath('png/rgba-pattern-9x7.png'),
      );
      await input.close();
      await expectLater(
        input.readerStats(),
        throwsImage(ImageFailure.closed, 'closed.handle'),
      );
      await session.close();
      await expectLater(
        input.readerStats(),
        throwsImage(ImageFailure.closed, 'closed.handle'),
      );
    });

    test(
      'replacing the file at the same path (new open + bumped revision) never '
      'serves the old pixels from the cache',
      () async {
        final Directory dir = Directory.systemTemp.createTempSync('qwi-m7-repl-');
        addTearDown(() {
          if (dir.existsSync()) dir.deleteSync(recursive: true);
        });
        final String path =
            '${dir.path}${Platform.pathSeparator}replaced-${DateTime.now().microsecondsSinceEpoch}.png';
        File(viewFxPath('png/rgba-pattern-9x7.png')).copySync(path);
        final QuirewiseImageRuntime sync = testRuntime();
        addTearDown(sync.close);
        final ImageInput altInput = await sync.openInput(
          viewFx('png/rgba-pattern-9x7-alt.png'),
        );
        final ImageView altView = await altInput.createView();
        final ImageViewResult expectedAlt = await altView.render(_patternReq);
        await altView.close();
        await altInput.close();

        final QuirewiseBrowseSession s = await QuirewiseBrowseSession.load(
          libraryPath: libraryPath(),
          options: const BrowseSessionOptions(
            workers: 2,
            queueDepth: 8,
            cacheBudget: 1 << 20,
          ),
        );
        addTearDown(s.close);
        final BrowseInput a = await s.openInputFile(path);
        final BrowseView va = await s.createView(a, revision: 1);
        final ImageViewResult ra = await va.render(_patternReq);
        expect(ra.fromCache, isFalse);
        expect(ra.rgba, isNot(orderedEquals(expectedAlt.rgba)));
        await va.close();
        await a.close();

        // Replace the file at the same path, reopen and bump the revision.
        File(viewFxPath('png/rgba-pattern-9x7-alt.png')).copySync(path);
        final BrowseInput b = await s.openInputFile(path);
        final BrowseView vb = await s.createView(b, revision: 2);
        final ImageViewResult rb = await vb.render(_patternReq);
        expect(rb.fromCache, isFalse);
        expect(rb.rgba, orderedEquals(expectedAlt.rgba));
        expect(rb.rgba, isNot(orderedEquals(ra.rgba)));
        await vb.close();
        await b.close();
      },
    );

    test(
      'default session (cacheBudget omitted) uses the native internal cache '
      'for a reader-backed view: second render is a zero-read hit',
      () async {
        final QuirewiseBrowseSession s = await QuirewiseBrowseSession.load(
          libraryPath: libraryPath(),
          options: const BrowseSessionOptions(workers: 2, queueDepth: 8),
        );
        addTearDown(s.close);
        final BrowseInput input = await s.openInputFile(
          viewFxPath('png/photo_3840x2160.png'),
        );
        final BrowseView view = await s.createView(input, revision: 1);
        final ImageViewResult r1 = await view.render(_bigReq);
        expect(r1.fromCache, isFalse);
        final ImageReaderStats first = await input.readerStats(reset: true);
        expect(first.bytes, greaterThan(0));
        final ImageViewResult r2 = await view.render(_bigReq);
        final ImageReaderStats second = await input.readerStats(reset: true);
        expect(r2.fromCache, isTrue);
        expect(r2.decodedBytes, 0);
        expect(r2.rgba, orderedEquals(r1.rgba));
        expect(second.calls, 0);
        expect(second.bytes, 0);
        await view.close();
        await input.close();
      },
    );

    test('explicit cacheBudget 0 keeps a reader-backed view strictly uncached',
        () async {
      final QuirewiseBrowseSession s = await QuirewiseBrowseSession.load(
        libraryPath: libraryPath(),
        options: const BrowseSessionOptions(
          workers: 2,
          queueDepth: 8,
          cacheBudget: 0,
        ),
      );
      addTearDown(s.close);
      final BrowseInput input = await s.openInputFile(
        viewFxPath('png/photo_3840x2160.png'),
      );
      final BrowseView view = await s.createView(input, revision: 1);
      final ImageViewResult r1 = await view.render(_bigReq);
      expect(r1.fromCache, isFalse);
      final ImageReaderStats first = await input.readerStats(reset: true);
      expect(first.bytes, greaterThan(0));
      final ImageViewResult r2 = await view.render(_bigReq);
      final ImageReaderStats second = await input.readerStats(reset: true);
      expect(r2.fromCache, isFalse);
      expect(r2.cacheBytes, 0);
      expect(r2.rgba, orderedEquals(r1.rgba));
      expect(r1.rgba.length, 512 * 512 * 4);
      // A streaming (native-region / scan) path may report decodedBytes 0
      // because no full-frame raster is decoded; re-reading the source (calls
      // and bytes > 0) and zero cache retention prove there was no hit.
      expect(second.calls, greaterThan(0));
      expect(second.bytes, greaterThan(0));
      expect((await s.cacheStats()).entries, 0);
      final ImageMemoryUsage usage = await s.memoryUsage();
      expect(usage.cacheLive, 0);
      await view.close();
      await input.close();
    });
  });
}
