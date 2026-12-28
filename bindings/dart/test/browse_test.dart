// M6-1 real-library tests: browse probe, source info, frame info, thumbnails,
// share/readat, capabilities and lifetime.  Every test runs against the real
// shared native library named by QWI_LIBRARY (see support.dart).
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';
import 'package:quirewise_image/src/constants.dart';
import 'package:quirewise_image/src/errors.dart' show failureFromNativeStatus;
import 'package:test/test.dart';

import 'support.dart';

/// Fits on display dimensions without upscaling and samples NEAREST exactly as
/// the frozen browse rule in docs/DART_INTEGRATION.md (and qwi_browse.h) says.
({int width, int height, Uint8List rgba}) nearestFit(
  Uint8List rgba,
  int dw,
  int dh,
  int bw,
  int bh,
) {
  int outW;
  int outH;
  if (dw <= bw && dh <= bh) {
    outW = dw;
    outH = dh;
  } else {
    final double f = math.min(bw / dw, bh / dh);
    outW = math.max(1, (dw * f + 0.5).floor());
    outH = math.max(1, (dh * f + 0.5).floor());
  }
  final Uint8List out = Uint8List(outW * outH * 4);
  for (int dy = 0; dy < outH; dy++) {
    final int sy = math.min(dh - 1, ((2 * dy + 1) * dh) ~/ (2 * outH));
    for (int dx = 0; dx < outW; dx++) {
      final int sx = math.min(dw - 1, ((2 * dx + 1) * dw) ~/ (2 * outW));
      final int src = (sy * dw + sx) * 4;
      final int dst = (dy * outW + dx) * 4;
      out.setRange(dst, dst + 4, rgba, src);
    }
  }
  return (width: outW, height: outH, rgba: out);
}

/// EXIF orientation 6 (rotate 90 degrees clockwise) applied to stored pixels.
Uint8List applyOrientation6(Uint8List stored, int w, int h) {
  // Display is h x w: display(dx, dy) = stored(x = dy, y = h - 1 - dx).
  final int dw = h;
  final int dh = w;
  final Uint8List out = Uint8List(stored.length);
  for (int dy = 0; dy < dh; dy++) {
    for (int dx = 0; dx < dw; dx++) {
      final int src = ((h - 1 - dx) * w + dy) * 4;
      final int dst = (dy * dw + dx) * 4;
      out.setRange(dst, dst + 4, stored, src);
    }
  }
  return out;
}

Matcher throwsImage(ImageFailure code, String detail) => throwsA(
  isA<ImageSdkError>()
      .having((ImageSdkError e) => e.code, 'code', code)
      .having((ImageSdkError e) => e.detail, 'detail', detail),
);

void main() {
  group('M6 browse probe and source info', () {
    late QuirewiseImageRuntime runtime;
    setUp(() => runtime = testRuntime());
    tearDown(() => runtime.close());

    test(
      'probe reports supported still PNG facts without opening a source',
      () async {
        final Uint8List bytes = readFixture('transparent-2x2.png');
        final ImageSourceInfo info = await runtime.probe(bytes);
        expect(info.detect, ImageDetection.supported);
        expect(info.format, 'png');
        expect(info.sequenceKind, ImageSequenceKind.single);
        expect(info.defaultRole, ImageDefaultRole.only);
        expect(info.storedWidth, 2);
        expect(info.storedHeight, 2);
        expect(info.displayWidth, 2);
        expect(info.displayHeight, 2);
        expect(info.orientation, 0);
        expect(info.bitDepth, 8);
        expect(info.channels, 4);
        expect(info.alpha, ImageAlphaKind.straight);
        expect(info.hasAlpha, isTrue);
        expect(info.frameCount, 1);
        expect(info.animationFrameCount, 0);
        expect(info.layerCount, 0);
        expect(info.hasCover, isFalse);
        expect(info.alphaNotPreserved, isFalse);
        expect(info.colourUnmanaged, isTrue);
        expect(info.canDecodeFull, isTrue);
        expect(info.canThumbnail, isTrue);
        expect(info.canRegionNative, isFalse);
        expect(info.totalBytes, bytes.length);
        expect(info.contentTagKnown, isTrue);
        expect(info.contentTag, isNot(0));
        expect(info.colourPolicy, ImageColourPolicy.codecRgba8);
      },
    );

    test(
      'probe classifies unknown, corrupt and valid fixtures explicitly',
      () async {
        final ImageSourceInfo unknown = await runtime.probe(
          readFixture('not-a-png.bin'),
        );
        expect(unknown.detect, ImageDetection.unknown);
        expect(unknown.format, isEmpty);

        final ImageSourceInfo corrupt = await runtime.probe(
          readFixture('truncated.png'),
        );
        expect(corrupt.detect, ImageDetection.corrupt);

        for (final String name in <String>[
          'sample-3x2.png',
          'palette-alpha-2x1.png',
          'gray-2x1.png',
          'gray-alpha-2x1.png',
          'lowdepth-1x1.png',
          'jpeg-rgb-4x3.jpg',
          'jpeg-exif-orient6-4x3.jpg',
          'animated-2x2.apng',
        ]) {
          final ImageSourceInfo info = await runtime.probe(readFixture(name));
          expect(info.detect, ImageDetection.supported, reason: name);
          expect(info.canDecodeFull, isTrue, reason: name);
          expect(info.canThumbnail, isTrue, reason: name);
        }
      },
    );

    test(
      'JPEG probe reports stored and display dimensions plus raw orientation',
      () async {
        final ImageSourceInfo info = await runtime.probe(
          readFixture('jpeg-exif-orient6-4x3.jpg'),
        );
        expect(info.format, 'jpg');
        expect(info.storedWidth, 4);
        expect(info.storedHeight, 3);
        expect(info.displayWidth, 3);
        expect(info.displayHeight, 4);
        expect(info.orientation, 6);
        expect(info.orientationWillApply, isTrue);
        expect(info.orientationApplied, isFalse);
        expect(info.canOrientation, isTrue);
        expect(info.alpha, ImageAlphaKind.none);
        expect(info.hasAlpha, isFalse);

        final ImageSourceInfo plain = await runtime.probe(
          readFixture('jpeg-exif-orient1-4x3.jpg'),
        );
        expect(plain.orientation, 1);
        expect(plain.orientationWillApply, isFalse);
        expect(plain.displayWidth, plain.storedWidth);
      },
    );

    test(
      'APNG probe reports animation frames, delays and loop metadata',
      () async {
        final ImageSourceInfo info = await runtime.probe(
          readFixture('animated-2x2.apng'),
        );
        expect(info.format, 'apng');
        expect(info.sequenceKind, ImageSequenceKind.animation);
        expect(info.isAnimated, isTrue);
        expect(info.frameCount, 2);
        expect(info.animationFrameCount, 2);
        expect(info.hasCover, isFalse);
        expect(info.defaultRole, ImageDefaultRole.animationFrame0);
        expect(info.pageCount, 0);
        expect(info.canTiming, isTrue);

        final ImageInput input = await runtime.openInput(
          readFixture('animated-2x2.apng'),
        );
        addTearDown(input.close);
        final ImageFrameInfo frame0 = await input.frameInfo(0);
        final ImageFrameInfo frame1 = await input.frameInfo(1);
        expect(frame0.index, 0);
        expect(frame0.kind, ImageFrameKind.animation);
        expect(frame1.index, 1);
        expect(frame1.kind, ImageFrameKind.animation);
        expect(frame0.displayWidth, 2);
        expect(frame0.displayHeight, 2);
        expect(frame0.hasLoop, frame1.hasLoop); // same file-level loop metadata
        await expectLater(
          input.frameInfo(2),
          throwsImage(ImageFailure.outOfRange, 'frame.index'),
        );
        await expectLater(
          input.frameInfo(-1),
          throwsImage(ImageFailure.outOfRange, 'frame.index'),
        );
      },
    );

    test(
      'openInput rejects unknown, corrupt and empty content with stable details',
      () async {
        final Uint8List unknown = readFixture('not-a-png.bin');
        await expectLater(
          runtime.openInput(unknown),
          throwsImage(ImageFailure.unsupported, 'probe.unknown_format'),
        );
        await expectLater(
          runtime.openInput(readFixture('truncated.png')),
          throwsImage(ImageFailure.malformed, 'probe.corrupt'),
        );
        await expectLater(
          runtime.openInput(Uint8List(0)),
          throwsImage(ImageFailure.malformed, 'input.empty'),
        );
      },
    );

    test('openInput copies the input before the Future returns', () async {
      final Uint8List bytes = readFixture('transparent-2x2.png');
      final ImageInput input = await runtime.openInput(bytes);
      addTearDown(input.close);
      bytes.fillRange(0, bytes.length, 0); // the caller reuses its buffer
      final ImageThumbnail thumb = await input.thumbnail(
        boxWidth: 2,
        boxHeight: 2,
      );
      expect(thumb.width, 2);
      expect(thumb.height, 2);
      final ImageSourceInfo info = await input.info();
      expect(info.format, 'png');
      expect(info.displayWidth, 2);
    });

    test(
      'browse source opens a 4-bit indexed PNG the editing path rejects',
      () async {
        final Uint8List bytes = readFixture('lowdepth-1x1.png');
        // The editing API keeps its 8-bit PNG restriction.
        await expectLater(
          runtime.openBytes(bytes),
          throwsImage(ImageFailure.unsupported, 'png.bit_depth'),
        );
        // Browse reads it from the Image probe/decode path.
        final ImageSourceInfo info = await runtime.probe(bytes);
        expect(info.detect, ImageDetection.supported);
        expect(info.format, 'png');
        final ImageInput input = await runtime.openInput(bytes);
        addTearDown(input.close);
        final ImageThumbnail thumb = await input.thumbnail(
          boxWidth: 4,
          boxHeight: 4,
        );
        expect(thumb.width, 1);
        expect(thumb.height, 1);
        expect(thumb.source, ImageThumbnailSource.fullDecodeSampled);
      },
    );

    test(
      'info exposes the handle-local requested/read byte counters',
      () async {
        final Uint8List bytes = readFixture('sample-3x2.png');
        final ImageInput input = await runtime.openInput(bytes);
        addTearDown(input.close);
        final ImageSourceInfo info = await input.info();
        expect(info.totalBytes, bytes.length);
        expect(info.requestedBytes, greaterThanOrEqualTo(bytes.length));
        expect(info.readBytes, greaterThanOrEqualTo(bytes.length));
        expect(info.contentTagKnown, isTrue);
        expect(info.contentTag, isNot(0));
      },
    );
  });

  group('M6 browse thumbnails', () {
    late QuirewiseImageRuntime runtime;
    setUp(() => runtime = testRuntime());
    tearDown(() => runtime.close());

    test(
      'PNG thumbnail fits the box with NEAREST sampling and reports flags',
      () async {
        final Uint8List bytes = readFixture('sample-3x2.png');
        final ImageInput input = await runtime.openInput(bytes);
        addTearDown(input.close);
        final ImageThumbnail thumb = await input.thumbnail(
          boxWidth: 2,
          boxHeight: 2,
        );
        expect((thumb.width, thumb.height), (2, 1));
        expect(thumb.frame, 0);
        expect(thumb.source, ImageThumbnailSource.fullDecodeSampled);
        expect(thumb.orientationApplied, isFalse);
        expect(thumb.interpolation, ImageThumbnailInterpolation.nearest);
        expect(thumb.colourPolicy, ImageColourPolicy.codecRgba8);
        expect(thumb.outputBytes, 2 * 1 * 4);
        expect(thumb.rgba.length, thumb.outputBytes);
        expect(thumb.decodedBytes, greaterThanOrEqualTo(3 * 2 * 4));
        expect(thumb.colourUnmanaged, isTrue);
        expect(thumb.alphaNotPreserved, isFalse);

        // The SDK's own full decode of this 8-bit PNG is the edit-path render.
        final imageProject = await runtime.openBytes(bytes);
        final snap = await imageProject.snapshot();
        final Raster full = await snap.render();
        final expected = nearestFit(full.rgba, full.width, full.height, 2, 2);
        expect(thumb.width, expected.width);
        expect(thumb.height, expected.height);
        expect(thumb.rgba, expected.rgba);
        await snap.close();
        await imageProject.close();
      },
    );

    test(
      'thumbnails never upscale; one zero box side is a square box',
      () async {
        final Uint8List bytes = readFixture('sample-3x2.png');
        final ImageInput input = await runtime.openInput(bytes);
        addTearDown(input.close);
        final ImageThumbnail big = await input.thumbnail(
          boxWidth: 64,
          boxHeight: 64,
        );
        expect((big.width, big.height), (3, 2));
        final ImageThumbnail square = await input.thumbnail(
          boxWidth: 0,
          boxHeight: 4,
        );
        expect((square.width, square.height), (3, 2));
        final ImageThumbnail square2 = await input.thumbnail(
          boxWidth: 4,
          boxHeight: 0,
        );
        expect((square2.width, square2.height), (3, 2));
      },
    );

    test(
      'JPEG thumbnail applies EXIF orientation by default and STORED keeps it',
      () async {
        final Uint8List bytes = readFixture('jpeg-exif-orient6-4x3.jpg');
        final ImageInput input = await runtime.openInput(bytes);
        addTearDown(input.close);

        // Stored pixels come from the existing preview path (orientation never
        // applied there); this is the SDK full decode of the stored JPEG.
        final preview = await runtime.openPreview(bytes);
        final Raster stored = await preview.read(0);
        await preview.close();
        expect((stored.width, stored.height), (4, 3));

        final ImageThumbnail display = await input.thumbnail(
          boxWidth: 64,
          boxHeight: 64,
        );
        expect((display.width, display.height), (3, 4));
        expect(display.orientationApplied, isTrue);
        expect(display.rgba, applyOrientation6(stored.rgba, 4, 3));

        final ImageThumbnail raw = await input.thumbnail(
          boxWidth: 64,
          boxHeight: 64,
          orientation: ImageOrientationPolicy.stored,
        );
        expect((raw.width, raw.height), (4, 3));
        expect(raw.orientationApplied, isFalse);
        expect(raw.rgba, stored.rgba);
      },
    );

    test(
      'thumbnail frame selection uses the SDK addressable frame index',
      () async {
        final Uint8List bytes = readFixture('animated-2x2.apng');
        final ImageInput input = await runtime.openInput(bytes);
        addTearDown(input.close);
        final ImageThumbnail frame0 = await input.thumbnail(
          boxWidth: 2,
          boxHeight: 2,
          frame: 0,
        );
        final ImageThumbnail frame1 = await input.thumbnail(
          boxWidth: 2,
          boxHeight: 2,
          frame: 1,
        );
        expect(frame0.frame, 0);
        expect(frame1.frame, 1);
        expect(frame1.rgba, isNot(frame0.rgba));
        await expectLater(
          input.thumbnail(boxWidth: 2, boxHeight: 2, frame: 2),
          throwsImage(ImageFailure.outOfRange, 'frame.index'),
        );
        await expectLater(
          input.thumbnail(boxWidth: 2, boxHeight: 2, frame: -1),
          throwsImage(ImageFailure.outOfRange, 'frame.index'),
        );
      },
    );

    test(
      'a zero box fails with thumbnail.box and the source stays usable',
      () async {
        final ImageInput input = await runtime.openInput(
          readFixture('sample-3x2.png'),
        );
        addTearDown(input.close);
        await expectLater(
          input.thumbnail(),
          throwsImage(ImageFailure.outOfRange, 'thumbnail.box'),
        );
        await expectLater(
          input.thumbnail(boxWidth: -1, boxHeight: 2),
          throwsImage(ImageFailure.outOfRange, 'thumbnail.box'),
        );
        // Next valid request still works: no partial state was published.
        final ImageThumbnail ok = await input.thumbnail(
          boxWidth: 2,
          boxHeight: 2,
        );
        expect((ok.width, ok.height), (2, 1));
      },
    );

    test('requireAlphaExact succeeds when alpha is preserved', () async {
      final ImageInput input = await runtime.openInput(
        readFixture('transparent-2x2.png'),
      );
      addTearDown(input.close);
      final ImageThumbnail normal = await input.thumbnail(
        boxWidth: 2,
        boxHeight: 2,
      );
      expect(normal.alphaNotPreserved, isFalse);
      final ImageThumbnail exact = await input.thumbnail(
        boxWidth: 2,
        boxHeight: 2,
        requireAlphaExact: true,
      );
      expect(exact.rgba, normal.rgba);
      expect(exact.limitations & qwiLimitAlphaNotPreserved, 0);
    });
  });

  group('M6 browse lifetime, share, readat and capabilities', () {
    late QuirewiseImageRuntime runtime;
    setUp(() => runtime = testRuntime());
    tearDown(() => runtime.close());

    test(
      'source close is idempotent; closed sources reject every operation',
      () async {
        final ImageInput input = await runtime.openInput(
          readFixture('sample-3x2.png'),
        );
        await input.close();
        await input.close();
        expect(input.isClosed, isTrue);
        await expectLater(
          input.info(),
          throwsImage(ImageFailure.closed, 'closed.handle'),
        );
        await expectLater(
          input.frameInfo(0),
          throwsImage(ImageFailure.closed, 'closed.handle'),
        );
        await expectLater(
          input.thumbnail(boxWidth: 2, boxHeight: 2),
          throwsImage(ImageFailure.closed, 'closed.handle'),
        );
      },
    );

    test('runtime close closes tracked sources', () async {
      final ImageInput input = await runtime.openInput(
        readFixture('sample-3x2.png'),
      );
      await runtime.close();
      expect(input.isClosed, isTrue);
      await expectLater(
        input.info(),
        throwsImage(ImageFailure.closed, 'closed.handle'),
      );
      await runtime.close(); // idempotent
    });

    test(
      'shareTo gives an independent handle that outlives the source runtime',
      () async {
        final QuirewiseImageRuntime other = testRuntime();
        addTearDown(other.close);
        final ImageInput original = await runtime.openInput(
          readFixture('transparent-2x2.png'),
        );
        final ImageSourceInfo before = await original.info();
        final ImageInput shared = await original.shareTo(other);
        expect(shared.isClosed, isFalse);
        final ImageSourceInfo sharedInfo = await shared.info();
        expect(sharedInfo.format, before.format);
        expect(sharedInfo.storedWidth, before.storedWidth);
        expect(sharedInfo.contentTag, before.contentTag);
        expect(sharedInfo.readBytes, lessThanOrEqualTo(before.readBytes));
        await runtime.close();
        expect(original.isClosed, isTrue);
        // The shared handle keeps working after the original context is gone.
        final ImageThumbnail thumb = await shared.thumbnail(
          boxWidth: 2,
          boxHeight: 2,
        );
        expect((thumb.width, thumb.height), (2, 2));
        await shared.close();
        await shared.close();
      },
    );

    test(
      'openInputReadAt serves content and counts requested/read bytes',
      () async {
        final Uint8List bytes = readFixture('sample-3x2.png');
        int calls = 0;
        int maxEnd = 0;
        final ImageInput input = await runtime.openInputReadAt(
          totalSize: bytes.length,
          readAt: (int offset, Uint8List destination) {
            calls++;
            final int n = math.min(destination.length, bytes.length - offset);
            destination.setRange(0, n, bytes, offset);
            maxEnd = math.max(maxEnd, offset + n);
            return n;
          },
        );
        addTearDown(input.close);
        final ImageSourceInfo info = await input.info();
        expect(info.format, 'png');
        expect(info.readerBacked, isTrue);
        expect(info.borrowedBytes, isFalse);
        expect(info.totalBytes, bytes.length);
        expect(info.contentTagKnown, isFalse);
        expect(info.readBytes, greaterThan(0));
        expect(info.requestedBytes, greaterThanOrEqualTo(info.readBytes));
        expect(maxEnd, lessThanOrEqualTo(bytes.length));
        expect(calls, greaterThan(0));
        final ImageThumbnail thumb = await input.thumbnail(
          boxWidth: 64,
          boxHeight: 64,
        );
        expect((thumb.width, thumb.height), (3, 2));
        // Reader-backed sources cannot be shared.
        final QuirewiseImageRuntime other = testRuntime();
        addTearDown(other.close);
        await expectLater(
          sharedOrError(input, other),
          throwsImage(ImageFailure.unsupported, 'source.not_shareable'),
        );
      },
    );

    test('a short read inside the declared range is a stable IO error', () async {
      final Uint8List bytes = readFixture('sample-3x2.png');
      int calls = 0;
      await expectLater(
        runtime.openInputReadAt(
          totalSize: bytes.length,
          readAt: (int offset, Uint8List destination) {
            calls++;
            // Supply only part of the requested span while not at end of input.
            final int n = math.min(
              math.min(destination.length, bytes.length - offset),
              8,
            );
            destination.setRange(0, n, bytes, offset);
            return n;
          },
        ),
        throwsA(
          isA<ImageSdkException>().having(
            (ImageSdkException e) => e.detail,
            'detail',
            'source.short_read',
          ),
        ),
      );
      expect(calls, greaterThan(0));
    });

    test(
      'format capabilities are static, typed and reject unknown formats',
      () async {
        final ImageFormatCapabilities png = runtime.formatCapabilities('png');
        expect(png.format, 'png');
        expect(png.canDecodeFull, isTrue);
        expect(png.canThumbnail, isTrue);
        expect(png.supportsAnimation, isFalse);

        final ImageFormatCapabilities jpg = runtime.formatCapabilities('jpeg');
        expect(jpg.format, 'jpg');
        expect(jpg.canOrientation, isTrue);

        final ImageFormatCapabilities gif = runtime.formatCapabilities('gif');
        expect(gif.supportsAnimation, isTrue);
        expect(gif.canTiming, isTrue);

        final ImageFormatCapabilities tiff = runtime.formatCapabilities('tiff');
        expect(tiff.supportsPages, isTrue);
        expect(tiff.alphaMayBeLost, isTrue);

        await expectLater(
          () async => runtime.formatCapabilities('definitely-not-a-format'),
          throwsImage(ImageFailure.notFound, 'format.unknown'),
        );
      },
    );

    test('the appended status codes map to distinct ImageFailure values', () {
      expect(
        failureFromNativeStatus(qwiEStale, qwiErrorState),
        ImageFailure.stale,
      );
      expect(
        failureFromNativeStatus(qwiETimeout, qwiErrorCancelled),
        ImageFailure.timeout,
      );
      expect(
        failureFromNativeStatus(qwiEInvalidArgument, qwiErrorInvalidArgument),
        ImageFailure.invalidArgument,
      );
      expect(
        failureFromNativeStatus(qwiEClosed, qwiErrorClosed),
        ImageFailure.closed,
      );
    });
  });

  test('capabilities list advertises the five appended M6-1 ids', () {
    final QuirewiseImageRuntime runtime = testRuntime();
    addTearDown(runtime.close);
    expect(
      runtime.capabilities,
      containsAll(<String>[
        'probe.info',
        'probe.locatable',
        'thumbnail',
        'orientation.apply',
        'format.capabilities',
      ]),
    );
    expect(runtime.capabilities.length, expectedCapabilities.length);
  });
}

/// Calls shareTo and converts any thrown error to a Future (for expectLater).
Future<ImageInput> sharedOrError(
  ImageInput input,
  QuirewiseImageRuntime target,
) async {
  return input.shareTo(target);
}
