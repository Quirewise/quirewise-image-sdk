# `quirewise_image` — Dart FFI binding for the Quirewise Image SDK

Dart 3 package (`ffi ^2.1.0`) exposing the native **Quirewise Image SDK ABI 1**
as a small value API. Version **0.2.0** adds the M3 slice (JPEG import/export
with the opaque-only rule, crop/rotate/scale transforms, and provenance/loss/
metadata/orientation/opacity diagnostics) on the same native ABI major 1.
There is no Flutter dependency and no code generation. Tested with Dart 3.11.5
on Linux x86_64 against the real shared native library (56 tests).

The binding owns native handle bookkeeping, ABI/layout validation, error
translation and buffer copying; callers work with Dart `String`, records,
`Uint8List` and enums only. No native pointer is exposed.

## Install / load

For local development use a path dependency:

```yaml
dependencies:
  quirewise_image:
    path: /abs/path/to/products/quirewise-image-sdk/bindings/dart
```

Load a native shared library from an **explicit path**:

```dart
import 'dart:typed_data';
import 'package:quirewise_image/quirewise_image.dart';

final runtime = QuirewiseImageRuntime.load(
  libraryPath: '/abs/path/to/libquirewise_image_sdk.so',   // or quirewise_image_sdk.dll
  // limits: const QuirewiseImageLimits(maxDimension: 4096, maxInstances: 16, ...),
);
try {
  final project = await runtime.fromRgba((
    width: 1, height: 1, rgba: Uint8List.fromList([255, 0, 0, 255]),
  ));
  try {
    await project.duplicate('first', x: 1, y: 0);
    await project.apply('first', ImageOperation.grayscale);
    final snapshot = await project.snapshot();
    try {
      print(snapshot.instances);            // contract record list
      print(snapshot.instanceDetails);      // also exposes paint order
      final png = await snapshot.encode(ImageOutput.png);
      final qwir = await snapshot.saveIr(IrEncoding.text);  // self-contained text
      final qwb = await snapshot.saveIr(IrEncoding.binary);
    } finally {
      await snapshot.close();
    }
    await project.undo();
  } finally {
    await project.close();
  }
} finally {
  await runtime.close();
}
```

`load()` never falls back: no environment variable, default library name,
search path or other located copy. It resolves only `qwi_abi_version` first
(missing → not the SDK; value != 1 → incompatible), then `qwi_abi_library_id`
(must be `quirewise_image_sdk`), eagerly resolves every ABI 1 symbol, checks
its own structure sizes against the 64-bit layout, and calls `qwi_abi_check()`.
Failures throw `QuirewiseLibraryLoadException` (code `ImageFailure.io`) for an
unreadable path or `QuirewiseIncompatibleLibraryException` (code
`ImageFailure.incompatibleLibrary`, with `reportedAbi`/`expectedAbi` where
known) for identity/ABI/symbol/layout rejection. `librarySha256` reports the
SHA-256 of the loaded file (computed in pure Dart) so callers can pin it.

`bindings/dart` targets 64-bit targets only; a host whose Dart structure sizes
differ from the 64-bit ABI is rejected before `qwi_abi_check`.

## API summary

Exported from `package:quirewise_image/quirewise_image.dart`:

| Type | Shape |
|---|---|
| `QuirewiseImage` | `openBytes(Uint8List) → Future<ImageProject>`, `fromRgba(Raster) → Future<ImageProject>`, `openIr(Uint8List, IrEncoding) → Future<ImageProject>`, `close()` |
| `ImageProject` | `snapshot() → Future<ImageSnapshot>`, `duplicate(String id, {required int x, required int y}) → Future<String>`, `apply(String id, ImageOperation)`, `undo()`, `close()`; M3: `crop({required int x, required int y, required int width, required int height})`, `rotate({required int quarterTurns})`, `scale({required int numerator, required int denominator})` — all `Future<void>`, atomic, undoable |
| `ImageSnapshot` | `instances` (`List<Instance>`), `instanceDetails` (`List<ImageInstance>`, includes `order`), `render() → Future<Raster>`, `encode(ImageOutput) → Future<Uint8List>`, `saveIr(IrEncoding) → Future<Uint8List>`, `close()`; M3: `diagnostics() → Future<SnapshotDiagnostics>` |
| `QuirewiseImageRuntime` | implements `QuirewiseImage`; `static load({required String libraryPath, QuirewiseImageLimits limits = const ...})`; getters `libraryPath`, `librarySha256`, `libraryId`, `abiVersion`, `versionString`, `isClosed`, `capabilities`; M3: `encodeDiagnostics(ImageOutput target) → EncodeDiagnostics` (stateless) |
| `ImageInstance` | `id`, `resource`, `x`, `y`, `order`; `toContractInstance()` |
| `IrEncoding` | `text`, `binary` |
| `ImageOutput` | `png` (lossless, any alpha), `jpeg` (lossy; opaque-only: requires every rendered alpha == 255, otherwise a native `ImageSdkException` with `code == ImageFailure.fidelityLoss`, `detail == 'encode.jpeg.alpha_not_opaque'`; nothing written, no flatten/drop/premultiply) |
| `ImageOperation` | `grayscale` |
| `ImageSource` | M3: `rgba8`, `png`, `jpeg`, `irText`, `irBinary` — provenance reported by `SnapshotDiagnostics.source` |
| `SnapshotDiagnostics` | M3: `source`, `lossySource`, `metadataDiscarded`, `exifOrientationPresent`, `exifOrientation` (raw 0..8, never applied), `opaque` (current canvas every alpha == 255; JPEG-export precondition) |
| `EncodeDiagnostics` | M3: `target`, `lossy`, `requiresOpaque`, `metadataFree`, `orientationIgnored` — per-target facts for `encode()` |
| `QuirewiseImageLimits` | `maxDimension`, `maxInstances`, `maxPixels`, `maxEncodedBytes`, `maxUndoDepth`; zero = default; explicit NULL/hard values documented in `docs/CAPABILITIES.md` |
| `ImageFailure` | enum: `incompatibleLibrary`, `malformed`, `unsupported`, `outOfRange`, `tooLarge`, `cancelled`, `closed`, `missingDialect`, `fidelityLoss`, `io`, `internal`, then `invalidArgument`, `memory`, `state`, `notFound` |
| `ImageSdkException` / `ImageSdkError` | `code`, `operation`, `message`, `detail`; `ImageSdkError` adds `status` and `statusName` |
| `QuirewiseLibraryLoadException`, `QuirewiseIncompatibleLibraryException` | loader failures (`ImageFailure.io` / `incompatibleLibrary`); the latter has `reportedAbi` and `expectedAbi` |
| `verifySharedImage(QuirewiseImage sdk)` | The public Dart contract's acceptance flow, runnable against any runtime; throws `StateError` on a mismatch |

Convenience typedefs: `Instance = ({String id, String resource, int x, int y})`,
`Raster = ({int width, int height, Uint8List rgba})` — exactly the shapes in
the public contract. `ImageSnapshot.instances` returns those records; the
extra `instanceDetails` returns `ImageInstance` objects with `order`.

The concrete runtime tracks its open projects/snapshots: `runtime.close()` is
idempotent and closes them (then releases the native context). `project.close()`
and `snapshot.close()` are idempotent; a snapshot stays readable after its
project closes, until its own `close()` or the runtime's. Any operation on a
closed wrapper throws `ImageSdkException` with `code == ImageFailure.closed`;
a project that was never closed is released by runtime close. Native tombstones
back this up at the C layer.

### Error mapping

`ImageSdkException.code` is derived from the native error category:
`incompatibleLibrary` (ABI/identity), `malformed`, `unsupported`,
`outOfRange`, `tooLarge`, `closed`, `missingDialect`, `internal`,
`invalidArgument`, `memory`, `state`, `notFound`. `detail` carries the stable
native token (`png.bit_depth`, `ir.unknown_type`, `limit.dimension`,
`encode.jpeg.alpha_not_opaque`, `jpeg.header`, `crop.out_of_bounds`,
`rotate.quarters`, `scale.ratio`, `undo.empty`, `instance.not_found`, …);
`operation` is the native entry point name; `message` is the native English
message. Since 0.2.0 `fidelityLoss` is produced from native
`QWI_E_FIDELITY` (category `fidelity_loss`) for JPEG export of non-opaque
canvases. Native preview reads can report cancellation or short reads.
Dart preview calls run on the calling isolate. See [preview access](../../docs/PREVIEW.md)
for the Dart region and frame selection APIs.

`ImageFailure` is a strict superset of the public Dart contract's enum: the
first eleven names/order match; `invalidArgument`, `memory`, `state`,
`notFound` cover native C statuses the proposal did not name.

## Scope and limitations (ABI 1, package 0.2.0 / M3 slice)

* Straight RGBA8 in memory; flat top-down tightly packed rows; alpha preserved
  verbatim; later placements overwrite earlier pixels byte-for-byte (no blend).
* Static 8-bit PNG open (colour types 0/2/3/4/6; APNG/16-bit/other rejected);
  JPEG open (opaque RGB/grey → straight RGBA8 with A=255; 8-bit precision;
  EXIF orientation parsed for diagnostics but **never applied**; metadata
  discarded; malformed/truncated/unsupported variants rejected); single-
  instance projects from PNG/JPEG; QWIR text/QWB binary projects.
* Immutable snapshots, duplicate (shared resource object, canvas grows),
  grayscale, undo, render, lossless static PNG encode.
* JPEG export through Image's default lossy encoder (no quality control), only
  when every rendered alpha == 255; otherwise `fidelityLoss` and no output.
  No EXIF/ICC/XMP/COM metadata or orientation is written.
* Whole-canvas transforms: `crop` (placements kept/dropped/clipped to new
  sub-rectangle resources; shared identical clips stay shared; empty canvases
  valid), `rotate` (90/180/270 CW, byte-exact RGBA movement, resource ids and
  sharing kept), `scale` (exact rational nearest-neighbour centre sampling,
  round-half-up dimensions ≥1, placement origin clamped right/down only,
  sharing kept; limits checked before allocation; 64-bit-exact extreme
  ratios). Illegal arguments fail with `outOfRange` (`crop.region`,
  `crop.out_of_bounds`, `rotate.quarters`, `scale.ratio`) or `tooLarge`
  (`limit.dimension`, `limit.pixels`); failures never mutate the project,
  undo history or snapshots.
* `SnapshotDiagnostics` reports provenance, lossy source, raw EXIF
  orientation/present flag, metadata discard and current-canvas opacity.
  `EncodeDiagnostics` reports per-target lossy/opaque/metadata/orientation
  policy. Provenance is not serialised into IR: reopening reports `irText`/
  `irBinary` and no lossy-source flag.
* Not supported: non-opaque JPEG export, JPEG quality/metadata/orientation
  control, EXIF orientation application, JPEG precision other than 8-bit,
  per-instance transforms, flipping, arbitrary-angle rotation, interpolation
  filters/blending, colour management, animation editing, redo,
  persisted undo history, cancellation, caller-supplied allocators,
  streaming. See `docs/CAPABILITIES.md`.
* Methods are `Future`-returning for an async-ready API, but native calls run
  synchronously on the calling isolate in ABI 1 (no worker-isolate offload, no
  cancellation). Do not call the same runtime concurrently from multiple
  isolates; a native context is single-threaded.
* Inputs are copied before the call returns; outputs are Dart-owned
  `Uint8List` copies and native buffers are released immediately. No native
  pointer escapes.
* Loader/runtime never perform file I/O; callers read/write bytes themselves.

## Tests

`test/` contains real-library tests; nothing is simulated or skipped. They
require the environment described in `docs/BUILDING.md` (`QWI_LIBRARY`,
`QWI_WRONG_LIBRARY`, `QWI_FAKE_WRONG_ABI`, `QWI_FAKE_WRONG_IDENTITY`; optional
`QWI_EXPECT_SHA256`, `QWI_FIXTURE_DIR`). Run via:

```bash
QWI_LIBRARY=... QWI_WRONG_LIBRARY=... \
QWI_FAKE_WRONG_ABI=... QWI_FAKE_WRONG_IDENTITY=... \
  bash ../../tests/scripts/run_dart_tests.sh
```

or manually: `dart pub get`, `dart analyze`, `dart test -r expanded`.

Coverage: ABI identity/SHA/layout/capabilities; wrong library, wrong ABI,
wrong identity, missing file, non-library file, empty path, and no fallback
(the two fake shared objects are built under `<native-build>/test-fakes/` and
export only the identity probes; the wrong-library test uses a real non-SDK
library such as `libquirewise_ir.so`); `verifySharedImage` from the public
contract, twice on one runtime; old/new snapshot immutability and paint order;
I01 host text+binary fixture equivalence with SDK creation; I03 save/reopen in
both encodings with sharing, distinct bindings and continued edits;
deterministic save→open→save; PNG transparency 2×2 exactness, lossless
round-trip, colour types 0/2/3+TRNS/4/6, APNG/16-bit/1-bit/non-PNG/truncated/
corrupt rejections; non-opaque JPEG export refusing with `fidelityLoss`;
context limits (dimension, pixels, encoded bytes, instances, undo depth) and
invalid options; structured native error codes/details; closed
runtime/project/snapshot lifetimes and idempotent closes.

M3 additions (24 new tests, 56 total): `jpeg_test.dart` covers baseline, grey,
EXIF orientation 6/1, XMP and progressive JPEG import (opaque RGBA8 pixels,
orientation never applied, metadata/orientation/opacity diagnostics),
truncated/corrupt/unsupported/bad-precision/limit rejections leaving existing
projects untouched, deterministic metadata-free JPEG export of opaque RGBA,
PNG and IR canvases with lossy reopen, non-opaque `fidelityLoss` (transparent
PNG, alpha 254 at (1,0), alpha 0) without mutating snapshots, JPEG encode
`maxEncodedBytes`, `encodeDiagnostics` policy, and snapshot diagnostics
provenance across rgba8/PNG/IR plus lifecycle. `transform_test.dart` covers
crop clipping/identical-clip sharing/empty canvases (transparent, JPEG
refused, IR round-trip), 90/180/270 rotation with varied alpha and shared
placements, 2×/1÷2/1÷4 and rational 3/2 scaling with centre sampling and
overflow clamp, preservation of sharing and distinct bindings, gaps, extreme
ratios (`1/UINT32_MAX`, `UINT32_MAX/UINT32_MAX`, `UINT32_MAX/1`),
`maxDimension`/`maxPixels` limits, the invalid-argument matrix with unchanged
project/history/snapshots, closed handles, composed transforms + deterministic
IR re-save, and JPEG provenance surviving transforms.

See `docs/VERIFICATION.md` for the recorded run and `docs/LESSONS.md` for a
guided tour, and `examples/dart/` for the runnable CLI editor and lessons.
