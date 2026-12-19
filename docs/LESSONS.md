# English lessons: the Quirewise Image SDK from Dart

Six short, runnable Dart programs in [`examples/dart/lessons/`](../examples/dart/lessons/)
teach the product from loading through the M3 JPEG/transform slice, plus a pure-Dart CLI editor
in [`examples/dart/bin/qwi_editor.dart`](../examples/dart/bin/qwi_editor.dart).
They are ordinary Dart (no Flutter) and talk to the real native shared library
through the `quirewise_image` FFI package — there are no mocks.

## Setup

1. Build and install the **shared** native SDK (static and shared libraries are
   built from the same sources; the Dart loader opens a shared object). See
   [BUILDING.md](BUILDING.md) and [VERIFICATION.md](VERIFICATION.md).
2. Have Dart ≥ 3.11 available (`dart --version`; tested with 3.11.5).
3. Fetch the example package once:

   ```bash
   cd examples/dart
   dart pub get
   ```

4. Give every script the native library path. Either pass `--lib <path>` or set
   `QWI_LIBRARY=<path>` in the environment; examples use the explicit path and
   never search for a default library.

   ```bash
   export QWI_LIBRARY=/abs/path/to/libquirewise_image_sdk.so
   ```

All six lessons print `PASS ...` lines and end with `Lesson N OK: ...`. They
use the public high-level API only: no pointer arithmetic, no FFI structs.

## Lesson 1 — load, verify, capabilities

```bash
dart run lessons/lesson_01_verify_runtime.dart --lib "$QWI_LIBRARY"
```

Loads the explicit shared library and prints the path, identity
(`quirewise_image_sdk`), ABI major (`1`), native release version, SHA-256 of
the loaded file and the 19 capability ids. These values exist only because
`QuirewiseImageRuntime.load` already performed the loader protocol: resolve
`qwi_abi_version` (must be 1), `qwi_abi_library_id` (must be the SDK identity),
eagerly resolve all required symbols, and pass `qwi_abi_check` with Dart's own
structure sizes. A missing path, a different library, a wrong ABI or a wrong
identity is an explicit exception, never a fallback to another file.

What to notice: the loader does not take a library *name* and does not consult
`LD_LIBRARY_PATH` or default search paths. The path is the caller's decision.

## Lesson 2 — edit a shared image and keep snapshots immutable

```bash
dart run lessons/lesson_02_edit_shared_image.dart --lib "$QWI_LIBRARY"
```

Builds a 1×1 opaque red project with `fromRgba`, duplicates `"first"` to
`(1, 0)` as `"second"` (both bound to one resource `"source"`), takes an old
snapshot, applies `ImageOperation.grayscale` to `"first"` only, takes an edited
snapshot, checks pixels, and undoes.

Expected observations (each printed as a `PASS`):

* `old` still renders `255,0,0,255, 255,0,0,255` after the edit: snapshots are
  immutable views, not live handles to the project.
* After grayscale, `"first"` binds to `"first-gray"` and `"second"` stays on
  `"source"` — only the selected instance is rebound; the other binding and
  its sharing are untouched. Pixels are `77,77,77,255` and `255,0,0,255`
  (exact integer rule `(77R + 150G + 29B + 128) >> 8`, alpha preserved).
* After `undo()`, both instances share `"source"` again and the render is red;
  the edited snapshot still shows the edited state.

## Lesson 3 — projects as QWIR text / QWB binary

```bash
dart run lessons/lesson_03_projects_and_ir.dart --lib "$QWI_LIBRARY"
```

Creates the M2 host-shaped project (a 16×16 opaque red tile duplicated to its
right; canvas 32×16, two instances sharing one resource), saves it as QWIR
text and QWB binary, inspects the text, reopens both encodings, edits after
reopen, re-saves, reopens again and verifies byte-identical re-save.

What to notice in the text: `qwir 0.1;`, `module image`, the three
`org.quirewise.image:*@1` type names, the object ids (`@canvas`, `@source`,
`@first`, `@second`), exactly **one** `block $b` for the one shared resource
object, and no `/`, `\`, `http`, `file:`, `import` or `.png` — payload bytes
are embedded in the document (hex). Reopening needs only those bytes.

Expected: both encodings reopen with ids, sharing, canvas 32×16 and red pixels
preserved; grayscale after reopen changes only `"first"`; save → open → save is
byte-identical for both encodings.

## Lesson 4 — lossless PNG output and straight alpha

```bash
dart run lessons/lesson_04_png_transparency.dart --lib "$QWI_LIBRARY"
```

Starts from a 2×2 straight-alpha raster containing `(255,0,0,0)` (non-zero RGB
under alpha 0), `(0,255,0,64)`, `(0,0,255,128)` and `(10,20,30,255)`, encodes
PNG, reopens the PNG with `openBytes`, and compares all 16 RGBA bytes.

What to notice:

* `render()` is tight RGBA8 (16 bytes for 2×2; `width*height*4`, no padding)
  and straight: alpha 0 does not erase the RGB bytes.
* The encoded PNG is 8-bit RGBA (IHDR colour type 6) and static (no `acTL`).
  Decoding it yields one flat instance and byte-identical pixels: the PNG
  output is lossless for the rendered bytes.
* This 2×2 canvas has alpha 0/64/128, so `encode(ImageOutput.jpeg)` fails with
  `ImageFailure.fidelityLoss` and detail `encode.jpeg.alpha_not_opaque` —
  alpha is never dropped or flattened and PNG is never substituted. Lesson 6
  shows successful opaque JPEG export and the full lossy-round-trip facts.

## Lesson 5 — explicit errors, limits and closed handles

```bash
dart run lessons/lesson_05_errors_and_limits.dart --lib "$QWI_LIBRARY" \
  --wrong-lib /abs/path/to/libquirewise_ir.so
```

(`--wrong-lib` is optional; without it, the wrong-library demonstration is
skipped with a printed note. A real non-SDK shared library such as the IR
library is ideal.)

What to notice:

* Missing explicit path → `QuirewiseLibraryLoadException`, code
  `ImageFailure.io`, message says no fallback is attempted. A real non-SDK
  library → `QuirewiseIncompatibleLibraryException`, code
  `ImageFailure.incompatibleLibrary`, diagnosis names the missing
  `qwi_abi_version` identity symbol.
* Native failures expose `code`, `operation` (`qwi_open_bytes`, …), `message`
  and machine `detail`: non-PNG bytes → `unsupported` / `png.signature`; empty
  undo → `state` / `undo.empty`; unknown instance → `notFound`; JPEG →
  `fidelityLoss` / `encode.jpeg.alpha_not_opaque`; an opaque 1×1 canvas
  encodes to JPEG successfully (SOI present).
* Closing a project is idempotent; using it afterwards throws
  `ImageFailure.closed`. A context with `QuirewiseImageLimits(maxDimension: 8)`
  rejects a 9×1 raster with `tooLarge` / `limit.dimension` while an 8×1 raster
  still opens — limits tighten the defaults, they do not replace them.
* `ImageFailure` has the public contract's first eleven values in the same
  order, plus `invalidArgument`, `memory`, `state`, `notFound` for native C
  statuses the contract does not name.

## Lesson 6 — M3: JPEG, transforms and explicit diagnostics

```bash
dart run lessons/lesson_06_jpeg_and_transforms.dart --lib "$QWI_LIBRARY"
```

Starts from a 2×1 opaque red `fromRgba` canvas and walks the M3 slice:

* `diagnostics()` reports `source == ImageSource.rgba8`, `opaque == true`,
  `lossySource == false`, no EXIF orientation and no discarded metadata.
* `rotate(quarterTurns: 1)` turns 2×1 into 1×2 (dimensions swap on 90° CW);
  `scale(numerator: 2, denominator: 1)` turns it into 2×4 with replicated
  opaque red pixels; `crop(x: 0, y: 0, width: 1, height: 2)` keeps the
  top-left 1×2 region. All are atomic, undoable whole-canvas edits.
* Because every rendered alpha is 255, `encode(ImageOutput.jpeg)` succeeds and
  produces a deterministic JFIF JPEG (SOI…EOI). `encodeDiagnostics(jpeg)`
  reports lossy, requires-opaque, metadata-free and orientation-ignored;
  `encodeDiagnostics(png)` reports lossless and alpha-tolerant.
* Reopening the exported JPEG through `openBytes` gives a 2×4 canvas with
  `source == ImageSource.jpeg`, `lossySource == true`, `opaque == true`, no
  EXIF orientation, no metadata-discarded flag, and pixels near red but not
  byte-exact (JPEG is lossy at Image's built-in quality).
* A separate 1×1 canvas with alpha 0 reports `opaque == false`; JPEG export is
  refused with `ImageFailure.fidelityLoss` and detail
  `encode.jpeg.alpha_not_opaque`. The message names the pixel and states alpha
  is never dropped; PNG export of the same snapshot still works.

Not shown by an in-memory lesson (covered in `jpeg_test.dart` and
`transform_test.dart`): imported JPEGs with EXIF Orientation (raw value and
presence reported, never applied), XMP/progressive fixtures, malformed/
truncated/unsupported JPEG rejections, crop clipping/sharing and empty
canvases, shared-placement rotation, rational 3/2 scaling and clamping,
extreme-ratio overflow safety, limits and IR round-trips after transforms.

## CLI editor walkthrough

From `examples/dart/` (after `dart pub get`):

```bash
# 1. Identity and capabilities
dart run bin/qwi_editor.dart --lib "$QWI_LIBRARY" capabilities

# 2. Open a project or PNG/JPEG; content is detected from the bytes (PNG
#    signature, JPEG SOI, QWIR "qwir" text, otherwise QWB binary).  Prints
#    instances and canvas size.
dart run bin/qwi_editor.dart --lib "$QWI_LIBRARY" inspect ../../tests/fixtures/host-32x16.qwir

# 3. Edit a transparent PNG: duplicate "first" to its right, grayscale only
#    "first", write the rendered PNG and a self-contained QWIR text project.
dart run bin/qwi_editor.dart --lib "$QWI_LIBRARY" \
  edit ../../tests/fixtures/transparent-2x2.png --duplicate-first --gray first \
  --out out/edited.png --ir out/edited.qwir --encoding text
#    A second "inspect out/edited.qwir" shows: first -> first-gray at (0,0),
#    second -> source at (2,0), canvas 4x2.

# 4. Run the full shared-image acceptance flow, writing the artifacts.
dart run bin/qwi_editor.dart --lib "$QWI_LIBRARY" demo --out-dir out/demo

# 5. M3: transform the opaque host IR (rotate 90 CW -> 16x32, scale 2x ->
#    32x64), write PNG + JPEG + QWIR, then inspect a JPEG fixture.
dart run bin/qwi_editor.dart --lib "$QWI_LIBRARY" \
  edit ../../tests/fixtures/host-32x16.qwir --rotate 1 --scale 2/1 \
  --out out/rotated-scaled.png --jpeg-out out/rotated-scaled.jpg \
  --ir out/rotated-scaled.qwir
dart run bin/qwi_editor.dart --lib "$QWI_LIBRARY" inspect ../../tests/fixtures/jpeg-rgb-4x3.jpg
```

`demo` writes `original-2x1.png`, `edited-2x1.png`, `edited.qwir`,
`edited.qwb`, `flat-2x1.png` and `undone-2x1.png` under the given directory and
prints `PASS` lines for the initial shared state, the selective rebind, both
IR encodings, PNG flattening, undo/sharing restoration and old-snapshot
immutability. The CLI options are listed by `dart run bin/qwi_editor.dart help`;
the full flag reference is in [examples/dart/README.md](../examples/dart/README.md).

## Where to go next

* [bindings/dart/README.md](../bindings/dart/README.md) — Dart API, loader
  rules, error mapping, tests.
* [API.md](API.md) and [QWIR.md](QWIR.md) — the native contract and project
  semantics behind the Dart values.
* [CAPABILITIES.md](CAPABILITIES.md) — exactly what is supported/rejected in
  ABI 1 and the configured limits.
* Source: the lessons are deliberately small; the public runtime is
  `bindings/dart/lib/src/runtime.dart` and the loader is
  `bindings/dart/lib/src/ffi_bindings.dart`.
