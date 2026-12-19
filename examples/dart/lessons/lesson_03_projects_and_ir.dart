// Lesson 3 - projects as QWIR text / QWB binary: save, reopen, preserve
// sharing and distinct bindings, and keep editing after reopen.
//
// Run: dart run lessons/03_projects_and_ir.dart --lib /path/to/libquirewise_image_sdk.so
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';

String _libraryFromArgs(List<String> args) {
  final int index = args.indexOf('--lib');
  final String? path = index >= 0 && index + 1 < args.length
      ? args[index + 1]
      : Platform.environment['QWI_LIBRARY'];
  if (path == null || path.isEmpty) {
    stderr.writeln('usage: dart run lessons/03_projects_and_ir.dart --lib <native library>');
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

Raster _redTile(int width, int height) {
  final Uint8List rgba = Uint8List(width * height * 4);
  for (int i = 0; i < width * height; i++) {
    rgba[i * 4 + 0] = 255;
    rgba[i * 4 + 1] = 0;
    rgba[i * 4 + 2] = 0;
    rgba[i * 4 + 3] = 255;
  }
  return (width: width, height: height, rgba: rgba);
}

Future<void> main(List<String> args) async {
  final QuirewiseImageRuntime runtime =
      QuirewiseImageRuntime.load(libraryPath: _libraryFromArgs(args));
  try {
    // Build the M2 host-shaped project: a 16x16 opaque red tile duplicated to
    // its right.  The canvas grows to 32x16 and both placements share "source".
    final ImageProject project = await runtime.fromRgba(_redTile(16, 16));
    try {
      await project.duplicate('first', x: 16, y: 0);
      final ImageSnapshot shared = await project.snapshot();
      final Uint8List text = await shared.saveIr(IrEncoding.text);
      final Uint8List binary = await shared.saveIr(IrEncoding.binary);

      final String qwir = utf8.decode(text);
      _expect(qwir.startsWith('qwir 0.1;'), 'text starts with the QWIR header');
      _expect(qwir.contains('module image'), 'dialect module is "image"');
      _expect(qwir.contains('org.quirewise.image:Canvas@1'), 'Canvas type is recorded');
      _expect(qwir.contains('org.quirewise.image:Rgba8Image@1'), 'Rgba8Image type is recorded');
      _expect(qwir.contains('org.quirewise.image:Placement@1'), 'Placement type is recorded');
      _expect('block \$b'.allMatches(qwir).length == 1,
          'the shared payload is embedded once as a single block');
      _expect(!qwir.contains('/') && !qwir.contains('http') && !qwir.contains('.png'),
          'text is self-contained: no paths, URLs or external references');
      print('text: ${text.length} bytes; binary: ${binary.length} bytes');

      // Reopen both encodings and check that sharing and pixels survive.
      for (final IrEncoding encoding in IrEncoding.values) {
        final Uint8List saved = encoding == IrEncoding.text ? text : binary;
        final ImageProject reopened = await runtime.openIr(saved, encoding);
        try {
          final ImageSnapshot snapshot = await reopened.snapshot();
          _expect(snapshot.instances.length == 2, '${encoding.name}: two instances');
          _expect(snapshot.instances[0].id == 'first' &&
                  snapshot.instances[1].id == 'second',
              '${encoding.name}: instance ids are preserved');
          _expect(snapshot.instances[0].resource == snapshot.instances[1].resource &&
                  snapshot.instances[0].resource == 'source',
              '${encoding.name}: the two placements still share "source"');
          final Raster raster = await snapshot.render();
          _expect(raster.width == 32 && raster.height == 16,
              '${encoding.name}: canvas is 32x16');
          bool allRed = true;
          for (int i = 0; i < 32 * 16; i++) {
            if (raster.rgba[i * 4] != 255 ||
                raster.rgba[i * 4 + 1] != 0 ||
                raster.rgba[i * 4 + 2] != 0 ||
                raster.rgba[i * 4 + 3] != 255) {
              allRed = false;
              break;
            }
          }
          _expect(allRed, '${encoding.name}: all 32x16 pixels are opaque red');

          // Continue editing after reopen: grayscale only "first"; save again.
          await reopened.apply('first', ImageOperation.grayscale);
          final ImageSnapshot edited = await reopened.snapshot();
          _expect(edited.instances[0].resource == 'first-gray' &&
                  edited.instances[1].resource == 'source',
              '${encoding.name}: edit after reopen changes only "first"');
          final Uint8List editedBytes = await edited.saveIr(encoding);
          final ImageProject again = await runtime.openIr(editedBytes, encoding);
          try {
            final ImageSnapshot againSnapshot = await again.snapshot();
            final Raster raster2 = await againSnapshot.render();
            _expect(raster2.rgba[0] == 77 && raster2.rgba[1] == 77 && raster2.rgba[2] == 77,
                '${encoding.name}: left tile is grey 77 after save/reopen');
            _expect(raster2.rgba[16 * 4] == 255 && raster2.rgba[16 * 4 + 1] == 0,
                '${encoding.name}: right tile is still red after save/reopen');
            _expect((await againSnapshot.saveIr(encoding)).join(',') ==
                    editedBytes.join(','),
                '${encoding.name}: save -> open -> save is byte-identical');
            await againSnapshot.close();
          } finally {
            await again.close();
          }
          await edited.close();
          await snapshot.close();
        } finally {
          await reopened.close();
        }
      }
      await shared.close();
    } finally {
      await project.close();
    }
    print('Lesson 3 OK: QWIR/QWB projects are self-contained and editable after reopen.');
  } finally {
    await runtime.close();
  }
}
