// Real-library run of the public Dart contract's verifySharedImage flow, plus
// explicit pixel/snapshot checks for the same shared-image scenario.
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';
import 'package:test/test.dart';

import 'support.dart';

void main() {
  group('shared image contract on the real SDK', () {
    late QuirewiseImageRuntime runtime;

    setUp(() {
      runtime = testRuntime();
    });

    tearDown(() async {
      await runtime.close();
    });

    test('verifySharedImage passes (fromRgba/duplicate/apply/undo/IR/PNG)', () async {
      await verifySharedImage(runtime);
      // Closing everything in the helper must leave the runtime usable for a
      // second independent run.
      await verifySharedImage(runtime);
    });

    test('instances, sharing, paint order and snapshots behave as documented', () async {
      final ImageProject project = await runtime.fromRgba((
        width: 1,
        height: 1,
        rgba: Uint8List.fromList(<int>[255, 0, 0, 255]),
      ));
      try {
        final ImageSnapshot before = await project.snapshot();
        try {
          expect(before.instances, hasLength(1));
          expect(before.instances.single.id, 'first');
          expect(before.instances.single.resource, 'source');
          expect(before.instanceDetails.single.order, 0);
          expect(before.instanceDetails.single.x, 0);
          expect(before.instanceDetails.single.y, 0);

          final String second = await project.duplicate('first', x: 1, y: 0);
          expect(second, 'second');
          final ImageSnapshot shared = await project.snapshot();
          try {
            expect(shared.instances, hasLength(2));
            expect(
              shared.instances.map((Instance i) => i.id).toList(),
              <String>['first', 'second'],
            );
            expect(shared.instances[0].resource, shared.instances[1].resource);
            expect(shared.instances[0].resource, 'source');
            expect(shared.instanceDetails[0].order, 0);
            expect(shared.instanceDetails[1].order, 1);
            expect(shared.instanceDetails[1].x, 1);
            final Raster sharedPixels = await shared.render();
            expect(sharedPixels.width, 2);
            expect(sharedPixels.height, 1);
            expect(sharedPixels.rgba.length, 8);
            expect(sharedPixels.rgba, <int>[
              255, 0, 0, 255, 255, 0, 0, 255,
            ]);

            await project.apply('first', ImageOperation.grayscale);
            final ImageSnapshot edited = await project.snapshot();
            try {
              expect(edited.instances[0].resource, 'first-gray');
              expect(edited.instances[1].resource, 'source');
              expect(edited.instances[0].resource, isNot(edited.instances[1].resource));
              final Raster editedPixels = await edited.render();
              expect(editedPixels.rgba, <int>[
                77, 77, 77, 255, 255, 0, 0, 255,
              ]);

              // The old snapshot is immutable: still the original two reds.
              final Raster oldPixels = await shared.render();
              expect(oldPixels.rgba, <int>[
                255, 0, 0, 255, 255, 0, 0, 255,
              ]);

              // A snapshot survives the project being closed, until its own close.
              await project.close();
              final Raster afterClose = await edited.render();
              expect(afterClose.rgba, <int>[
                77, 77, 77, 255, 255, 0, 0, 255,
              ]);
              expect(edited.instances, hasLength(2));
              await expectLater(
                project.snapshot(),
                throwsImageFailure(ImageFailure.closed),
              );
              await expectLater(
                project.duplicate('first', x: 0, y: 0),
                throwsImageFailure(ImageFailure.closed),
              );
              await expectLater(
                project.apply('first', ImageOperation.grayscale),
                throwsImageFailure(ImageFailure.closed),
              );
              await expectLater(project.undo(), throwsImageFailure(ImageFailure.closed));
            } finally {
              await edited.close();
            }
          } finally {
            await shared.close();
          }
        } finally {
          await before.close();
        }
      } finally {
        await project.close();
      }
    });

    test('undo restores sharing and pixels while the edited snapshot stays intact', () async {
      final ImageProject project = await runtime.fromRgba((
        width: 1,
        height: 1,
        rgba: Uint8List.fromList(<int>[255, 0, 0, 255]),
      ));
      try {
        final String second = await project.duplicate('first', x: 1, y: 0);
        expect(second, 'second');
        await project.apply('first', ImageOperation.grayscale);
        final ImageSnapshot edited = await project.snapshot();
        try {
          await project.undo();
          final ImageSnapshot undone = await project.snapshot();
          try {
            expect(undone.instances, hasLength(2));
            expect(undone.instances[0].resource, 'source');
            expect(undone.instances[1].resource, 'source');
            expect(undone.instances[0].resource, undone.instances[1].resource);
            final Raster undonePixels = await undone.render();
            expect(undonePixels.rgba, <int>[
              255, 0, 0, 255, 255, 0, 0, 255,
            ]);
            // `edited` still shows the edited state after undo.
            final Raster editedPixels = await edited.render();
            expect(editedPixels.rgba, <int>[
              77, 77, 77, 255, 255, 0, 0, 255,
            ]);
          } finally {
            await undone.close();
          }

          // A second undo returns to the single-instance initial state; a
          // third reports empty history as ImageFailure.state.
          await project.undo();
          final ImageSnapshot initial = await project.snapshot();
          try {
            expect(initial.instances, hasLength(1));
            expect(initial.instances.single.resource, 'source');
            expect((await initial.render()).rgba, <int>[255, 0, 0, 255]);
          } finally {
            await initial.close();
          }
          await expectLater(project.undo(), throwsImageFailure(ImageFailure.state));
        } finally {
          await edited.close();
        }
      } finally {
        await project.close();
      }
    });
  });
}
