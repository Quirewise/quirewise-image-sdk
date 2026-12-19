// Lesson 1 - load the native library from an explicit path and verify its
// identity, ABI major, structure layout and capabilities before using it.
//
// Run: dart run lessons/01_verify_runtime.dart --lib /path/to/libquirewise_image_sdk.so
import 'dart:io';

import 'package:quirewise_image/quirewise_image.dart';

String _libraryFromArgs(List<String> args) {
  final int index = args.indexOf('--lib');
  final String? path = index >= 0 && index + 1 < args.length
      ? args[index + 1]
      : Platform.environment['QWI_LIBRARY'];
  if (path == null || path.isEmpty) {
    stderr.writeln('usage: dart run lessons/01_verify_runtime.dart --lib <native library>');
    exit(2);
  }
  return path;
}

Future<void> main(List<String> args) async {
  final QuirewiseImageRuntime runtime =
      QuirewiseImageRuntime.load(libraryPath: _libraryFromArgs(args));
  try {
    // These getters only have values because load() already verified them:
    //   qwi_abi_version() == 1, qwi_abi_library_id() == "quirewise_image_sdk",
    //   qwi_abi_check() accepted every public structure size/alignment.
    print('library path: ${runtime.libraryPath}');
    print('library id:   ${runtime.libraryId}');
    print('native ABI:   ${runtime.abiVersion}');
    print('version:      ${runtime.versionString}');
    print('sha256:       ${runtime.librarySha256}');
    print('capabilities (${runtime.capabilities.length}):');
    for (final String capability in runtime.capabilities) {
      print('  - $capability');
    }
    if (runtime.abiVersion != 1) {
      throw StateError('unexpected ABI');
    }
    if (runtime.libraryId != 'quirewise_image_sdk') {
      throw StateError('unexpected library identity');
    }
    print('Lesson 1 OK: the runtime is loaded, identity-checked and ready.');
  } finally {
    await runtime.close();
  }
}
