// Fallback test: an older shared library that predates the owned-raster
// symbols (for example the r1 v1 SDK a7030db) must keep the legacy copy path
// working, and submitOwned must fail cleanly with ImageFailure.unsupported.
//
// Runs only when QWI_LEGACY_LIBRARY names such a library; otherwise the group
// is skipped (the regular suite does not require an old binary).
import 'dart:io';
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';
import 'package:test/test.dart';

void main() {
  final String legacy = Platform.environment['QWI_LEGACY_LIBRARY'] ?? '';
  group(
    'owned path against a pre-owned library',
    skip: legacy.isEmpty
        ? 'set QWI_LEGACY_LIBRARY to a shared library built before the owned-raster symbols (e.g. a7030db)'
        : false,
    () {
      test('legacy copy path works and submitOwned reports unsupported',
          () async {
        final QuirewiseBrowseSession session =
            await QuirewiseBrowseSession.load(
          libraryPath: File(legacy).absolute.path,
          options: const BrowseSessionOptions(
            workers: 1,
            queueDepth: 4,
            prefetch: false,
            cacheBudget: 1 << 20,
          ),
        );
        try {
          final Uint8List bytes = File(
            'test/fixtures/view/png/rgba-pattern-9x7.png',
          ).readAsBytesSync();
          final BrowseInput input = await session.openInput(bytes);
          final BrowseView view = await session.createView(input);
          const ImageViewRequest request = ImageViewRequest(
            viewportWidth: 9,
            viewportHeight: 7,
          );
          final ImageViewResult copied = await view.render(request);
          expect(copied.width, 9);
          expect(copied.height, 7);
          final BrowseOwnedJob job = await view.submitOwned(request);
          await expectLater(
            job.result,
            throwsA(
              isA<ImageSdkException>()
                  .having((ImageSdkException e) => e.code, 'code',
                      ImageFailure.unsupported)
                  .having((ImageSdkException e) => e.detail, 'detail',
                      'view.result.owned_unavailable'),
            ),
          );
          await view.close();
          await input.close();
        } finally {
          await session.close();
        }
      });
    },
  );
}
