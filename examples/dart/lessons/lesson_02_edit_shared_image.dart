// Lesson 2 - edit a shared image: fromRgba, duplicate, grayscale, undo and
// immutable snapshots.
//
// Run: dart run lessons/02_edit_shared_image.dart --lib /path/to/libquirewise_image_sdk.so
import 'dart:io';
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';

String _libraryFromArgs(List<String> args) {
  final int index = args.indexOf('--lib');
  final String? path = index >= 0 && index + 1 < args.length
      ? args[index + 1]
      : Platform.environment['QWI_LIBRARY'];
  if (path == null || path.isEmpty) {
    stderr.writeln('usage: dart run lessons/02_edit_shared_image.dart --lib <native library>');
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
    // Start from one opaque red pixel.  fromRgba creates a 1x1 project with
    // instance "first" bound to resource "source".
    final ImageProject project = await runtime.fromRgba((
      width: 1,
      height: 1,
      rgba: Uint8List.fromList(<int>[255, 0, 0, 255]),
    ));
    try {
      final ImageSnapshot before = await project.snapshot();
      final String second = await project.duplicate('first', x: 1, y: 0);
      _expect(second == 'second', 'duplicate("first", x: 1, y: 0) returns "second"');

      final ImageSnapshot old = await project.snapshot();
      _expect(old.instances.length == 2, 'two instances');
      _expect(old.instances[0].resource == old.instances[1].resource,
          'both instances share one resource object');
      _expect(old.instances[0].resource == 'source', 'shared resource id is "source"');
      _expect((await old.render()).rgba.join(',') == '255,0,0,255,255,0,0,255',
          'old snapshot renders two red pixels before the edit');

      // Grayscale only rebinds "first"; "second" stays on "source".
      await project.apply('first', ImageOperation.grayscale);
      final ImageSnapshot edited = await project.snapshot();
      _expect(edited.instances[0].resource == 'first-gray',
          'selected instance is rebound to a new resource');
      _expect(edited.instances[1].resource == 'source',
          'the other instance keeps its binding');
      _expect(edited.instances[0].resource != edited.instances[1].resource,
          'bindings are distinct after the edit');
      _expect((await edited.render()).rgba.join(',') == '77,77,77,255,255,0,0,255',
          'left pixel is grey 77, right pixel is still red');

      // Old snapshots are immutable views of earlier states.
      _expect((await old.render()).rgba.join(',') == '255,0,0,255,255,0,0,255',
          'old snapshot is unchanged by the edit');

      // Undo restores the previous state, including the shared binding.
      await project.undo();
      final ImageSnapshot undone = await project.snapshot();
      _expect(undone.instances[0].resource == undone.instances[1].resource,
          'undo restores the shared resource');
      _expect(undone.instances[0].resource == 'source', 'undo restores "source"');
      _expect((await undone.render()).rgba.join(',') == '255,0,0,255,255,0,0,255',
          'undo restores the original pixels');
      _expect((await edited.render()).rgba.join(',') == '77,77,77,255,255,0,0,255',
          'the edited snapshot still shows the edited state after undo');

      await before.close();
      await old.close();
      await edited.close();
      await undone.close();
    } finally {
      await project.close();
    }
    print('Lesson 2 OK: sharing, selective rebinding, immutable snapshots and undo.');
  } finally {
    await runtime.close();
  }
}
