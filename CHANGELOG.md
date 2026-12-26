# Changelog

All notable changes to the Quirewise Image SDK product repository are
recorded here. The native ABI major and the Dart package version are versioned
separately from the Quirewise IR and Image libraries.

## 0.2.0

- Add bounded snapshot rendering and read-only indexed previews in C and Dart.
- Add native positional RGBA8 reads, cache sharing and cancellation. ABI 1
  appends status 14 for cancelled reads. The project and wire formats stay
  unchanged. Dart implementations of the runtime and snapshot interfaces
  need to implement the new preview and region methods.

### Editing and encoding

ABI major stays **1**: new symbols, one appended status, one appended buffer
format and two new structures; all 0.1.0 signatures, structure layouts and
numeric values are unchanged. The five M2 native test executables and the 32
M2 Dart tests remain in the suite (updated only where M2's "JPEG is
unsupported" expectations are intentionally superseded by M3's JPEG support).

Native library (`quirewise_image_sdk`, ABI 1, release 0.2.0, 34 exports):

* **JPEG import** via `qwi_open_bytes` (SOI content detection): decodes through
  Image's public pixels API, RGB24/GRAY8 → straight RGBA8 with A=255, 8-bit
  sample precision only; progressive accepted when Image decodes it. EXIF
  orientation is parsed and diagnosed but never applied; EXIF/XMP/ICC/COM
  metadata is discarded. Malformed/truncated headers (`jpeg.header`),
  decoder-rejected/truncated scans (`jpeg.decode`), unsupported precision
  (`jpeg.precision`), limits and empty/non-image input are explicit failures
  with no project published. Capability `open.jpeg`.
* **JPEG export** via `qwi_encode(QWI_OUTPUT_JPEG)` → `QWI_BUFFER_JPEG`:
  opaque-only; any rendered alpha != 255 returns the appended
  `QWI_E_FIDELITY = 13` (category `QWI_ERROR_FIDELITY_LOSS`, detail
  `encode.jpeg.alpha_not_opaque`, message names the first offending pixel and
  alpha) and writes nothing — alpha is never dropped, flattened or
  premultiplied. Opaque canvases encode deterministically to lossy JPEG at
  Image's built-in quality (RGB24; no quality control), with no EXIF/ICC/XMP/
  COM metadata and no orientation; output is re-checked against
  `max_encoded_bytes`. Capability `encode.jpeg`. The M2
  `encode.jpeg.unsupported` rejection is gone.
* **Whole-canvas transforms** (atomic, undoable, compose with existing edits):
  * `qwi_crop(project, x, y, width, height)` — new canvas `[x,x+w)×[y,y+h)`;
    placements wholly inside keep their resource object, wholly outside are
    dropped, straddling placements are clipped into new sub-rectangle
    resources (shared when they shared the old resource and the same
    sub-rectangle); derived ids `<old>-crop-<l>-<t>-<w>-<h>` made unique;
    uncovered pixels stay transparent; zero instances allowed and round-trips
    through IR. Errors: `crop.region`, `crop.out_of_bounds` (never clamped).
  * `qwi_rotate(project, quarter_turns)` — 90/180/270 clockwise; every RGBA
    byte moves exactly; dimensions swap for 90/270; resources keep their ids,
    so sharing and distinct bindings are preserved; other values (including 0)
    → `rotate.quarters`.
  * `qwi_scale(project, numerator, denominator)` — exact rational nearest-
    neighbour centre sampling with integer round-half-up dimensions
    (`max(1, (v*num + den/2)/den)`), origin mapping with right/down clamp only;
    resources keep ids, sharing preserved; 64-bit intermediates checked against
    `max_dimension`/`max_pixels` before allocation; zero ratio →
    `scale.ratio`, limits → `limit.dimension`/`limit.pixels`.
* **Diagnostics**: `qwi_snapshot_diagnostics` (`QwiSnapshotDiagnostics`:
  provenance `QwiSourceFormat`, lossy source, raw EXIF orientation 0..8 and
  "present, needs rotation" flag, metadata discarded, current canvas fully
  opaque) and `qwi_encode_diagnostics` (`QwiEncodeDiagnostics`: per-target
  lossy / requires opaque / metadata-free / orientation ignored). Capabilities
  `diagnostics.source`, `diagnostics.encode`.
* Capabilities table now publishes 19 ids (12 M2 + 7 M3). Exported symbols:
  34 (`qwi_crop`, `qwi_rotate`, `qwi_scale`, `qwi_snapshot_diagnostics`,
  `qwi_encode_diagnostics` appended; version-script and `.def` updated).
* JPEG/PNG coding is reached through `Quirewise::Image`'s public pixels API
  only; no new direct dependency. A JPEG-incapable Image decoder reports
  `jpeg.unsupported`; an Image encoder without JPEG reports
  `encode.unsupported`.

Tests and fixtures:

* Two new native C executables: `qwi_jpeg_test` (JPEG open/encode, opaque-only
  rejection, EXIF/XMP/progressive fixtures, malformed/truncated/unsupported
  cases, limits, determinism, metadata-free output, diagnostics, immutability)
  and `qwi_transform_test` (crop clipping/sharing/empty canvas and IR
  round-trip, 90/180/270 byte-exact rotation incl. varied alpha, integer/
  rational/gap/extreme scaling, clamp, limits, atomic failure with unchanged
  history/snapshots, closed handles, composed transforms + IR save/reopen).
  CTest count is 7/7 in static, shared and ASan/UBSan/LSan builds.
* 13 JPEG fixtures added under `tests/fixtures/` (pattern, grey, solid red,
  EXIF orientation 6/1, XMP, progressive, truncated scan/header, SOI-only,
  zero-dim, bad-precision, corrupt scan) generated by
  `tests/tools/gen_jpeg_fixtures.py` (Pillow is a development-time generator
  only and not a build/test/runtime dependency).
* External C11/C++17 consumers now also exercise diagnostics, rotate/scale and
  opaque-only JPEG export against the installed package; the shared consumer
  still links only `Quirewise::ImageSdk` and the installed shared library's
  exports are exactly the 34 `qwi_*` symbols.
* Dart package `quirewise_image` 0.2.0: new `ImageProject.crop/rotate/scale`,
  `ImageSnapshot.diagnostics()` → `SnapshotDiagnostics`, runtime
  `encodeDiagnostics(ImageOutput)` → `EncodeDiagnostics`, `ImageSource` enum;
  `ImageOutput.jpeg` documented as opaque-only. Real-library tests grew from
  32 to **56** (`jpeg_test.dart`, `transform_test.dart`; existing png/abi
  tests updated for supported JPEG and 19 capabilities).
* `examples/dart`: CLI `edit` adds `--crop x,y,w,h`, `--rotate 1|2|3`,
  `--scale num/den`, `--jpeg-out file`; `inspect`/`edit` detect JPEG by SOI
  and open via `openBytes`; new `lesson_06_jpeg_and_transforms.dart`; lesson 5
  now demonstrates opaque JPEG success and non-opaque `fidelityLoss`.

Documentation: README, API, ABI, CAPABILITIES, BUILDING, LESSONS, QWIR,
THIRD-PARTY, VERIFICATION, Dart/examples READMEs and NOTICE updated for M3
(JPEG through Image, Pillow dev-time-only, 34 exports, 19 capabilities).

Known limitations: JPEG encode uses Image's default lossy quality with no
quality/metadata/orientation options; EXIF orientation is never applied;
transforms are whole-canvas only (no per-instance transforms, flips,
arbitrary-angle rotation, interpolation filters); Linux x86_64 only was built
and tested. Quirewise IR is Apache-2.0 licensed; tagged releases still require the
reviewed Check release gate.

## 0.1.0 — M2 candidate (unreleased; historical)

Initial standalone product repository: native C11 library, Dart FFI package and
pure-Dart CLI editor.

Native library (`quirewise_image_sdk`, independent ABI major 1):

* Public header `<quirewise/image_sdk/qwi.h>` with the `qwi_` symbol prefix
  (29 exports in ABI 1) and opaque context/project/snapshot/buffer handles.
* ABI identity and gate: `qwi_abi_version()`, `qwi_abi_library_id()`,
  `qwi_version_string()` and `qwi_abi_check()` verifying library identity, ABI
  major and the size/alignment of every public structure. Wrong library, wrong
  ABI, wrong identity and layout mismatches are explicit failures; there is no
  fallback path.
* Static capability table (`qwi_capabilities()`) publishing only implemented
  and tested features.
* Context with controlled limits (dimension, pixels, instances, encoded bytes,
  undo depth) and hard ceilings; overflow-checked size arithmetic.
* Structured per-thread error record: stable `QwiStatus`, coarse
  `QwiErrorCategory`, operation name, message and stable machine `detail`
  token via `qwi_error_get()` and `qwi_error_*` readers.
* Content: `qwi_from_rgba` (tight straight RGBA8), `qwi_open_bytes` (static
  8-bit PNG through Image's pixels API; colour types 0/2/3/4/6), `qwi_open_ir`
  (QWIR text and QWB binary using the `org.quirewise.image` v1 dialect).
  APNG/`acTL`, multi-frame, 16-bit and other non-8-bit PNG, non-PNG and
  corrupt/truncated inputs are rejected explicitly.
* Immutable snapshots (`qwi_snapshot`, `qwi_list_instances`,
  `qwi_snapshot_release`) with sharing by resource-object identity.
* Editing: `qwi_duplicate` (same resource object, canvas grows, ascending unique
  order), `qwi_apply(grayscale)` (exact integer `(77R+150G+29B+128) >> 8`,
  alpha preserved, only the selected instance rebound) and `qwi_undo`
  (restores bindings/sharing; no redo).
* Outputs: `qwi_render` (tight straight top-down RGBA8), `qwi_encode` (static
  8-bit RGBA PNG, lossless; JPEG explicitly unsupported), `qwi_save_ir`
  (self-contained QWIR text / QWB binary; sharing and ids preserved;
  save→open→save byte-identical) and `qwi_buffer_data`/`info`/`release`.
* Handle lifetime safety: project/snapshot/buffer tombstones report
  `QWI_E_CLOSED` for double release/use-after-release/wrong-kind handles;
  `NULL` and repeated releases are safe; failures clear outputs; a snapshot
  survives project release; context release frees any live handles.
* CMake static/shared builds (shared `SOVERSION 1`, explicit export map/.def
  limiting exports to `qwi_*`, `DT_RPATH` including `$ORIGIN`), install/export
  package `QuirewiseImageSdk` (`Quirewise::ImageSdk`) and an external C/C++
  consumer.
* Dependencies limited to the Image package (`Quirewise::Image` +
  `Quirewise::ImageIr`), Pixel and IR; PNG transitively through Image; no PDF,
  PDF SDK or CLI code linked or called.

Tests and fixtures:

* Five native C test executables (ABI, lifecycle/failure, PNG, edit,
  IR/QWIR/QWB) plus committed fixtures generated by stdlib-only Python and the
  IR-based host-QWB helper; external C11/C++17 consumers; ASan/UBSan/LSan run.
* Dart package `quirewise_image` (bindings/dart) with real FFI dynamic-library
  loading from an explicit path, ABI/layout gates, wrong-library/wrong-ABI/
  wrong-identity rejection, high-level value API, and real-library tests:
  `verifySharedImage`, I01 host text/binary fixture equivalence, I03
  save/reopen with continued editing, PNG transparency/rejections, limits and
  closed handles.
* Pure-Dart CLI editor `examples/dart/bin/qwi_editor.dart` (capabilities,
  inspect, edit, demo) and five runnable lessons with English guide.

Documentation: English README, API reference, ABI, capabilities, QWIR format,
build/install/test instructions, lessons, third-party/license facts and
verification record.

Known limitations: Linux x86_64 verified only (Windows/other targets not
built or tested); no JPEG, animation, scaling, cropping, colour management,
cancellation, custom allocators or worker-isolate execution in ABI 1.
Historical 0.1.0 note: Quirewise IR was not yet licensed when this candidate
was written; it is now Apache-2.0 licensed as of the 0.2.0 candidate.
