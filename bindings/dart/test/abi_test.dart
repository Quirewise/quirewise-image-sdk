// ABI identity, version/layout gate and capability tests against the real
// native shared library.  Wrong-library and wrong-ABI cases use the committed
// fake shared objects and a real non-SDK library; the loader must reject them
// explicitly and never fall back.
import 'dart:io';

import 'package:quirewise_image/quirewise_image.dart';
import 'package:quirewise_image/src/sha256.dart';
import 'package:test/test.dart';

import 'support.dart';

void main() {
  group('library identity and ABI gate', () {
    test('loads the real ABI 1 library and reports identity/capabilities', () async {
      final QuirewiseImageRuntime runtime = testRuntime();
      try {
        expect(runtime.abiVersion, 1);
        expect(runtime.libraryId, 'quirewise_image_sdk');
        expect(runtime.versionString, isNotEmpty);
        expect(runtime.versionString, matches(RegExp(r'^\d+\.\d+\.\d+')));
        expect(runtime.libraryPath, File(libraryPath()).absolute.path);
        expect(runtime.librarySha256, matches(RegExp(r'^[0-9a-f]{64}$')));
        expectLibraryIdentity(runtime);
        expect(runtime.isClosed, isFalse);
        expect(runtime.capabilities, expectedCapabilities);
        // Every advertised capability is a non-empty stable token: lowercase
        // ASCII letters/digits in non-empty segments separated by `.` or `_`
        // (M6-1's `thumbnail` is a single token; M7's precision id
        // `loss.decode_report` is the documented underscore case).  Leading,
        // trailing and doubled separators are not part of the syntax.
        for (final String id in runtime.capabilities) {
          expect(id, matches(RegExp(r'^[a-z0-9]+([._][a-z0-9]+)*$')));
        }
        // Features outside ABI 1 are not published.
        for (final String id in runtime.capabilities) {
          expect(id, isNot(contains('animate')));
          expect(id, isNot(contains('resize')));
          expect(id, isNot(contains('blend')));
          expect(id, isNot(contains('jpeg2000')));
        }
      } finally {
        await runtime.close();
      }
    });

    test('pure-Dart SHA-256 matches FIPS 180-4 vectors', () {
      expect(
        sha256Hex(<int>[]),
        'e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855',
      );
      expect(
        sha256Hex('abc'.codeUnits),
        'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad',
      );
      expect(
        sha256Hex('abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq'.codeUnits),
        '248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1',
      );
    });

    test('a real non-SDK library is rejected for missing identity symbols', () {
      final String path = wrongLibraryPath();
      expect(File(path).existsSync(), isTrue, reason: 'QWI_WRONG_LIBRARY must exist');
      try {
        QuirewiseImageRuntime.load(libraryPath: path);
        fail('loading a non-SDK library must fail');
      } on ImageSdkException catch (error) {
        expect(error, isA<QuirewiseIncompatibleLibraryException>());
        expect(error.code, ImageFailure.incompatibleLibrary);
        expect(error.operation, 'load');
        expect(error.message, contains(path));
        expect(error.message, contains('qwi_abi_version'));
        expect(error.message, contains('not the Quirewise Image SDK'));
      }
    });

    test('wrong ABI major is rejected explicitly (no fallback)', () {
      final String path = fakeWrongAbiPath();
      try {
        QuirewiseImageRuntime.load(libraryPath: path);
        fail('loading an ABI 99 library must fail');
      } on QuirewiseIncompatibleLibraryException catch (error) {
        expect(error.code, ImageFailure.incompatibleLibrary);
        expect(error.reportedAbi, 99);
        expect(error.expectedAbi, 1);
        expect(error.message, contains('99'));
        expect(error.message, contains('requires ABI 1'));
        expect(error.message, contains('never used as a fallback'));
      }
    });

    test('wrong library identity is rejected even when it claims ABI 1', () {
      final String path = fakeWrongIdentityPath();
      try {
        QuirewiseImageRuntime.load(libraryPath: path);
        fail('loading a wrong-identity library must fail');
      } on QuirewiseIncompatibleLibraryException catch (error) {
        expect(error.code, ImageFailure.incompatibleLibrary);
        expect(error.reportedAbi, 1);
        expect(error.expectedAbi, 1);
        expect(error.message, contains('not_quirewise_image_sdk'));
        expect(error.message, contains('quirewise_image_sdk'));
        expect(error.message, contains('wrong library'));
      }
    });

    test('a missing explicit path fails with io and never searches elsewhere', () {
      final String missing =
          '${Directory.systemTemp.path}${Platform.pathSeparator}qwi-no-such-library-'
          '${DateTime.now().microsecondsSinceEpoch}.so';
      try {
        QuirewiseImageRuntime.load(libraryPath: missing);
        fail('a missing explicit path must fail');
      } on QuirewiseLibraryLoadException catch (error) {
        expect(error.code, ImageFailure.io);
        expect(error.operation, 'load');
        expect(error.message, contains('file does not exist'));
        expect(error.message, contains('no fallback'));
      }
    });

    test('a non-library file fails to open with io', () {
      final String textFile = '${fixtureDirectory()}/host-32x16.qwir';
      try {
        QuirewiseImageRuntime.load(libraryPath: textFile);
        fail('a text file is not a loadable shared library');
      } on QuirewiseLibraryLoadException catch (error) {
        expect(error.code, ImageFailure.io);
        expect(error.message, contains('cannot load'));
      }
    });

    test('an empty path is an argument error, not a search', () {
      expect(
        () => QuirewiseImageRuntime.load(libraryPath: ''),
        throwsArgumentError,
      );
      expect(
        () => QuirewiseImageRuntime.load(libraryPath: '   '),
        throwsArgumentError,
      );
    });

    test('ImageFailure keeps the contract names plus the documented additions', () {
      expect(
        ImageFailure.values.map((ImageFailure value) => value.name).toList(),
        <String>[
          'incompatibleLibrary',
          'malformed',
          'unsupported',
          'outOfRange',
          'tooLarge',
          'cancelled',
          'closed',
          'missingDialect',
          'fidelityLoss',
          'io',
          'internal',
          'invalidArgument',
          'memory',
          'state',
          'notFound',
          'stale',
          'timeout',
        ],
      );
    });
  });
}
