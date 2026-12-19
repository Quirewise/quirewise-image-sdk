// Lesson 6 (M3) - crop, right-angle rotation, rational scaling, opaque-only
// JPEG export and explicit loss / metadata / orientation / opacity diagnostics.
//
// Run: dart run lessons/lesson_06_jpeg_and_transforms.dart --lib /path/to/libquirewise_image_sdk.so
import 'dart:io';
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';

String _libraryFromArgs(List<String> args) {
  final int index = args.indexOf('--lib');
  final String? path = index >= 0 && index + 1 < args.length
      ? args[index + 1]
      : Platform.environment['QWI_LIBRARY'];
  if (path == null || path.isEmpty) {
    stderr.writeln('usage: dart run lessons/lesson_06_jpeg_and_transforms.dart --lib <native library>');
    exit(2);
  }
  return path;
}

void _expect(bool ok, String what) {
  if (!ok) {
    throw StateError('FAILED: $what');
  }
  print('PASS $what');
}

Future<void> main(List<String> args) async {
  final QuirewiseImageRuntime runtime =
      QuirewiseImageRuntime.load(libraryPath: _libraryFromArgs(args));
  try {
    // Start with a 2x1 opaque red canvas (two opaque red pixels).
    final ImageProject project = await runtime.fromRgba((
      width: 2,
      height: 1,
      rgba: Uint8List.fromList(<int>[255, 0, 0, 255, 255, 0, 0, 255]),
    ));
    try {
      ImageSnapshot s = await project.snapshot();
      SnapshotDiagnostics d = await s.diagnostics();
      _expect(d.source == ImageSource.rgba8 && d.opaque && !d.lossySource,
          'source rgba8, fully opaque, not lossy');
      _expect(!d.exifOrientationPresent && d.exifOrientation == 0 && !d.metadataDiscarded,
          'no EXIF orientation or metadata for an in-memory rgba project');
      await s.close();

      // Rotate 90 degrees clockwise: 2x1 becomes 1x2, pixels move exactly.
      await project.rotate(quarterTurns: 1);
      s = await project.snapshot();
      Raster r = await s.render();
      _expect(r.width == 1 && r.height == 2, '90 CW turns a 2x1 canvas into 1x2');
      _expect(r.rgba.length == 8 && r.rgba[3] == 255 && r.rgba[7] == 255,
          'rotated canvas stays fully opaque');
      await s.close();

      // Scale by the exact rational factor 2/1: 1x2 becomes 2x4.
      await project.scale(numerator: 2, denominator: 1);
      s = await project.snapshot();
      r = await s.render();
      _expect(r.width == 2 && r.height == 4, 'scaling by 2/1 gives a 2x4 canvas');
      bool allRedOpaque = true;
      for (int i = 0; i < 8; i++) {
        if (r.rgba[i * 4] != 255 || r.rgba[i * 4 + 1] != 0 || r.rgba[i * 4 + 2] != 0 || r.rgba[i * 4 + 3] != 255) {
          allRedOpaque = false;
        }
      }
      _expect(allRedOpaque, 'nearest-neighbour upscale replicates the opaque red pixels');

      // Export JPEG: allowed because every rendered alpha is 255.
      final Uint8List jpeg = await s.encode(ImageOutput.jpeg);
      _expect(jpeg.length > 100 && jpeg[0] == 0xFF && jpeg[1] == 0xD8 &&
              jpeg[jpeg.length - 2] == 0xFF && jpeg[jpeg.length - 1] == 0xD9,
          'opaque canvas encodes to a JPEG (SOI ... EOI)');
      final EncodeDiagnostics info = runtime.encodeDiagnostics(ImageOutput.jpeg);
      _expect(info.lossy && info.requiresOpaque && info.metadataFree && info.orientationIgnored,
          'encode diagnostics: lossy, requires opaque, metadata-free, orientation ignored');
      _expect(!runtime.encodeDiagnostics(ImageOutput.png).lossy &&
              !runtime.encodeDiagnostics(ImageOutput.png).requiresOpaque,
          'encode diagnostics: PNG is lossless and accepts any alpha');
      await s.close();

      // Crop the top-left 1x2 region out of the 2x4 canvas.
      await project.crop(x: 0, y: 0, width: 1, height: 2);
      s = await project.snapshot();
      r = await s.render();
      _expect(r.width == 1 && r.height == 2 && r.rgba.length == 8,
          'crop to (0,0) 1x2 yields a 1x2 canvas');
      await s.close();

      // Import the exported JPEG: opaque, lossy provenance, no metadata.
      final ImageProject fromJpeg = await runtime.openBytes(jpeg);
      try {
        s = await fromJpeg.snapshot();
        d = await s.diagnostics();
        _expect(d.source == ImageSource.jpeg && d.lossySource && d.opaque,
            'reopened JPEG reports JPEG source, lossy provenance and opacity');
        _expect(!d.metadataDiscarded && d.exifOrientation == 0,
            'our exported JPEG carries no metadata or EXIF orientation');
        r = await s.render();
        _expect(r.width == 2 && r.height == 4 && r.rgba[3] == 255 && r.rgba[7] == 255,
            'JPEG decodes to opaque RGBA8 with the same dimensions');
        _expect((r.rgba[0] - 255).abs() <= 15 && r.rgba[1] <= 15 && r.rgba[2] <= 15,
            'decoded JPEG is near the original red (lossy, not byte-exact)');
        await s.close();
      } finally {
        await fromJpeg.close();
      }
    } finally {
      await project.close();
    }

    // Non-opaque canvas: JPEG export is refused explicitly; alpha is never dropped.
    final ImageProject clearProject = await runtime.fromRgba((
      width: 1,
      height: 1,
      rgba: Uint8List.fromList(<int>[255, 0, 0, 0]),
    ));
    try {
      final ImageSnapshot s = await clearProject.snapshot();
      try {
        _expect(!(await s.diagnostics()).opaque, 'alpha 0 canvas is not opaque');
        try {
          await s.encode(ImageOutput.jpeg);
          throw StateError('non-opaque canvas must be refused for JPEG');
        } on ImageSdkException catch (error) {
          _expect(error.code == ImageFailure.fidelityLoss && error.detail == 'encode.jpeg.alpha_not_opaque',
              'non-opaque JPEG export fails with fidelityLoss / encode.jpeg.alpha_not_opaque');
          _expect(error.message.contains('alpha 0') && error.message.contains('never dropped'),
              'the diagnostic names the non-opaque pixel and states alpha is never dropped');
        }
        // The snapshot is still intact and PNG encoding still works.
        final Uint8List png = await s.encode(ImageOutput.png);
        _expect(png.length > 33, 'the same snapshot still encodes losslessly as PNG');
      } finally {
        await s.close();
      }
    } finally {
      await clearProject.close();
    }
    print('Lesson 6 OK: transforms are exact and undoable; JPEG is explicit about loss and opacity.');
  } finally {
    await runtime.close();
  }
}
