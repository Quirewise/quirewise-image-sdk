// 16-bit precision, metadata/colour and APNG write through the real shared
// library (qwi_precision.h additive surface).
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';
import 'package:test/test.dart';

import 'support.dart';

int _be32(Uint8List d, int o) =>
    (d[o] << 24) | (d[o + 1] << 16) | (d[o + 2] << 8) | d[o + 3];

int _findChunk(Uint8List png, String type) {
  int p = 8;
  while (p + 12 <= png.length) {
    final int len = _be32(png, p);
    if (p + 12 + len > png.length) return -1;
    bool match = true;
    for (int i = 0; i < 4; ++i) {
      if (png[p + 4 + i] != type.codeUnitAt(i)) {
        match = false;
        break;
      }
    }
    if (match) return p + 8;
    p += 12 + len;
  }
  return -1;
}

void main() {
  group('precision / metadata / APNG (real library)', () {
    late QuirewiseImageRuntime runtime;

    setUp(() {
      runtime = testRuntime();
    });

    tearDown(() async {
      await runtime.close();
    });

    test('16-bit encode/decode round trip and lossless edit session', () {
      final Uint16List samples = Uint16List(3 * 2 * 3);
      for (int i = 0; i < samples.length; ++i) {
        samples[i] = (i * 4099 + 17) & 0xFFFF;
      }
      final ImagePixels16 image = ImagePixels16(
          width: 3,
          height: 2,
          format: ImagePixels16Format.rgb48,
          samples: samples);
      final Uint8List png = QuirewisePrecision.encodePixels16(runtime, image);
      expect(png.sublist(0, 2), <int>[137, 80]);
      expect(QuirewisePrecision.probePixels16(runtime, png), 1);

      final ImagePixels16 back = QuirewisePrecision.decodePixels16(runtime, png);
      expect(back.width, 3);
      expect(back.height, 2);
      expect(back.format, ImagePixels16Format.rgb48);
      expect(back.samples.length, samples.length);
      for (int i = 0; i < samples.length; ++i) {
        expect(back.samples[i], samples[i]);
      }

      final ImagePixels16Edit edit =
          QuirewisePrecision.createPixels16Edit(runtime, png);
      try {
        ImagePixels16EditInfo info = edit.info;
        expect(info.width, 3);
        expect(info.height, 2);
        expect(info.snapshotCount, 1);
        expect(info.currentId, 1);
        expect(info.canUndo, isFalse);
        expect(info.hasOriginal, isTrue);
        expect(() => edit.undo(), throwsA(isA<ImagePrecisionException>()));

        edit.rotate(1);
        info = edit.info;
        expect(info.width, 2);
        expect(info.height, 3);
        expect(info.currentId, 2);

        edit.crop(0, 0, 1, 2);
        info = edit.info;
        expect(info.width, 1);
        expect(info.height, 2);
        expect(info.currentId, 3);

        edit.undo();
        info = edit.info;
        expect(info.width, 2);
        expect(info.height, 3);
        expect(info.currentId, 2);

        edit.rotate(3);
        final Uint8List original = edit.originalPng();
        expect(original.length, png.length);
        for (int i = 0; i < png.length; ++i) {
          expect(original[i], png[i]);
        }
        final Uint8List encoded = edit.encodePng();
        final ImagePixels16 reopened =
            QuirewisePrecision.decodePixels16(runtime, encoded);
        expect(reopened.width, 3);
        expect(reopened.height, 2);
        expect(reopened.format, ImagePixels16Format.rgb48);
      } finally {
        edit.release();
      }
    });

    test('legacy decode loss report for 16-bit input', () {
      final Uint16List samples = Uint16List(3 * 2 * 3);
      for (int i = 0; i < samples.length; ++i) {
        samples[i] = (i * 2731 + 5) & 0xFFFF;
      }
      final Uint8List png = QuirewisePrecision.encodePixels16(
          runtime,
          ImagePixels16(
              width: 3,
              height: 2,
              format: ImagePixels16Format.rgb48,
              samples: samples));
      final ImageDecoded8 decoded = QuirewisePrecision.decodeLoss(runtime, png);
      expect(decoded.rgba.length, 3 * 2 * 4);
      expect(decoded.loss.sourceWidth, 3);
      expect(decoded.loss.sourceHeight, 2);
      expect(decoded.loss.sourceBitDepth, 16);
      expect(decoded.loss.downconverted16To8, isTrue);
      expect(decoded.loss.metadataNotExposed, isFalse);
      // The legacy 16-bit path rejects the 16-bit input explicitly.
      expect(
          QuirewisePrecision.decodePixels16(
                  runtime, readFixture('precision/valid-gray16-srgb.png'))
              .width,
          2);
      expect(() => QuirewisePrecision.decodePixels16(
          runtime, readFixture('precision/valid-rgb8-hdr.png')),
          throwsA(isA<ImagePrecisionException>()));
    });

    test('metadata read, authorized removal and chunk-preserving embed', () {
      final Uint8List hdr = readFixture('precision/valid-rgb8-hdr.png');
      final ImageMetadataHandle meta =
          QuirewisePrecision.openMetadata(runtime, hdr);
      try {
        final ImageMetadataInfo info = meta.info;
        expect(info.width, 2);
        expect(info.height, 2);
        expect(info.bitDepth, 8);
        expect(info.colorType, 2);
        expect(info.hasGama, isTrue);
        expect(info.gama, 45455);
        expect(info.hasIccp, isTrue);
        expect(info.iccpProfileSize, 128);
        expect(info.hasMdcv, isTrue);
        expect(info.hasClli, isTrue);
        expect(info.hasCicp, isTrue);
        final Uint8List icc = meta.iccProfile();
        expect(icc.length, 128);

        final int iccpBit = QwiMetadataKind.bit(QwiMetadataKind.iccp);
        expect(() => meta.remove(removeMask: iccpBit, allowLossMask: 0),
            throwsA(isA<ImagePrecisionException>()));
        expect(meta.info.hasIccp, isTrue);
        expect(meta.remove(removeMask: iccpBit, allowLossMask: iccpBit), iccpBit);
        expect(meta.info.hasIccp, isFalse);
        // The RGB sBIT is incompatible with an RGBA64 target: remove it with
        // explicit authorization before embedding.
        final int sbitBit = QwiMetadataKind.bit(QwiMetadataKind.sbit);
        expect(meta.remove(removeMask: sbitBit, allowLossMask: sbitBit), sbitBit);

        final Uint16List samples = Uint16List(2 * 2 * 4);
        for (int i = 0; i < samples.length; ++i) {
          samples[i] = (i * 8191 + 3) & 0xFFFF;
        }
        final Uint8List plain = QuirewisePrecision.encodePixels16(
            runtime,
            ImagePixels16(
                width: 2,
                height: 2,
                format: ImagePixels16Format.rgba64,
                samples: samples));
        expect(() => meta.embed(plain), throwsA(isA<ImagePrecisionException>()));
        final Uint8List embedded = meta.embed(plain, unsafeChunks: true);
        expect(embedded.length, greaterThan(plain.length));
        final ImageMetadataHandle reopened =
            QuirewisePrecision.openMetadata(runtime, embedded);
        try {
          final ImageMetadataInfo info2 = reopened.info;
          expect(info2.hasIccp, isFalse);
          expect(info2.hasSbit, isFalse);
          expect(info2.hasGama, isTrue);
          expect(info2.hasMdcv, isTrue);
          expect(info2.bitDepth, 16);
          expect(info2.colorType, 6);
        } finally {
          reopened.release();
        }
        expect(QuirewisePrecision.decodePixels16(runtime, embedded).samples.length,
            samples.length);
      } finally {
        meta.release();
      }
      expect(
          () => QuirewisePrecision.openMetadata(
              runtime, readFixture('precision/corrupt-iccp-crc.png')),
          throwsA(isA<ImagePrecisionException>()));
    });

    test('APNG write 8-bit and 16-bit', () {
      final Uint8List f0 = Uint8List.fromList(
          List<int>.generate(2 * 2 * 4, (int i) => (i * 9 + 2) & 0xFF));
      final Uint8List f1 =
          Uint8List.fromList(List<int>.generate(1 * 4, (int i) => 190 - i * 7));
      final Uint8List apng = QuirewisePrecision.encodeApng(
          runtime,
          ImageApngSpec(
            width: 2,
            height: 2,
            colorType: 6,
            bitDepth: 8,
            loopCount: 3,
            frames: <ImageApngFrame>[
              ImageApngFrame(
                  width: 2, height: 2, delayNum: 1, delayDen: 10, samples: f0),
              ImageApngFrame(
                  width: 1,
                  height: 1,
                  xOffset: 1,
                  yOffset: 1,
                  delayNum: 2,
                  delayDen: 10,
                  disposeOp: 1,
                  samples: f1),
            ],
          ));
      expect(apng.sublist(0, 2), <int>[137, 80]);
      final int actl = _findChunk(apng, 'acTL');
      expect(actl, greaterThan(0));
      expect(_be32(apng, actl), 2);
      expect(_be32(apng, actl + 4), 3);
      expect(_findChunk(apng, 'fcTL'), greaterThan(0));
      expect(_findChunk(apng, 'fdAT'), greaterThan(0));

      final Uint8List f0_16 = Uint8List.fromList(List<int>.generate(
          2 * 2 * 3 * 2, (int i) => (i * 37 + 1) & 0xFF));
      final Uint8List apng16 = QuirewisePrecision.encodeApng(
          runtime,
          ImageApngSpec(
            width: 2,
            height: 2,
            colorType: 2,
            bitDepth: 16,
            frames: <ImageApngFrame>[
              ImageApngFrame(
                  width: 2, height: 2, delayNum: 1, delayDen: 10, samples: f0_16),
            ],
          ));
      expect(apng16[24], 16);
      expect(_findChunk(apng16, 'acTL'), greaterThan(0));
      expect(
          () => QuirewisePrecision.encodeApng(
              runtime,
              ImageApngSpec(
                width: 2,
                height: 2,
                colorType: 6,
                bitDepth: 4,
                frames: <ImageApngFrame>[
                  ImageApngFrame(width: 2, height: 2, samples: f0),
                ],
              )),
          throwsA(isA<ImagePrecisionException>()));
    });
  });
}
