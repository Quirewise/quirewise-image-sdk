// M6-2 real-library tests: QwiView creation, estimate, render, tiling,
// orientation, rational scale, signed Q32.32 origin, frame/page selection,
// stable range errors, generation and the context budget.
//
// Every test runs against the real shared native library named by QWI_LIBRARY
// (see support.dart).  Expected view pixels are computed here from the frozen
// geometry formula (docs/DART_INTEGRATION.md) applied to the display pixels
// that the M6-1 thumbnail path returns (full-size, un-resampled); the lead's
// independent oracle compares the separate view dump against its own refs.
import 'dart:io';
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';
import 'package:quirewise_image/src/constants.dart';
import 'package:test/test.dart';

import 'support.dart';

Uint8List viewFixture(String relative) =>
    File('test/fixtures/view/$relative').readAsBytesSync();

Matcher throwsImage(ImageFailure code, String detail) => throwsA(
  isA<ImageSdkException>()
      .having((ImageSdkException e) => e.code, 'code', code)
      .having((ImageSdkException e) => e.detail, 'detail', detail),
);

int scaledDim(int d, int num, int den) =>
    math.max(1, (d * num + (den ~/ 2)) ~/ den);

int maxAbsDiff(Uint8List a, Uint8List b) {
  var m = 0;
  for (var i = 0; i < a.length; i++) {
    final int d = (a[i] - b[i]).abs();
    if (d > m) m = d;
  }
  return m;
}

  /// The M7 frozen zoom sampling applied to display RGBA8 pixels:
  /// dst dims sw=round(dw*num/den), sh=round(dh*num/den); source index
  /// min(dw-1, floor((2*sx+1)*dw/(2*sw))) (equivalently with sh for y).
  /// This is the canonical rounded-dst mapping that u6 uses for both the
  /// streaming path and the full-frame fallback (D v2 fit references use the
  /// same integer rule).  [originXPx] is floor(origin_q32 / 2^32).
({int width, int height, Uint8List rgba}) expectedView(
  Uint8List display,
  int dw,
  int dh, {
  required int num,
  required int den,
  required int originXPx,
  required int originYPx,
  required int viewportWidth,
  required int viewportHeight,
  int tileX = 0,
  int tileY = 0,
  int tileWidth = 0,
  int tileHeight = 0,
}) {
  final bool whole =
      tileX == 0 && tileY == 0 && tileWidth == 0 && tileHeight == 0;
  final int tw = whole ? viewportWidth : tileWidth;
  final int th = whole ? viewportHeight : tileHeight;
  final int sw = scaledDim(dw, num, den);
  final int sh = scaledDim(dh, num, den);
  final Uint8List out = Uint8List(tw * th * 4);
  for (int oy = 0; oy < th; oy++) {
    final int sy = originYPx + tileY + oy;
    if (sy < 0 || sy >= sh) continue; // transparent black
    final int dy = math.min(dh - 1, ((2 * sy + 1) * dh) ~/ (2 * sh));
    for (int ox = 0; ox < tw; ox++) {
      final int sx = originXPx + tileX + ox;
      if (sx < 0 || sx >= sw) continue;
      final int dx = math.min(dw - 1, ((2 * sx + 1) * dw) ~/ (2 * sw));
      final int d = (oy * tw + ox) * 4;
      out.setRange(d, d + 4, display, (dy * dw + dx) * 4);
    }
  }
  return (width: tw, height: th, rgba: out);
}

/// Applies an EXIF orientation 1..8 to a stored w x h raster, producing the
/// display raster (EXPECTED_DISPLAY semantics; orientations 5..8 transpose).
({int width, int height, Uint8List rgba}) orientDisplay(
  Uint8List stored,
  int w,
  int h,
  int orientation,
) {
  final bool swap = orientation >= 5;
  final int dw = swap ? h : w;
  final int dh = swap ? w : h;
  final Uint8List out = Uint8List(dw * dh * 4);
  for (int y = 0; y < dh; y++) {
    for (int x = 0; x < dw; x++) {
      final (int sx, int sy) = switch (orientation) {
        1 => (x, y),
        2 => (w - 1 - x, y),
        3 => (w - 1 - x, h - 1 - y),
        4 => (x, h - 1 - y),
        5 => (y, x),
        6 => (y, h - 1 - x),
        7 => (w - 1 - y, h - 1 - x),
        8 => (w - 1 - y, x),
        _ => throw ArgumentError.value(orientation, 'orientation'),
      };
      out.setRange(
        (y * dw + x) * 4,
        (y * dw + x) * 4 + 4,
        stored,
        (sy * w + sx) * 4,
      );
    }
  }
  return (width: dw, height: dh, rgba: out);
}

void main() {
  group('M6 view identity, estimate and tiling', () {
    late QuirewiseImageRuntime runtime;
    setUp(() => runtime = testRuntime());
    tearDown(() => runtime.close());

    test('estimate equals render: geometry, flags and byte counters', () async {
      final ImageInput input = await runtime.openInput(
        viewFixture('png/rgba-pattern-9x7.png'),
      );
      final ImageView view = await input.createView();
      const ImageViewRequest request = ImageViewRequest(
        viewportWidth: 9,
        viewportHeight: 7,
      );

      final ImageViewCost cost = await view.estimate(request);
      expect(cost.frame, 0);
      expect(cost.flags, qwiViewFlagPostCrop);
      expect(cost.postCrop, isTrue);
      expect(cost.nativeRegion, isFalse);
      expect(cost.fromCache, isFalse);
      expect(cost.orientationApplied, isFalse);
      expect(cost.scaled, isFalse);
      expect(cost.decodedWidth, 9);
      expect(cost.decodedHeight, 7);
      expect(cost.displayWidth, 9);
      expect(cost.displayHeight, 7);
      expect(cost.scaledWidth, 9);
      expect(cost.scaledHeight, 7);
      expect(cost.outputWidth, 9);
      expect(cost.outputHeight, 7);
      expect(cost.decodedBytes, 9 * 7 * 4);
      expect(cost.workingBytes, 9 * 7 * 4);
      expect(cost.outputBytes, 9 * 7 * 4);
      expect(cost.cacheBytes, 0);

      final ImageViewResult result = await view.render(request);
      expect(result.width, cost.outputWidth);
      expect(result.height, cost.outputHeight);
      expect(result.frame, 0);
      expect(result.flags, cost.flags);
      expect(result.generation, 1);
      expect(result.decodedBytes, cost.decodedBytes);
      expect(result.workingBytes, cost.workingBytes);
      expect(result.outputBytes, cost.outputBytes);
      expect(result.cacheBytes, cost.cacheBytes);
      expect(result.rgba.length, 9 * 7 * 4);

      final ImageThumbnail thumbnail = await input.thumbnail(
        boxWidth: 256,
        boxHeight: 256,
        frame: 0,
      );
      expect(thumbnail.raster.width, 9);
      expect(thumbnail.raster.height, 7);
      expect(result.rgba, orderedEquals(thumbnail.rgba));

      await view.close();
      await input.close();
    });

    test(
      'a whole viewport render equals the union of split tiles byte-for-byte',
      () async {
        final ImageInput input = await runtime.openInput(
          viewFixture('png/rgba-large-257x193.png'),
        );
        final ImageView view = await input.createView();
        final ImageThumbnail display = await input.thumbnail(
          boxWidth: 257,
          boxHeight: 193,
          frame: 0,
        );
        expect(display.width, 257);
        expect(display.height, 193);

        const int vw = 37;
        const int vh = 29;
        const int num = 3;
        const int den = 2;
        const int ox = -3;
        const int oy = -2;
        final ImageViewRequest whole = ImageViewRequest(
          viewportWidth: vw,
          viewportHeight: vh,
          scaleNumerator: num,
          scaleDenominator: den,
          originXQ32: q32FromPixels(ox),
          originYQ32: q32FromPixels(oy),
        );
        expect(whole.isWholeViewport, isTrue);
        final ImageViewResult all = await view.render(whole);
        expect(all.width, vw);
        expect(all.height, vh);
        expect(all.flags, qwiViewFlagPostCrop | qwiViewFlagScaled);
        expect(all.generation, 1);

        final expected = expectedView(
          display.rgba,
          display.width,
          display.height,
          num: num,
          den: den,
          originXPx: ox,
          originYPx: oy,
          viewportWidth: vw,
          viewportHeight: vh,
        );
        expect(all.rgba, orderedEquals(expected.rgba));

        // A 3x2 grid whose rectangles cover the whole 37x29 viewport.
        const List<(int, int, int, int)> tiles = <(int, int, int, int)>[
          (0, 0, 12, 14),
          (12, 0, 13, 14),
          (25, 0, 12, 14),
          (0, 14, 12, 15),
          (12, 14, 13, 15),
          (25, 14, 12, 15),
        ];
        int generation = all.generation;
        for (final (int tx, int ty, int tw, int th) in tiles) {
          final ImageViewResult tile = await view.render(
            ImageViewRequest(
              viewportWidth: vw,
              viewportHeight: vh,
              tileX: tx,
              tileY: ty,
              tileWidth: tw,
              tileHeight: th,
              scaleNumerator: num,
              scaleDenominator: den,
              originXQ32: q32FromPixels(ox),
              originYQ32: q32FromPixels(oy),
            ),
          );
          generation++;
          expect(tile.generation, generation);
          expect(tile.width, tw);
          expect(tile.height, th);
          expect(tile.flags, all.flags);
          final Uint8List crop = Uint8List(tw * th * 4);
          for (int y = 0; y < th; y++) {
            final int src = ((ty + y) * vw + tx) * 4;
            crop.setRange(y * tw * 4, (y + 1) * tw * 4, all.rgba, src);
          }
          expect(
            tile.rgba,
            orderedEquals(crop),
            reason: 'tile $tx,$ty ${tw}x$th',
          );
        }

        // The explicit whole rectangle is the same as the all-zero (whole) tile.
        final ImageViewResult explicit = await view.render(
          ImageViewRequest(
            viewportWidth: vw,
            viewportHeight: vh,
            tileWidth: vw,
            tileHeight: vh,
            scaleNumerator: num,
            scaleDenominator: den,
            originXQ32: q32FromPixels(ox),
            originYQ32: q32FromPixels(oy),
          ),
        );
        expect(explicit.rgba, orderedEquals(all.rgba));
        expect(explicit.width, vw);
        expect(explicit.height, vh);

        await view.close();
        await input.close();
      },
    );

    test(
      'rational scales 2/1, 3/2 and 2/3 follow the frozen nearest mapping',
      () async {
        final ImageInput input = await runtime.openInput(
          viewFixture('png/rgba-pattern-9x7.png'),
        );
        final ImageView view = await input.createView();
        final ImageThumbnail display = await input.thumbnail(
          boxWidth: 9,
          boxHeight: 7,
          frame: 0,
        );

        for (final (int num, int den) in <(int, int)>[
          (1, 1),
          (2, 1),
          (3, 2),
          (2, 3),
        ]) {
          const int vw = 24;
          const int vh = 18;
          const int ox = -3;
          const int oy = -2;
          final ImageViewResult result = await view.render(
            ImageViewRequest(
              viewportWidth: vw,
              viewportHeight: vh,
              scaleNumerator: num,
              scaleDenominator: den,
              originXQ32: q32FromPixels(ox),
              originYQ32: q32FromPixels(oy),
            ),
          );
          final int sw = scaledDim(9, num, den);
          final int sh = scaledDim(7, num, den);
          final expected = expectedView(
            display.rgba,
            9,
            7,
            num: num,
            den: den,
            originXPx: ox,
            originYPx: oy,
            viewportWidth: vw,
            viewportHeight: vh,
          );
          expect(
            result.rgba,
            orderedEquals(expected.rgba),
            reason: 'scale $num/$den',
          );
          expect(result.width, vw);
          expect(result.height, vh);
          expect(
            result.scaled,
            sw != 9 || sh != 7,
            reason: 'scale $num/$den scaled flag',
          );
          expect(result.flags & qwiViewFlagPostCrop, isNonZero);

          final ImageViewCost cost = await view.estimate(
            ImageViewRequest(
              viewportWidth: vw,
              viewportHeight: vh,
              scaleNumerator: num,
              scaleDenominator: den,
              originXQ32: q32FromPixels(ox),
              originYQ32: q32FromPixels(oy),
            ),
          );
          expect(cost.scaledWidth, sw, reason: 'scale $num/$den sw');
          expect(cost.scaledHeight, sh, reason: 'scale $num/$den sh');
          expect(cost.decodedWidth, 9);
          expect(cost.decodedHeight, 7);
          expect(cost.displayWidth, 9);
          expect(cost.displayHeight, 7);
          expect(cost.outputWidth, vw);
          expect(cost.outputHeight, vh);
          expect(cost.decodedBytes, result.decodedBytes);
          expect(cost.workingBytes, result.workingBytes);
          expect(cost.outputBytes, result.outputBytes);
        }
        await view.close();
        await input.close();
      },
    );

    test(
      'negative and fractional origins floor to pixels; outside is transparent black',
      () async {
        final ImageInput input = await runtime.openInput(
          viewFixture('png/rgba-pattern-9x7.png'),
        );
        final ImageView view = await input.createView();
        final ImageThumbnail display = await input.thumbnail(
          boxWidth: 9,
          boxHeight: 7,
          frame: 0,
        );

        // Integers and fractional Q32.32 values: the fraction is floored, never
        // interpolated.  (0.5 -> floor 0, -0.5 -> floor -1, -3.25 -> floor -4.)
        final List<int> origins = <int>[
          0,
          -3,
          q32FromPixels(-3.25),
          q32FromPixels(-0.5),
          q32FromPixels(0.75),
          q32FromPixels(3.5),
          q32FromPixels(-7.999),
        ];
        for (final int q in origins) {
          final int px = q >> 32; // arithmetic shift == floor(q / 2^32)
          const int vw = 16;
          const int vh = 12;
          final ImageViewResult result = await view.render(
            ImageViewRequest(
              viewportWidth: vw,
              viewportHeight: vh,
              originXQ32: q,
              originYQ32: q,
            ),
          );
          final expected = expectedView(
            display.rgba,
            9,
            7,
            num: 1,
            den: 1,
            originXPx: px,
            originYPx: px,
            viewportWidth: vw,
            viewportHeight: vh,
          );
          expect(
            result.rgba,
            orderedEquals(expected.rgba),
            reason: 'origin q32=$q (px $px)',
          );
        }

        // A whole-viewport view fully outside the image is all transparent black.
        final ImageViewResult outside = await view.render(
          ImageViewRequest(
            viewportWidth: 8,
            viewportHeight: 6,
            originXQ32: q32FromPixels(100),
            originYQ32: q32FromPixels(100),
          ),
        );
        expect(outside.rgba.every((int b) => b == 0), isTrue);
        expect(outside.outputBytes, 8 * 6 * 4);

        // With origin 0 a viewport larger than the image has transparent margins
        // on the right/bottom while the image pixels stay exact.
        final ImageViewResult margins = await view.render(
          const ImageViewRequest(viewportWidth: 12, viewportHeight: 10),
        );
        final expectedMargins = expectedView(
          display.rgba,
          9,
          7,
          num: 1,
          den: 1,
          originXPx: 0,
          originYPx: 0,
          viewportWidth: 12,
          viewportHeight: 10,
        );
        expect(margins.rgba, orderedEquals(expectedMargins.rgba));
        expect(margins.rgba[0] | margins.rgba[1] | margins.rgba[2], isNot(0));
        // (11, 0) is outside the 9-pixel-wide image.
        expect(
          margins.rgba
              .sublist((0 * 12 + 9) * 4, (0 * 12 + 12) * 4)
              .every((int b) => b == 0),
          isTrue,
        );
        // (0, 9) is below the 7-pixel-high image.
        expect(
          margins.rgba
              .sublist((9 * 12) * 4, (10 * 12) * 4)
              .every((int b) => b == 0),
          isTrue,
        );

        await view.close();
        await input.close();
      },
    );
  });

  group('M6 view orientation and frame/page selection', () {
    late QuirewiseImageRuntime runtime;
    setUp(() => runtime = testRuntime());
    tearDown(() => runtime.close());

    test(
      'all 8 EXIF orientations: apply equals the transposed stored pixels; stored never applies',
      () async {
        for (int orientation = 1; orientation <= 8; orientation++) {
          final ImageInput input = await runtime.openInput(
            viewFixture('jpg/orient$orientation-32x20.jpg'),
          );
          final ImageSourceInfo info = await input.info();
          expect(
            info.orientation,
            orientation,
            reason: 'orient$orientation tag',
          );
          expect(info.storedWidth, 32);
          expect(info.storedHeight, 20);
          final bool swap = orientation >= 5;
          expect(
            info.displayWidth,
            swap ? 20 : 32,
            reason: 'orient$orientation display w',
          );
          expect(
            info.displayHeight,
            swap ? 32 : 20,
            reason: 'orient$orientation display h',
          );

          final ImageView applied = await input.createView(
            orientation: ImageOrientationPolicy.apply,
          );
          final ImageView stored = await input.createView(
            orientation: ImageOrientationPolicy.stored,
          );

          final ImageViewResult raw = await stored.render(
            const ImageViewRequest(viewportWidth: 32, viewportHeight: 20),
          );
          expect(raw.width, 32);
          expect(raw.height, 20);
          expect(
            raw.orientationApplied,
            isFalse,
            reason: 'orient$orientation stored',
          );
          expect(raw.flags & qwiViewFlagOrientationApplied, 0);
          expect(raw.flags & qwiViewFlagPostCrop, isNonZero);
          expect(raw.flags & qwiViewFlagNativeRegion, 0);
          expect(raw.flags & qwiViewFlagFromCache, 0);

          final ImageViewResult shown = await applied.render(
            ImageViewRequest(
              viewportWidth: info.displayWidth,
              viewportHeight: info.displayHeight,
            ),
          );
          expect(
            shown.width,
            info.displayWidth,
            reason: 'orient$orientation apply w',
          );
          expect(
            shown.height,
            info.displayHeight,
            reason: 'orient$orientation apply h',
          );
          expect(
            shown.orientationApplied,
            orientation != 1,
            reason: 'orient$orientation orientationApplied',
          );
          expect(
            shown.flags & qwiViewFlagOrientationApplied,
            orientation != 1 ? qwiViewFlagOrientationApplied : 0,
          );

          final expectedDisplay = orientDisplay(raw.rgba, 32, 20, orientation);
          expect(shown.width, expectedDisplay.width);
          expect(shown.height, expectedDisplay.height);
          // Both rasters come from the same lost-JPEG decode: the orientation
          // mapping itself must match exactly (JPEG vs the independent display
          // references is checked, with tolerance 4, by the view dump oracle).
          expect(
            maxAbsDiff(shown.rgba, expectedDisplay.rgba),
            lessThanOrEqualTo(4),
            reason: 'orient$orientation apply vs transform(stored)',
          );

          final ImageViewCost cost = await applied.estimate(
            ImageViewRequest(
              viewportWidth: info.displayWidth,
              viewportHeight: info.displayHeight,
            ),
          );
          expect(cost.orientationApplied, orientation != 1);
          expect(cost.displayWidth, info.displayWidth);
          expect(cost.displayHeight, info.displayHeight);
          expect(cost.decodedWidth, 32);
          expect(cost.decodedHeight, 20);

          await applied.close();
          await stored.close();
          await input.close();
        }
      },
    );

    test(
      'APNG without cover uses animation frames 0..4 and frame 4 is addressable',
      () async {
        final ImageInput input = await runtime.openInput(
          viewFixture('apng/anim-blend-dispose-8x6.png'),
        );
        final ImageSourceInfo info = await input.info();
        expect(info.hasCover, isFalse);
        expect(info.frameCount, 5);
        expect(info.animationFrameCount, 5);
        final ImageView view = await input.createView();
        for (int frame = 0; frame < 5; frame++) {
          final ImageThumbnail thumbnail = await input.thumbnail(
            boxWidth: 8,
            boxHeight: 6,
            frame: frame,
          );
          final ImageViewResult result = await view.render(
            ImageViewRequest(viewportWidth: 8, viewportHeight: 6, frame: frame),
          );
          expect(result.frame, frame);
          expect(result.width, 8);
          expect(result.height, 6);
          expect(
            result.rgba,
            orderedEquals(thumbnail.rgba),
            reason: 'APNG frame $frame',
          );
        }
        await expectLater(
          view.render(
            const ImageViewRequest(
              viewportWidth: 8,
              viewportHeight: 6,
              frame: 5,
            ),
          ),
          throwsImage(ImageFailure.outOfRange, 'frame.index'),
        );
        await view.close();
        await input.close();
      },
    );

    test(
      'cover APNG: index 0 is the cover and animation frames follow at 1, 2',
      () async {
        final ImageInput input = await runtime.openInput(
          viewFixture('apng/cover-plus-anim-8x6.png'),
        );
        final ImageSourceInfo info = await input.info();
        expect(info.hasCover, isTrue);
        expect(info.frameCount, 3);
        expect(info.animationFrameCount, 2);
        expect((await input.frameInfo(0)).kind, ImageFrameKind.cover);
        expect((await input.frameInfo(1)).kind, ImageFrameKind.animation);
        expect((await input.frameInfo(2)).kind, ImageFrameKind.animation);
        final ImageView view = await input.createView();
        for (int frame = 0; frame < 3; frame++) {
          final ImageThumbnail thumbnail = await input.thumbnail(
            boxWidth: 8,
            boxHeight: 6,
            frame: frame,
          );
          final ImageViewResult result = await view.render(
            ImageViewRequest(viewportWidth: 8, viewportHeight: 6, frame: frame),
          );
          expect(result.frame, frame);
          expect(
            result.rgba,
            orderedEquals(thumbnail.rgba),
            reason: 'cover APNG frame $frame',
          );
        }
        await expectLater(
          view.render(
            const ImageViewRequest(
              viewportWidth: 8,
              viewportHeight: 6,
              frame: 3,
            ),
          ),
          throwsImage(ImageFailure.outOfRange, 'frame.index'),
        );
        await view.close();
        await input.close();
      },
    );

    test(
      'GIF, WebP and TIFF frames/pages are addressable and equal their full-size thumbnails',
      () async {
        final Map<String, List<(int, int)>> cases = <String, List<(int, int)>>{
          'gif/anim-12x8-dispose2.gif': <(int, int)>[
            (12, 8),
            (12, 8),
            (12, 8),
            (12, 8),
          ],
          'webp/anim-12x8-lossless.webp': <(int, int)>[
            (12, 8),
            (12, 8),
            (12, 8),
            (12, 8),
          ],
          'tiff/pages-3.tif': <(int, int)>[(6, 4), (3, 5), (8, 2)],
        };
        for (final MapEntry<String, List<(int, int)>> entry in cases.entries) {
          final ImageInput input = await runtime.openInput(
            viewFixture(entry.key),
          );
          final ImageView view = await input.createView();
          for (int frame = 0; frame < entry.value.length; frame++) {
            final (int w, int h) = entry.value[frame];
            final ImageThumbnail thumbnail = await input.thumbnail(
              boxWidth: w,
              boxHeight: h,
              frame: frame,
            );
            expect(thumbnail.width, w, reason: '${entry.key} frame $frame w');
            expect(thumbnail.height, h, reason: '${entry.key} frame $frame h');
            final ImageViewResult result = await view.render(
              ImageViewRequest(
                viewportWidth: w,
                viewportHeight: h,
                frame: frame,
              ),
            );
            expect(result.frame, frame);
            expect(result.width, w, reason: '${entry.key} frame $frame view w');
            expect(
              result.height,
              h,
              reason: '${entry.key} frame $frame view h',
            );
            expect(
              result.rgba,
              orderedEquals(thumbnail.rgba),
              reason: '${entry.key} frame $frame',
            );
          }
          await expectLater(
            view.render(
              ImageViewRequest(
                viewportWidth: entry.value.first.$1,
                viewportHeight: entry.value.first.$2,
                frame: entry.value.length,
              ),
            ),
            throwsImage(ImageFailure.outOfRange, 'frame.index'),
          );
          await view.close();
          await input.close();
        }
      },
    );

    test(
      'TIFF pages have per-page display dims: a viewport larger than the page gets transparent margins',
      () async {
        final ImageInput input = await runtime.openInput(
          viewFixture('tiff/pages-3.tif'),
        );
        final ImageView view = await input.createView();
        final ImageThumbnail thumbnail = await input.thumbnail(
          boxWidth: 8,
          boxHeight: 6,
          frame: 1,
        );
        expect(thumbnail.width, 3);
        expect(thumbnail.height, 5);
        final ImageViewResult result = await view.render(
          const ImageViewRequest(viewportWidth: 8, viewportHeight: 6, frame: 1),
        );
        expect(result.width, 8);
        expect(result.height, 6);
        for (int y = 0; y < 6; y++) {
          for (int x = 0; x < 8; x++) {
            final int d = (y * 8 + x) * 4;
            final bool inside = x < 3 && y < 5;
            if (inside) {
              final int s = (y * 3 + x) * 4;
              expect(
                result.rgba.sublist(d, d + 4),
                orderedEquals(thumbnail.rgba.sublist(s, s + 4)),
                reason: 'TIFF page1 pixel $x,$y',
              );
            } else {
              expect(
                result.rgba.sublist(d, d + 4),
                orderedEquals(<int>[0, 0, 0, 0]),
                reason: 'TIFF page1 margin $x,$y',
              );
            }
          }
        }
        await view.close();
        await input.close();
      },
    );
  });

  group('M6 view ranges, generation and lifetime', () {
    late QuirewiseImageRuntime runtime;
    setUp(() => runtime = testRuntime());
    tearDown(() => runtime.close());

    test(
      'invalid viewport, scale, tile and frame fail with stable details and the view stays usable',
      () async {
        final ImageInput input = await runtime.openInput(
          viewFixture('png/rgba-pattern-9x7.png'),
        );
        final ImageView view = await input.createView();
        const ImageViewRequest good = ImageViewRequest(
          viewportWidth: 9,
          viewportHeight: 7,
        );

        // Zero / inconsistent values are validated by the native view.
        await expectLater(
          view.render(
            const ImageViewRequest(viewportWidth: 0, viewportHeight: 7),
          ),
          throwsImage(ImageFailure.outOfRange, 'view.viewport'),
        );
        await expectLater(
          view.render(
            const ImageViewRequest(viewportWidth: 9, viewportHeight: 0),
          ),
          throwsImage(ImageFailure.outOfRange, 'view.viewport'),
        );
        await expectLater(
          view.estimate(
            const ImageViewRequest(viewportWidth: 0, viewportHeight: 7),
          ),
          throwsImage(ImageFailure.outOfRange, 'view.viewport'),
        );
        await expectLater(
          view.render(
            const ImageViewRequest(
              viewportWidth: 9,
              viewportHeight: 7,
              scaleNumerator: 0,
            ),
          ),
          throwsImage(ImageFailure.outOfRange, 'view.scale'),
        );
        await expectLater(
          view.render(
            const ImageViewRequest(
              viewportWidth: 9,
              viewportHeight: 7,
              scaleDenominator: 0,
            ),
          ),
          throwsImage(ImageFailure.outOfRange, 'view.scale'),
        );
        await expectLater(
          view.render(
            const ImageViewRequest(
              viewportWidth: 9,
              viewportHeight: 7,
              tileX: 5,
              tileWidth: 5,
              tileHeight: 7,
            ),
          ),
          throwsImage(ImageFailure.outOfRange, 'view.tile'),
        );
        await expectLater(
          view.render(
            const ImageViewRequest(
              viewportWidth: 9,
              viewportHeight: 7,
              tileY: 3,
              tileWidth: 9,
              tileHeight: 5,
            ),
          ),
          throwsImage(ImageFailure.outOfRange, 'view.tile'),
        );
        await expectLater(
          view.render(
            const ImageViewRequest(
              viewportWidth: 9,
              viewportHeight: 7,
              tileX: 1,
              tileWidth: 0,
              tileHeight: 7,
            ),
          ),
          throwsImage(ImageFailure.outOfRange, 'view.tile'),
        );
        await expectLater(
          view.render(
            const ImageViewRequest(
              viewportWidth: 9,
              viewportHeight: 7,
              frame: 1,
            ),
          ),
          throwsImage(ImageFailure.outOfRange, 'frame.index'),
        );
        await expectLater(
          view.estimate(
            const ImageViewRequest(
              viewportWidth: 9,
              viewportHeight: 7,
              frame: 2,
            ),
          ),
          throwsImage(ImageFailure.outOfRange, 'frame.index'),
        );

        // Dart-side rejection of values that cannot be represented in the
        // unsigned 32-bit native fields uses the same details.
        await expectLater(
          view.render(
            const ImageViewRequest(viewportWidth: -1, viewportHeight: 7),
          ),
          throwsImage(ImageFailure.outOfRange, 'view.viewport'),
        );
        await expectLater(
          view.render(
            const ImageViewRequest(
              viewportWidth: 9,
              viewportHeight: 7,
              tileX: -1,
            ),
          ),
          throwsImage(ImageFailure.outOfRange, 'view.tile'),
        );
        await expectLater(
          view.render(
            const ImageViewRequest(
              viewportWidth: 9,
              viewportHeight: 7,
              scaleNumerator: -1,
            ),
          ),
          throwsImage(ImageFailure.outOfRange, 'view.scale'),
        );
        await expectLater(
          view.render(
            const ImageViewRequest(
              viewportWidth: 9,
              viewportHeight: 7,
              frame: -1,
            ),
          ),
          throwsImage(ImageFailure.outOfRange, 'frame.index'),
        );

        final ImageViewResult result = await view.render(good);
        expect(result.rgba.every((int b) => b == 0), isFalse);
        expect(result.width, 9);
        expect(result.height, 7);

        await view.close();
        await input.close();
      },
    );

    test(
      'generation bumps by one on every native render call (including refusals), not on estimate',
      () async {
        final ImageInput input = await runtime.openInput(
          viewFixture('png/rgba-pattern-9x7.png'),
        );
        final ImageView view = await input.createView();
        const ImageViewRequest good = ImageViewRequest(
          viewportWidth: 9,
          viewportHeight: 7,
        );

        await view.estimate(good);
        final ImageViewResult first = await view.render(good);
        expect(first.generation, 1);
        await view.estimate(good);
        final ImageViewResult second = await view.render(good);
        expect(second.generation, 2);

        // A native range refusal still reaches the view and bumps generation.
        await expectLater(
          view.render(
            const ImageViewRequest(
              viewportWidth: 9,
              viewportHeight: 7,
              frame: 1,
            ),
          ),
          throwsImage(ImageFailure.outOfRange, 'frame.index'),
        );
        final ImageViewResult third = await view.render(good);
        expect(third.generation, 4);

        await view.close();
        await input.close();
      },
    );

    test(
      'a view survives its input closing; closed views/runtimes reject every call',
      () async {
        final QuirewiseImageRuntime session = testRuntime();
        final ImageInput input = await session.openInput(
          viewFixture('png/rgba-pattern-9x7.png'),
        );
        final ImageView view = await input.createView();
        final ImageViewResult result = await view.render(
          const ImageViewRequest(viewportWidth: 9, viewportHeight: 7),
        );
        final Uint8List keptPixels = result.rgba;
        expect(keptPixels.length, 9 * 7 * 4);

        await input.close();
        final ImageViewResult afterInputClose = await view.render(
          const ImageViewRequest(viewportWidth: 9, viewportHeight: 7),
        );
        expect(afterInputClose.rgba, orderedEquals(keptPixels));
        expect(afterInputClose.generation, 2);

        await view.close();
        await view.close(); // idempotent
        expect(view.isClosed, isTrue);
        await expectLater(
          view.render(
            const ImageViewRequest(viewportWidth: 9, viewportHeight: 7),
          ),
          throwsImage(ImageFailure.closed, 'closed.handle'),
        );
        await expectLater(
          view.estimate(
            const ImageViewRequest(viewportWidth: 9, viewportHeight: 7),
          ),
          throwsImage(ImageFailure.closed, 'closed.handle'),
        );

        // Returned pixels are Dart-owned copies and stay readable after close.
        expect(keptPixels.length, 9 * 7 * 4);
        expect(keptPixels[0], result.rgba[0]);

        // Closing the runtime closes every view still tracked.
        final ImageInput input2 = await session.openInput(
          viewFixture('png/rgba-pattern-9x7.png'),
        );
        final ImageView view2 = await input2.createView();
        await session.close();
        expect(view2.isClosed, isTrue);
        await expectLater(
          view2.render(
            const ImageViewRequest(viewportWidth: 9, viewportHeight: 7),
          ),
          throwsImage(ImageFailure.closed, 'closed.handle'),
        );
        await expectLater(
          session.setBudget(const ImageBudget()),
          throwsImage(ImageFailure.closed, 'closed.handle'),
        );
      },
    );
  });

  group('M6 view budget', () {
    late QuirewiseImageRuntime runtime;
    late ImageInput input;
    late ImageView view;
    const ImageViewRequest request = ImageViewRequest(
      viewportWidth: 64,
      viewportHeight: 48,
    );

    setUp(() async {
      runtime = testRuntime();
      input = await runtime.openInput(
        viewFixture('png/rgba-large-257x193.png'),
      );
      view = await input.createView();
    });
    tearDown(() async {
      await runtime.setBudget(const ImageBudget());
      await runtime.close();
    });

    test(
      'estimate equals render for the large image; default budget allows it',
      () async {
        final ImageViewCost cost = await view.estimate(request);
        expect(cost.decodedWidth, 257);
        expect(cost.decodedHeight, 193);
        expect(cost.displayWidth, 257);
        expect(cost.displayHeight, 193);
        expect(cost.scaledWidth, 257);
        expect(cost.scaledHeight, 193);
        expect(cost.outputWidth, 64);
        expect(cost.outputHeight, 48);
        expect(cost.decodedBytes, 257 * 193 * 4);
        expect(cost.workingBytes, 257 * 193 * 4);
        expect(cost.outputBytes, 64 * 48 * 4);
        expect(cost.flags, qwiViewFlagPostCrop);

        final ImageViewResult result = await view.render(request);
        expect(result.width, 64);
        expect(result.height, 48);
        expect(result.generation, 1);
        expect(result.flags, cost.flags);
        expect(result.decodedBytes, cost.decodedBytes);
        expect(result.workingBytes, cost.workingBytes);
        expect(result.outputBytes, cost.outputBytes);
        expect(result.cacheBytes, cost.cacheBytes);
      },
    );

    test(
      'budget caps refuse before decode with tooLarge/budget.<category> and leave the view usable',
      () async {
        // source cap (encoded source is 59854 bytes)
        await runtime.setBudget(const ImageBudget(maxSourceBytes: 100));
        await expectLater(
          view.render(request),
          throwsImage(ImageFailure.tooLarge, 'budget.source'),
        );
        await expectLater(
          view.estimate(request),
          throwsImage(ImageFailure.tooLarge, 'budget.source'),
        );

        // decoded cap is checked before working: both too small reports decoded first
        await runtime.setBudget(
          const ImageBudget(maxDecodedBytes: 1000, maxWorkingBytes: 1000),
        );
        await expectLater(
          view.render(request),
          throwsImage(ImageFailure.tooLarge, 'budget.decoded'),
        );
        await expectLater(
          view.estimate(request),
          throwsImage(ImageFailure.tooLarge, 'budget.decoded'),
        );

        await runtime.setBudget(const ImageBudget(maxWorkingBytes: 1000));
        await expectLater(
          view.render(request),
          throwsImage(ImageFailure.tooLarge, 'budget.working'),
        );
        await expectLater(
          view.estimate(request),
          throwsImage(ImageFailure.tooLarge, 'budget.working'),
        );

        await runtime.setBudget(const ImageBudget(maxOutputBytes: 100));
        await expectLater(
          view.render(request),
          throwsImage(ImageFailure.tooLarge, 'budget.output'),
        );
        await expectLater(
          view.estimate(request),
          throwsImage(ImageFailure.tooLarge, 'budget.output'),
        );

        // A refusal publishes nothing and leaves the handle usable: resetting
        // the budget makes the next render succeed.
        await runtime.setBudget(const ImageBudget());
        final ImageViewResult ok = await view.render(request);
        expect(ok.width, 64);
        expect(ok.height, 48);
        expect(ok.rgba.length, 64 * 48 * 4);

        // Zero restores defaults; a non-zero cap allows exactly the required
        // bytes and refuses one byte less.
        await runtime.setBudget(
          const ImageBudget(maxWorkingBytes: 257 * 193 * 4),
        );
        final ImageViewResult exact = await view.render(request);
        expect(exact.width, 64);
        await runtime.setBudget(
          const ImageBudget(maxWorkingBytes: 257 * 193 * 4 - 1),
        );
        await expectLater(
          view.render(request),
          throwsImage(ImageFailure.tooLarge, 'budget.working'),
        );
        await runtime.setBudget(const ImageBudget());
      },
    );

    test(
      'setBudget rejects values above the hard ceiling atomically',
      () async {
        // default context: maxPixels 16,777,216 -> memory ceiling 67,108,864
        await expectLater(
          runtime.setBudget(const ImageBudget(maxDecodedBytes: 67108864 + 1)),
          throwsImage(ImageFailure.outOfRange, 'budget.decoded'),
        );
        await expectLater(
          runtime.setBudget(const ImageBudget(maxWorkingBytes: 67108864 + 1)),
          throwsImage(ImageFailure.outOfRange, 'budget.working'),
        );
        await expectLater(
          runtime.setBudget(const ImageBudget(maxOutputBytes: 67108864 + 1)),
          throwsImage(ImageFailure.outOfRange, 'budget.output'),
        );
        await expectLater(
          runtime.setBudget(const ImageBudget(maxSourceBytes: 134217728 + 1)),
          throwsImage(ImageFailure.outOfRange, 'budget.source'),
        );
        await expectLater(
          runtime.setBudget(const ImageBudget(maxCacheBytes: 67108864 + 1)),
          throwsImage(ImageFailure.outOfRange, 'budget.cache'),
        );
        await expectLater(
          runtime.setBudget(const ImageBudget(maxLiveJobs: 4097)),
          throwsImage(ImageFailure.outOfRange, 'budget.live_jobs'),
        );

        // Rejection is atomic: a previously accepted cap stays in force.
        await runtime.setBudget(const ImageBudget(maxWorkingBytes: 1000));
        await expectLater(
          runtime.setBudget(
            const ImageBudget(
              maxWorkingBytes: 1000,
              maxDecodedBytes: 67108864 + 1,
            ),
          ),
          throwsImage(ImageFailure.outOfRange, 'budget.decoded'),
        );
        await expectLater(
          view.render(request),
          throwsImage(ImageFailure.tooLarge, 'budget.working'),
        );
        await runtime.setBudget(const ImageBudget());
        final ImageViewResult ok = await view.render(request);
        expect(ok.width, 64);
      },
    );
  });
}
