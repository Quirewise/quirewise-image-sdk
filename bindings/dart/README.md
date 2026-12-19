# `quirewise_image` — Dart FFI binding for the Quirewise Image SDK

Dart 3 package (`ffi ^2.1.0`) exposing the native **Quirewise Image SDK ABI 1**
as a small value API. There is no Flutter dependency and no code generation.
Tested with Dart 3.11.5 on Linux x86_64 against the real shared native library.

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
| `ImageProject` | `snapshot() → Future<ImageSnapshot>`, `duplicate(String id, {required int x, required int y}) → Future<String>`, `apply(String id, ImageOperation)`, `undo()`, `close()` |
| `ImageSnapshot` | `instances` (`List<Instance>`), `instanceDetails` (`List<ImageInstance>`, includes `order`), `render() → Future<Raster>`, `encode(ImageOutput) → Future<Uint8List>`, `saveIr(IrEncoding) → Future<Uint8List>`, `close()` |
| `QuirewiseImageRuntime` | implements `QuirewiseImage`; `static load({required String libraryPath, QuirewiseImageLimits limits = const ...})`; getters `libraryPath`, `librarySha256`, `libraryId`, `abiVersion`, `versionString`, `isClosed`, `capabilities` |
| `ImageInstance` | `id`, `resource`, `x`, `y`, `order`; `toContractInstance()` |
| `IrEncoding` | `text`, `binary` |
| `ImageOutput` | `png`, `jpeg` (JPEG always throws `ImageFailure.unsupported`) |
| `ImageOperation` | `grayscale` |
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
`encode.jpeg.unsupported`, `undo.empty`, `instance.not_found`, …);
`operation` is the native entry point name; `message` is the native English
message. `cancelled`, `fidelityLoss` and `io` exist in the enum for contract
completeness: ABI 1 never produces `cancelled`/`fidelityLoss` from native
calls, and `io` is only used by the Dart loader for an unreadable path.

`ImageFailure` is a strict superset of the public Dart contract's enum: the
first eleven names/order match; `invalidArgument`, `memory`, `state`,
`notFound` cover native C statuses the proposal did not name.

## Scope and limitations (ABI 1, M2)

* Straight RGBA8 in memory; flat top-down tightly packed rows; alpha preserved
  verbatim; later placements overwrite earlier pixels byte-for-byte (no blend).
* Static 8-bit PNG open (colour types 0/2/3/4/6; APNG/16-bit/other rejected);
  single-instance projects from PNG; QWIR text/QWB binary projects.
* Immutable snapshots, duplicate (shared resource object, canvas grows),
  grayscale, undo, render, lossless static PNG encode; JPEG is rejected.
* Not supported: JPEG/animation/other formats, scaling/cropping/rotation/
  colour management/blending, redo, persisted undo history, cancellation,
  caller-supplied allocators, streaming. See `docs/CAPABILITIES.md`.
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
corrupt rejections; JPEG unsupported; context limits (dimension, pixels,
encoded bytes, instances, undo depth) and invalid options; structured native
error codes/details; closed runtime/project/snapshot lifetimes and idempotent
closes.

See `docs/VERIFICATION.md` for the recorded run and `docs/LESSONS.md` for a
guided tour, and `examples/dart/` for the runnable CLI editor and lessons.
