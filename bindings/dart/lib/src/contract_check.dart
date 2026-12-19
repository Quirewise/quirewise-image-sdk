// Acceptance helper mirroring the public Dart contract.
//
// The function body is the proposal's verifySharedImage flow, unchanged in
// semantics: it drives a real QuirewiseImage (a QuirewiseImageRuntime loaded
// from the native library) through fromRgba -> duplicate -> snapshot -> apply
// grayscale -> old/new snapshot renders -> saveIr/openIr for both encodings
// -> encode(PNG)/openBytes -> undo -> sharing restored, with old snapshots
// still readable.  It is shipped so consumers can run the same acceptance
// sequence against the real library; it contains no mocks or probes.
import 'dart:typed_data';

import 'runtime.dart';

void _check(bool ok, String label) {
  if (!ok) {
    throw StateError(label);
  }
}

Future<void> _pixels(ImageSnapshot snap, List<int> expected) async {
  final Raster frame = await snap.render();
  _check(frame.width == 2 && frame.height == 1, 'canvas should be 2 x 1');
  _check(frame.rgba.length == expected.length, 'rows should be tightly packed');
  for (var i = 0; i < expected.length; i++) {
    _check(frame.rgba[i] == expected[i], 'channel offset $i does not match');
  }
}

/// Runs the shared-image acceptance flow from the public Dart contract against a real
/// [QuirewiseImage] runtime.  Throws [StateError] on the first mismatch.
Future<void> verifySharedImage(QuirewiseImage sdk) async {
  const List<int> red = <int>[255, 0, 0, 255];
  const List<int> gray = <int>[77, 77, 77, 255];
  const List<int> original = <int>[...red, ...red];
  const List<int> edited = <int>[...gray, ...red];
  final List<Future<void> Function()> releases = <Future<void> Function()>[];
  Future<ImageSnapshot> capture(ImageProject p) async {
    final ImageSnapshot s = await p.snapshot();
    releases.add(s.close);
    return s;
  }

  try {
    final ImageProject p = await sdk.fromRgba((
      width: 1,
      height: 1,
      rgba: Uint8List.fromList(red),
    ));
    releases.add(p.close);
    final String first = (await capture(p)).instances.single.id;
    final String second = await p.duplicate(first, x: 1, y: 0);
    final ImageSnapshot old = await capture(p);
    final List<Instance> a = old.instances;
    _check(
      a.length == 2 && first != second && a[0].resource == a[1].resource,
      'two instances should initially share one resource',
    );
    await p.apply(first, ImageOperation.grayscale);
    final ImageSnapshot next = await capture(p);
    final List<Instance> b = next.instances;
    _check(
      b.length == 2 &&
          b[0].id == first &&
          b[1].id == second &&
          b[0].resource != b[1].resource &&
          b[1].resource == a[1].resource,
      'only the selected instance resource binding should change',
    );
    await _pixels(old, original);
    await _pixels(next, edited);

    for (final IrEncoding encoding in IrEncoding.values) {
      final ImageProject restored =
          await sdk.openIr(await next.saveIr(encoding), encoding);
      releases.add(restored.close);
      final ImageSnapshot saved = await capture(restored);
      _check(
        saved.instances.length == 2 &&
            saved.instances[0].resource != saved.instances[1].resource,
        'IR reopen should keep two distinct bindings',
      );
      await _pixels(saved, edited);
    }
    final ImageProject flat =
        await sdk.openBytes(await next.encode(ImageOutput.png));
    releases.add(flat.close);
    await _pixels(await capture(flat), edited);
    await p.undo();
    final ImageSnapshot undone = await capture(p);
    _check(
      undone.instances.length == 2 &&
          undone.instances[0].resource == undone.instances[1].resource,
      'undo should restore the sharing relationship',
    );
    await _pixels(undone, original);
    await _pixels(next, edited);
  } finally {
    for (final Future<void> Function() close in releases.reversed) {
      await close();
    }
  }
}
