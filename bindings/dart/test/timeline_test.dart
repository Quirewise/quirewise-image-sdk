// M6-4 real-library tests: animation timeline / host-driven playback facts,
// frozen position expectations for APNG (incl. separate cover), GIF and WebP,
// seek index and frame start mapping, static/TIFF timeline.not_animated,
// out-of-range mapping (timeline.time vs frame.index), timeline lifetime and
// rendering timeline frames through the existing view.
import 'dart:io';
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';
import 'package:test/test.dart';

import 'support.dart';

Uint8List fx(String relative) =>
    File('test/fixtures/view/$relative').readAsBytesSync();

Matcher throwsImage(ImageFailure code, String detail) => throwsA(
  isA<ImageSdkException>()
      .having((ImageSdkException e) => e.code, 'code', code)
      .having((ImageSdkException e) => e.detail, 'detail', detail),
);

void expectPosition(
  ImageTimelinePosition p,
  int frame,
  int iteration,
  int localMs,
  int frameLocalMs,
) {
  expect(p.frameIndex, frame, reason: 'animation frame');
  expect(p.iteration, iteration, reason: 'iteration');
  expect(p.localMs, localMs, reason: 'localMs is iteration-local');
  expect(p.frameLocalMs, frameLocalMs, reason: 'frameLocalMs is frame-local');
  expect(
    p.frameLocalMs,
    p.localMs - p.frameStartMs,
    reason: 'frameLocalMs == localMs - frameStartMs',
  );
}

void main() {
  group('M6-4 animation timeline', () {
    late QuirewiseImageRuntime runtime;
    setUp(() => runtime = testRuntime());
    tearDown(() => runtime.close());

    Future<ImageInput> open(String path) async => runtime.openInput(fx(path));

    test(
      'APNG anim-blend-dispose: facts, per-frame delays and frozen positions (750 ms, loops 3)',
      () async {
        final input = await open('apng/anim-blend-dispose-8x6.png');
        final timeline = await input.timeline();
        final info = await timeline.info();
        expect(info.frameCount, 5);
        expect(info.hasLoop, isTrue);
        expect(info.loops, 3);
        expect(info.totalDurationMs, 750);
        expect(info.isInfinite, isFalse);
        expect(info.iterationCount, 3);

        final frames = await timeline.frames();
        expect(frames.map((f) => f.delayMs).toList(), <int>[
          100,
          200,
          300,
          100,
          50,
        ]);
        expect(frames.map((f) => f.frameIndex).toList(), <int>[0, 1, 2, 3, 4]);
        expect(frames.map((f) => f.viewFrameIndex).toList(), <int>[
          0,
          1,
          2,
          3,
          4,
        ]);
        expect(frames.map((f) => f.startMs).toList(), <int>[
          0,
          100,
          300,
          600,
          700,
        ]);

        expectPosition(await timeline.positionAt(0), 0, 0, 0, 0);
        expectPosition(await timeline.positionAt(99), 0, 0, 99, 99);
        expectPosition(await timeline.positionAt(100), 1, 0, 100, 0);
        expectPosition(await timeline.positionAt(300), 2, 0, 300, 0);
        expectPosition(await timeline.positionAt(750), 0, 1, 0, 0);
        expectPosition(await timeline.positionAt(1500), 0, 2, 0, 0);
        expectPosition(await timeline.positionAt(2249), 4, 2, 749, 49);

        final last = await timeline.positionAt(2249);
        expect(last.frameDelayMs, 50);
        expect(last.frameStartMs, 700);
        expect(last.iterationStartMs, 1500);
        final boundary = await timeline.positionAt(300);
        expect(boundary.frameDelayMs, 300);
        expect(boundary.frameStartMs, 300);
        expect(boundary.iterationStartMs, 0);

        await expectLater(
          timeline.positionAt(2250),
          throwsImage(ImageFailure.outOfRange, 'timeline.time'),
        );
        await expectLater(
          timeline.positionAt(-1),
          throwsImage(ImageFailure.outOfRange, 'timeline.time'),
        );
        await timeline.close();
        await expectLater(
          timeline.info(),
          throwsImage(ImageFailure.closed, 'closed.handle'),
        );
        await input.close();
      },
    );

    test(
      'cover APNG: timeline excludes the cover; view frame index is animation index + 1',
      () async {
        final input = await open('apng/cover-plus-anim-8x6.png');
        final source = await input.info();
        expect(source.hasCover, isTrue);
        expect(source.animationFrameCount, 2);
        final coverInfo = await input.frameInfo(0);
        expect(coverInfo.kind, ImageFrameKind.cover);

        final timeline = await input.timeline();
        final info = await timeline.info();
        expect(info.frameCount, 2);
        expect(info.hasLoop, isTrue);
        expect(info.loops, 1);
        expect(info.totalDurationMs, 500);
        final frames = await timeline.frames();
        expect(frames.map((f) => f.frameIndex).toList(), <int>[0, 1]);
        expect(frames.map((f) => f.viewFrameIndex).toList(), <int>[1, 2]);
        expect(frames.map((f) => f.delayMs).toList(), <int>[200, 300]);
        expect(frames.map((f) => f.startMs).toList(), <int>[0, 200]);

        expectPosition(await timeline.positionAt(0), 0, 0, 0, 0);
        expectPosition(await timeline.positionAt(199), 0, 0, 199, 199);
        expectPosition(await timeline.positionAt(200), 1, 0, 200, 0);
        expectPosition(await timeline.positionAt(499), 1, 0, 499, 299);
        await expectLater(
          timeline.positionAt(500),
          throwsImage(ImageFailure.outOfRange, 'timeline.time'),
        );

        // Rendering a timeline animation frame through the normal view uses
        // viewFrameIndex (here 1 and 2), never the animation index directly.
        final view = await input.createView();
        final ImageViewResult a0 = await view.render(
          ImageViewRequest(
            viewportWidth: 8,
            viewportHeight: 6,
            frame: frames[0].viewFrameIndex,
          ),
        );
        final ImageViewResult a1 = await view.render(
          ImageViewRequest(
            viewportWidth: 8,
            viewportHeight: 6,
            frame: frames[1].viewFrameIndex,
          ),
        );
        final ImageViewResult cover = await view.render(
          const ImageViewRequest(viewportWidth: 8, viewportHeight: 6, frame: 0),
        );
        expect(a0.width, 8);
        expect(a0.height, 6);
        expect(a1.width, 8);
        expect(a1.height, 6);
        expect(
          a0.rgba,
          isNot(orderedEquals(cover.rgba)),
          reason: 'animation frame 0 must not be the cover',
        );
        // The view frame indexes that the timeline reports are the same bytes as
        // the normal view/thumbnail path at those indexes.
        final ImageThumbnail thumb0 = await input.thumbnail(
          boxWidth: 8,
          boxHeight: 6,
          frame: frames[0].viewFrameIndex,
        );
        expect(a0.rgba, orderedEquals(thumb0.rgba));
        expect(a1.rgba, isNot(orderedEquals(a0.rgba)));
        await view.close();
        await timeline.close();
        await input.close();
      },
    );

    test(
      'GIF dispose2: total 580 ms, loops 3 — boundary crossing and final out-of-range',
      () async {
        final input = await open('gif/anim-12x8-dispose2.gif');
        final timeline = await input.timeline();
        final info = await timeline.info();
        expect(info.frameCount, 4);
        expect(info.hasLoop, isTrue);
        expect(info.loops, 3);
        expect(info.totalDurationMs, 580);
        expect((await timeline.frames()).map((f) => f.delayMs).toList(), <int>[
          80,
          160,
          240,
          100,
        ]);
        expect((await timeline.frames()).map((f) => f.startMs).toList(), <int>[
          0,
          80,
          240,
          480,
        ]);

        expectPosition(await timeline.positionAt(579), 3, 0, 579, 99);
        final ImageTimelinePosition p579 = await timeline.positionAt(579);
        expect(p579.frameDelayMs, 100);
        expect(p579.frameStartMs, 480);
        expect(p579.iterationStartMs, 0);
        expectPosition(await timeline.positionAt(580), 0, 1, 0, 0);
        final ImageTimelinePosition p580 = await timeline.positionAt(580);
        expect(p580.frameDelayMs, 80);
        expect(p580.frameStartMs, 0);
        expect(p580.iterationStartMs, 580);
        expectPosition(await timeline.positionAt(0), 0, 0, 0, 0);
        expectPosition(await timeline.positionAt(80), 1, 0, 80, 0);
        expectPosition(await timeline.positionAt(240), 2, 0, 240, 0);
        expectPosition(await timeline.positionAt(480), 3, 0, 480, 0);
        await expectLater(
          timeline.positionAt(1740),
          throwsImage(ImageFailure.outOfRange, 'timeline.time'),
        );
        await timeline.close();
        await input.close();
      },
    );

    test(
      'GIF optimized delays 60/120/180/90: infinite timeline wraps at 10000 → (1, 22, 40)',
      () async {
        final input = await open('gif/anim-12x8-optimized.gif');
        final timeline = await input.timeline();
        final info = await timeline.info();
        expect(info.frameCount, 4);
        expect(info.hasLoop, isTrue);
        expect(info.loops, 0);
        expect(info.isInfinite, isTrue);
        expect(info.iterationCount, isNull);
        expect(info.totalDurationMs, 450);
        expect((await timeline.frames()).map((f) => f.delayMs).toList(), <int>[
          60,
          120,
          180,
          90,
        ]);

        expectPosition(await timeline.positionAt(10000), 1, 22, 100, 40);
        expectPosition(await timeline.positionAt(450), 0, 1, 0, 0);
        expectPosition(
          await timeline.positionAt(999999999),
          1,
          2222222,
          99,
          39,
        );
        // Infinite: any uint64-representable host time maps; never timeline.time.
        final far = await timeline.positionAt(0x7fffffffffffffff);
        expect(far.frameIndex, inInclusiveRange(0, 3));
        await timeline.close();
        await input.close();
      },
    );

    test(
      'WebP lossless animation: total 700 ms, loops 2 — 700 restarts, 1400 out of range',
      () async {
        final input = await open('webp/anim-12x8-lossless.webp');
        final timeline = await input.timeline();
        final info = await timeline.info();
        expect(info.frameCount, 4);
        expect(info.hasLoop, isTrue);
        expect(info.loops, 2);
        expect(info.totalDurationMs, 700);
        expect((await timeline.frames()).map((f) => f.delayMs).toList(), <int>[
          70,
          140,
          210,
          280,
        ]);
        expect((await timeline.frames()).map((f) => f.startMs).toList(), <int>[
          0,
          70,
          210,
          420,
        ]);
        expectPosition(await timeline.positionAt(0), 0, 0, 0, 0);
        expectPosition(await timeline.positionAt(699), 3, 0, 699, 279);
        expectPosition(await timeline.positionAt(700), 0, 1, 0, 0);
        expectPosition(await timeline.positionAt(1399), 3, 1, 699, 279);
        await expectLater(
          timeline.positionAt(1400),
          throwsImage(ImageFailure.outOfRange, 'timeline.time'),
        );
        await timeline.close();
        await input.close();
      },
    );

    test(
      'static PNG, JPEG and multi-page TIFF reject timeline.not_animated; source stays usable',
      () async {
        for (final String path in <String>[
          'png/rgba-pattern-9x7.png',
          'jpg/orient1-32x20.jpg',
          'tiff/pages-3.tif',
        ]) {
          final input = await open(path);
          await expectLater(
            input.timeline(),
            throwsImage(ImageFailure.unsupported, 'timeline.not_animated'),
          );
          // The failed creation leaves the source usable.
          final facts = await input.info();
          expect(facts.frameCount, greaterThanOrEqualTo(1));
          await input.close();
        }
      },
    );

    test(
      'seekIndex and frame-index mapping: start of iteration 0; OOB is frame.index (time is distinct)',
      () async {
        final input = await open('apng/anim-blend-dispose-8x6.png');
        final timeline = await input.timeline();
        final ImageTimelinePosition p2 = await timeline.seekIndex(2);
        expectPosition(p2, 2, 0, 300, 0);
        expect(p2.frameDelayMs, 300);
        expect(p2.frameStartMs, 300);
        expect(p2.iterationStartMs, 0);
        final ImageTimelinePosition p4 = await timeline.seekIndex(4);
        expectPosition(p4, 4, 0, 700, 0);
        expect(p4.frameStartMs, 700);
        expect(p4.frameDelayMs, 50);
        final ImageTimelinePosition p0 = await timeline.seekIndex(0);
        expectPosition(p0, 0, 0, 0, 0);
        expect(p0.frameStartMs, 0);

        await expectLater(
          timeline.seekIndex(5),
          throwsImage(ImageFailure.outOfRange, 'frame.index'),
        );
        await expectLater(
          timeline.seekIndex(-1),
          throwsImage(ImageFailure.outOfRange, 'frame.index'),
        );
        await expectLater(
          timeline.frame(5),
          throwsImage(ImageFailure.outOfRange, 'frame.index'),
        );
        await expectLater(
          timeline.frame(-1),
          throwsImage(ImageFailure.outOfRange, 'frame.index'),
        );
        // Time out-of-range has a distinct detail from index out-of-range.
        await expectLater(
          timeline.positionAt(2250),
          throwsImage(ImageFailure.outOfRange, 'timeline.time'),
        );
        final ImageTimelineFrame f2 = await timeline.frame(2);
        expect(f2.frameIndex, 2);
        expect(f2.delayMs, 300);
        expect(f2.startMs, 300);
        await timeline.close();
        await input.close();
      },
    );

    test(
      'deterministic host-driven playback: stepping across frame and loop boundaries',
      () async {
        final input = await open('apng/anim-blend-dispose-8x6.png');
        final timeline = await input.timeline();
        final playback = ImagePlayback(timeline);
        expect(playback.elapsedMs, 0);
        var p = await playback.position();
        expectPosition(p, 0, 0, 0, 0);

        final List<(int, int, int, int)> steps = <(int, int, int, int)>[
          (99, 0, 0, 99),
          (1, 1, 0, 0),
          (199, 1, 0, 199),
          (1, 2, 0, 0),
          (299, 2, 0, 299),
          (1, 3, 0, 0),
          (100, 4, 0, 0),
          (49, 4, 0, 49),
          (1, 0, 1, 0),
          (750, 0, 2, 0),
          (749, 4, 2, 49),
        ];
        for (final (int delta, int frame, int iteration, int local) in steps) {
          p = await playback.advance(delta);
          expectPosition(p, frame, iteration, playback.elapsedMs % 750, local);
        }
        expect(playback.elapsedMs, 2249);
        await expectLater(
          playback.advance(1),
          throwsImage(ImageFailure.outOfRange, 'timeline.time'),
        );
        expect(playback.elapsedMs, 2250);
        playback.reset();
        expect(playback.elapsedMs, 0);
        expectPosition(await playback.position(), 0, 0, 0, 0);
        await timeline.close();
        await input.close();
      },
    );

    test(
      'lifetime: timeline survives input close; shutdown keeps queries, refuses create; close is idempotent',
      () async {
        final input = await open('gif/anim-12x8-dispose2.gif');
        final timeline = await input.timeline();
        await input.close();
        final info = await timeline.info();
        expect(info.frameCount, 4);
        expectPosition(await timeline.positionAt(580), 0, 1, 0, 0);

        // A timeline keeps working after the runtime's shutdown: the queries
        // are not new work.  Creating a new timeline is refused.
        final input2 = await runtime.openInput(
          fx('apng/anim-blend-dispose-8x6.png'),
        );
        final timeline2 = await input2.timeline();
        expect(runtime.shutdown(timeoutMs: 5000), isTrue);
        expect((await timeline.info()).totalDurationMs, 580);
        expect((await timeline2.frame(2)).delayMs, 300);
        expectPosition(await timeline2.seekIndex(1), 1, 0, 100, 0);
        await expectLater(
          input2.timeline(),
          throwsImage(ImageFailure.closed, 'context.closed'),
        );
        // The original input was closed above, so its Dart handle is the closer.
        await expectLater(
          input.timeline(),
          throwsImage(ImageFailure.closed, 'closed.handle'),
        );
        await timeline.close();
        await timeline.close();
        await expectLater(
          timeline.info(),
          throwsImage(ImageFailure.closed, 'closed.handle'),
        );
        await timeline2.close();
        await input2.close();
        expect(timeline.isClosed, isTrue);
      },
    );
  });

  test('timeline capability id is appended to the capability list', () async {
    final runtime = testRuntime();
    try {
      expect(runtime.capabilities, contains('timeline'));
      expect(runtime.capabilities.length, expectedCapabilities.length);
    } finally {
      await runtime.close();
    }
  });
}
