// Lesson 4 - lossless static PNG output and straight (non-premultiplied)
// alpha: render -> encode(PNG) -> openBytes -> render, byte-for-byte.
//
// Run: dart run lessons/04_png_transparency.dart --lib /path/to/libquirewise_image_sdk.so
import 'dart:io';
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';

String _libraryFromArgs(List<String> args) {
  final int index = args.indexOf('--lib');
  final String? path = index >= 0 && index + 1 < args.length
      ? args[index + 1]
      : Platform.environment['QWI_LIBRARY'];
  if (path == null || path.isEmpty) {
    stderr.writeln('usage: dart run lessons/04_png_transparency.dart --lib <native library>');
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
    // A 2x2 straight-alpha sample.  Note (255, 0, 0, 0): colour is stored even
    // though alpha is zero; the SDK must neither premultiply it nor composite it.
    const List<int> source = <int>[
      255, 0, 0, 0,
      0, 255, 0, 64,
      0, 0, 255, 128,
      10, 20, 30, 255,
    ];
    final ImageProject project = await runtime.fromRgba((
      width: 2,
      height: 2,
      rgba: Uint8List.fromList(source),
    ));
    try {
      final ImageSnapshot snapshot = await project.snapshot();
      try {
        final Raster raster = await snapshot.render();
        _expect(raster.width == 2 && raster.height == 2, 'canvas is 2x2');
        _expect(raster.rgba.length == 16, 'render is tight RGBA8 (no row padding)');
        _expect(raster.rgba.join(',') == source.join(','),
            'fromRgba -> render preserves every straight RGBA byte');

        final Uint8List png = await snapshot.encode(ImageOutput.png);
        _expect(png.length > 33, 'encode produced a PNG');
        _expect(png.sublist(0, 8).join(',') == '137,80,78,71,13,10,26,10',
            'PNG signature is present');
        _expect(String.fromCharCodes(png.sublist(12, 16)) == 'IHDR', 'IHDR is first');
        _expect(png[24] == 8, 'bit depth is 8');
        _expect(png[25] == 6, 'colour type is 6 (RGBA, straight alpha)');
        print('PNG: ${png.length} bytes, 8-bit RGBA, no animation');

        // Reopen the encoded PNG: flattening keeps the exact pixels.
        final ImageProject flat = await runtime.openBytes(png);
        try {
          final ImageSnapshot flatSnapshot = await flat.snapshot();
          try {
            _expect(flatSnapshot.instances.length == 1, 'PNG open is one flat instance');
            final Raster roundTrip = await flatSnapshot.render();
            _expect(roundTrip.rgba.join(',') == source.join(','),
                'PNG encode -> openBytes -> render is byte-exact');
            print('transparent pixel A=0 stays (255,0,0,0); A=64 stays (0,255,0,64)');
          } finally {
            await flatSnapshot.close();
          }
        } finally {
          await flat.close();
        }
      } finally {
        await snapshot.close();
      }
    } finally {
      await project.close();
    }
    print('Lesson 4 OK: lossless PNG output and straight-alpha preservation.');
  } finally {
    await runtime.close();
  }
}
