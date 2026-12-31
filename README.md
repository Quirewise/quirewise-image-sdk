# Quirewise Image SDK

Standalone image product for Quirewise: a native **C11 library** (independent
**ABI major 1**) and a **Dart FFI** package with a high-level value API and a
pure-Dart command-line editor. It implements the M2 minimal closed loop
(straight RGBA8 in memory, static 8-bit PNG open, self-contained QWIR text /
QWB binary projects, immutable snapshots, duplicate, grayscale, undo, render
and lossless PNG encode) plus the **M3 slice** on the same ABI major: JPEG
import/export (explicit opaque-only rule), right-angle rotation, cropping,
rational nearest-neighbour scaling, and loss/metadata/orientation/opacity
diagnostics.

Version **0.5.0** is the current additive release on ABI 1. It adds native
16-bit precision raster and edit APIs, PNG metadata/colour and APNG write,
arbitrary-angle rotation, Image-owned project state, and zero-copy owned job
results. The native library and Dart binding expose 116 symbols and 52
capability IDs.

Version **0.4.0** added positional file reads, indexed PNG browsing, streaming
regions, session memory budgets and cancellation.

The additive precision surface (`qwi_precision.h`, 20 exports, 7 capability IDs)
adds a native 16-bit raster (`qwi_pixels16_*`), a lossless 16-bit edit session
(`qwi_pixels16_edit_*`), an explicit legacy-decode loss report
(`qwi_decode_loss`), PNG metadata/colour read-remove-embed (`qwi_metadata_*`)
and APNG write (`qwi_apng_encode`) for 8-bit and 16-bit animations. See
[docs/PRECISION.md](docs/PRECISION.md).

See [the changelog](CHANGELOG.md) for format limits and fallback behavior.
The public dependency commits used for the 0.5.0 release are recorded in
[native/sources.lock.json](native/sources.lock.json).

Version **0.3.0** was the **M6 read-only browse** release on ABI 1: source
probing and frame facts, thumbnails, viewport rendering with estimate and
budget, an asynchronous executor (jobs, cancel, generation/stale, prefetch),
an output-tile cache, accounting, context shutdown, and a host-clocked
animation timeline.  It keeps the earlier slices: **0.2.0** added indexed
previews and shared frame caching, **M3** JPEG import/export and transforms,
**M2** the editing closed loop.

Licensed Apache-2.0 (see [LICENSE](LICENSE) and [NOTICE](NOTICE)).

| Artifact | Where |
|---|---|
| Native C11 library, `qwi_*` ABI 1 | [`native/`](native/) |
| Public C header | [`native/include/quirewise/image_sdk/qwi.h`](native/include/quirewise/image_sdk/qwi.h) |
| Dart FFI package `quirewise_image` | [`bindings/dart/`](bindings/dart/) |
| Pure-Dart CLI editor + runnable lessons | [`examples/dart/`](examples/dart/) |
| Native C example | [`examples/c/qwi_consumer.c`](examples/c/qwi_consumer.c) |
| C tests, fixtures, external C/C++ consumer, scripts | [`tests/`](tests/) |
| English documentation | [`docs/`](docs/) |

## Capabilities (ABI 1, including preview support)

Only features that are implemented **and exercised by the test suite** are
published by `qwi_capabilities()` or listed here. The full matrix, limits and
out-of-scope list are in [docs/CAPABILITIES.md](docs/CAPABILITIES.md).

| Capability id | Supported in ABI 1 |
|---|---|
| `open.rgba8` | `qwi_from_rgba`: tightly packed, top-down, straight RGBA8 input (alpha copied verbatim, never premultiplied) |
| `open.png.static8` | One static 8-bit PNG, colour types 0/2/3/4/6, expanded to straight RGBA8; APNG/`acTL`/multi-frame, 16-bit and other bit depths, and non-PNG/non-JPEG input are rejected |
| `open.ir.text`, `open.ir.binary` | QWIR text / QWB binary projects using the `org.quirewise.image` v1 dialect |
| `snapshot.immutable` | Snapshots are immutable views; later edits/undo/project close never change them |
| `edit.duplicate` | Duplicate a placement bound to the **same** resource object; canvas grows right/down when needed |
| `edit.grayscale` | Exact integer luma `(77R + 150G + 29B + 128) >> 8`, alpha preserved, only the selected instance rebound |
| `edit.undo` | Restore the previous state, including resource bindings and sharing |
| `render.rgba8` | Tight, top-down, straight RGBA8 with no row padding; later placements overwrite earlier pixels byte-for-byte; uncovered pixels are `(0,0,0,0)` |
| `encode.png` | Static 8-bit RGBA PNG, lossless (decoding it yields the identical rendered bytes) |
| `save.ir.text`, `save.ir.binary` | Self-contained QWIR text / QWB binary preserving instance ids, resource ids, sharing, distinct bindings, coordinates, order and pixels |
| `open.jpeg` | JPEG import through Image's pixels API: RGB24/grey → opaque straight RGBA8 (A=255); **EXIF orientation is never applied** and metadata is discarded; 8-bit precision; malformed/truncated/unsupported JPEGs rejected |
| `encode.jpeg` | Lossy JPEG export (Image's built-in quality, no quality control): allowed only when every rendered pixel has alpha 255; any alpha != 255 fails with `QWI_E_FIDELITY` (`fidelity_loss`, detail `encode.jpeg.alpha_not_opaque`) and nothing is written; no alpha drop/flatten/premultiply, no metadata or EXIF orientation written; deterministic for one snapshot |
| `edit.crop` | Whole-canvas integer crop: inside placements kept (same resource), outside dropped, straddling placements clipped into new sub-rectangle resources (identical clips share one new resource); derived ids; empty canvases allowed; `crop.region` / `crop.out_of_bounds`, never clamped |
| `edit.rotate` | Whole-canvas clockwise rotation by 90/180/270 (1–3 quarter-turns): dimensions swap for 90/270, every RGBA byte moves exactly, resources keep ids so sharing/distinct bindings persist; other values → `rotate.quarters` |
| `edit.scale` | Whole-canvas rational scale `num/den` with exact nearest-neighbour centre sampling and round-half-up dimensions (≥1), placement origins mapped and clamped right/down only; zero ratio → `scale.ratio`; derived limits → `limit.dimension` / `limit.pixels` before allocation; resources keep ids/sharing |
| `diagnostics.source` | `qwi_snapshot_diagnostics`: provenance (`rgba8`/`png`/`jpeg`/`ir_text`/`ir_binary`), lossy source, raw EXIF orientation + present flag (never applied), metadata discarded, current canvas fully opaque |
| `render.region` | Read a rectangular snapshot region in C or Dart |
| `preview.indexed` | Select a frame, page or layer and reuse decoded pixels within a byte budget |
| `preview.rows` | Supply raw RGBA8 row spans through a positional C callback |
| `diagnostics.encode` | `qwi_encode_diagnostics`: per target lossy / requires opaque / metadata-free / orientation ignored |
| `probe.info`, `probe.locatable` | `qwi_probe_bytes` / `qwi_probe_readat`: parse-only classification (format, frame/page/layer counts, dimensions, alpha, orientation, limitations); never decodes pixels |
| `thumbnail` | `qwi_source_thumbnail`: choose a frame/page/cover and fit a box with NEAREST; exact-alpha requests refuse flattened inputs |
| `orientation.apply` | `QWI_ORIENTATION_APPLY` / `STORED`; `orientation_applied` reports whether a transform actually ran |
| `format.capabilities` | `qwi_format_capabilities`: static per-format record (flags, operations, limitations, colour policy, frame facts) |
| `view`, `view.scale`, `view.estimate`, `view.orientation`, `budget.set` | `QwiView`: viewport tile render with the frozen nearest mapping, rational scale, tile/origin, estimate and context budget caps (POST_CROP output only; no native region decode) |
| `executor`, `job.cancel`, `job.generation`, `prefetch` | `qwi_executor_*` / `qwi_job_*`: worker-pool jobs (poll/wait/result/drain), cancel from any thread, per-view uint64 generation with `QWI_E_STALE` (15), lowest-priority prefetch (off by default) cancelled eagerly by a current request |
| `cache` | bounded LRU cache of rendered output tiles keyed by content tag, revision, frame, orientation, colour, scale, viewport/tile and origins; stats, clear, set_budget, invalidate_source, invalidate_generation; reader-backed sources and decoded rasters are not cached |
| `accounting` | `qwi_context_accounting`: live/peak bytes for source, decoded, working, cache, output and job metadata plus cache/decode/copy counters; codec scratch is not observable (SCRATCH_UNKNOWN, UINT64_MAX) |
| `context.shutdown` | `qwi_context_shutdown`: refuses all new work (`QWI_E_CLOSED`), cancels and drains queued+running jobs up to a timeout, repeatable; queries, stats and releases still work |
| `timeline` | host-clocked animation timeline for APNG/GIF/animated WebP: per-frame delays/starts, loops (infinite / N iterations / one play), `local_ms` (iteration-local) + `frame_local_ms`, `seek_index`; static/TIFF -> `timeline.not_animated` |


Use [read-only previews](docs/PREVIEW.md) for indexed reads. The editing
entry points retain their original input and fidelity rules.

For large images, use `qwi_source_open_path` or `qwi_source_open_readat` and
inspect `qwi_view_path` before rendering. Supported layouts use streaming
regions. Other layouts may decode a full frame within the session budget.
Reader-backed views use a bounded output cache by default. The default
session budget is 256 MiB. ICC and gamma conversion are unavailable.
See [the ABI guide](docs/ABI.md) for compatibility and [the verification
record](docs/VERIFICATION.md) for tested configurations.

The editor excludes JPEG export of non-opaque canvases, JPEG precision other than
8-bit, PNG animation / multi-frame decode, 16-bit or other non-8-bit PNG,
per-instance transforms, flipping, arbitrary-angle rotation, resampling
filters/anti-aliasing, blending, colour management or metadata preservation,
edit cancellation, caller-supplied allocators and a worker-isolate execution
policy. See [docs/CAPABILITIES.md](docs/CAPABILITIES.md).

## Dependency boundary

The native library links only the **Image package** (`Quirewise::Image` and
its optional dialect target `Quirewise::ImageIr`), **Pixel** (`Quirewise::Pixel`)
and **IR** (`Quirewise::Ir`). PNG **and JPEG** coding is reached through
`Quirewise::Image`'s public pixels API (and therefore transitively through
Image's PNG/JPEG dependencies; the SDK adds no direct dependency for M3).
**No PDF, PDF SDK or CLI target is linked or called**, and
no private Image/IR header is included. The exported shared library's
`DT_NEEDED` list is `libquirewise_image.so`, `libquirewise_image_ir.so`,
`libquirewise_ir.so`, `libc`, `ld-linux` (Pixel is in the direct link set but
has no referenced symbols in ABI 1 and is dropped by `--as-needed`; grayscale
uses the same documented integer rule directly). See
[docs/THIRD-PARTY.md](docs/THIRD-PARTY.md).

The SDK's own IR serialization uses the public
`qwir_image_register_dialect()` entry from the optional
`Quirewise::ImageIr` target. That target is part of the Image package and
requires Image to be built with `-DQUIREWISE_IMAGE_BUILD_IR_DIALECT=ON`; a
baseline Image install that predates it is not sufficient. The native CMake
configure fails with an explicit message naming the missing
`Quirewise::ImageIr` target.

## Build, test and install (native C11)

Prerequisites: CMake ≥ 3.21, a C11/C++17 compiler, and installed CMake packages
on `CMAKE_PREFIX_PATH`:

* **QuirewiseImage** — current `libraries/quirewise-image` built with
  `-DQUIREWISE_IMAGE_BUILD_IR_DIALECT=ON`, exporting `Quirewise::Image`,
  `Quirewise::ImageIr` and `include/quirewise/image/image_ir.h`;
* **QuirewiseIr** — `libraries/quirewise-ir` with the text and binary codecs;
* **QuirewisePixel** and the transitive packages Image needs (Core, Types,
  Png, and so on) in the same static/shared flavour as Image.

Static build:

```bash
cmake -S . -B build/linux-static -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DQUIREWISE_IMAGE_SDK_BUILD_SHARED=OFF \
  -DCMAKE_PREFIX_PATH="<image-ir-prefix>;<ir-prefix>;<baseline-image-deps-prefix>"
cmake --build build/linux-static --parallel
ctest --test-dir build/linux-static --output-on-failure
cmake --install build/linux-static --prefix <install-prefix>
```

Shared build:

```bash
cmake -S . -B build/linux-shared -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX="<install-prefix>" \
  -DQUIREWISE_IMAGE_SDK_BUILD_SHARED=ON \
  -DCMAKE_PREFIX_PATH="<image-ir-shared-prefix>;<ir-shared-prefix>;<baseline-image-deps-shared-prefix>"
cmake --build build/linux-shared --parallel
ctest --test-dir build/linux-shared --output-on-failure
cmake --install build/linux-shared
```

Both variants install the header, the library, and the CMake package
`QuirewiseImageSdk` (`find_package(QuirewiseImageSdk CONFIG REQUIRED)`,
target `Quirewise::ImageSdk`). Linux shared builds search `$ORIGIN` and
relative paths to the imported Quirewise libraries. Set `CMAKE_INSTALL_PREFIX`
at configure time. Move the entire installation together or place the
dependencies beside the SDK to keep `dlopen` working without `LD_LIBRARY_PATH`.
Detailed instructions, the external consumer, sanitizer runs and
Dart test setup are in [docs/BUILDING.md](docs/BUILDING.md).

## C API at a glance

The public header is [`native/include/quirewise/image_sdk/qwi.h`](native/include/quirewise/image_sdk/qwi.h);
the complete reference is [docs/API.md](docs/API.md). All public symbols use
the `qwi_` prefix (116 exports in 0.5.0; ABI major 1). There is no global state other than a
per-thread error record; every handle belongs to one context.

Project/edit state (canvas, resources, placements, paint order, shared
resource references, snapshots, undo and atomic commit) is owned by
`Quirewise::Image` (`quirewise/image/edit.h`); the SDK's project and snapshot
handles hold Image handles and delegate edits, rendering, encoding and IR
save/load to that state.  The public `qwi_*` contract is unchanged.
Arbitrary-angle rotation is available through `qwi_rotate_angle()`; the old
`qwi_rotate()` remains exactly 1/2/3 quarter turns.
The Dart binding exposes the same entry as
`ImageProject.rotateAngle(angleDegrees:, sampleMode:)`.

```c
#include <quirewise/image_sdk/qwi.h>

QwiAbiCheck check = QWI_ABI_CHECK_INIT;
QwiAbiInfo abi;
QwiContext *ctx = NULL;
QwiProject *project = NULL;
QwiSnapshot *snapshot = NULL;
QwiBuffer *png = NULL;
QwiBuffer *text = NULL;
QwiInstanceInfo instances[4];
size_t count = 0;
uint8_t red[4] = { 255, 0, 0, 255 };

qwi_abi_check(&check, &abi);                       /* identity, ABI major, layout gate */
qwi_context_create(NULL, &ctx);                    /* NULL options = documented defaults */
qwi_from_rgba(ctx, 1, 1, red, sizeof(red), &project);  /* "first" -> "source" on 1x1 canvas */
qwi_duplicate(project, "first", 1, 0, NULL);       /* "second" shares "source"; canvas 2x1 */
qwi_apply(project, "first", QWI_OPERATION_GRAYSCALE);  /* only "first" -> "first-gray" */
qwi_snapshot(project, &snapshot);
qwi_list_instances(snapshot, instances, 4, &count);    /* first, second ordered by paint order */
qwi_encode(snapshot, QWI_OUTPUT_PNG, &png);        /* lossless 2x1 RGBA PNG */
qwi_buffer_data(png, NULL);                        /* borrow bytes; qwi_buffer_release(png) frees */
qwi_save_ir(snapshot, QWI_IR_TEXT, &text);         /* self-contained project bytes */
qwi_buffer_data(text, NULL);                       /* borrow bytes; qwi_buffer_release(text) frees */
```

Output buffers are passed as real `QwiBuffer **` out parameters and released with
`qwi_buffer_release`. See [examples/c/qwi_consumer.c](examples/c/qwi_consumer.c)
for the complete compiling example and the Dart lessons for the full loop.)

Key semantics, all specified in the header and [docs/API.md](docs/API.md):

* **Sharing is object identity.** Two instances share a resource when their
  `resource` ids are equal; `qwi_duplicate` binds the clone to the same
  resource object; `qwi_apply` rebinds only the selected instance to a new
  resource, leaving all others (and their sharing) untouched.
* **Snapshots are immutable.** `qwi_snapshot()` captures the current state;
  later edits, undo and project release do not change it. A snapshot remains
  readable after its project is released, until `qwi_snapshot_release()` or
  `qwi_context_release()`.
* **Atomic edits.** A failed duplicate/apply leaves the project unchanged and
  clears every output; a failed open never publishes a project handle.
* **Controlled limits.** Context options bound dimensions, pixels, instance
  and resource counts, undo depth and encoded input/output bytes. Every size
  product is overflow-checked before allocation.
* **Structured diagnostics.** Every failure has a stable `QwiStatus`, a coarse
  `QwiErrorCategory`, an operation name, a human-readable message and a stable
  machine `detail` token, readable with `qwi_error_get()`.
* **Closed handles are diagnosable.** Project/snapshot/buffer handles are kept
  as tombstones until context release, so releasing twice, using a released
  handle or passing a handle of the wrong kind fails with `QWI_E_CLOSED`
  instead of touching freed memory. `NULL` and repeated releases are safe.
* **Errors do not fall back.** `qwi_abi_check` verifies library identity, ABI
  major and every public structure size/alignment; mismatches are explicit
  failures. No alternate library, ABI or format is tried.
* **Transforms are whole-canvas atomic edits.** `qwi_crop`, `qwi_rotate` and
  `qwi_scale` publish a new immutable state (undoable, composing with
  duplicate/grayscale); failures leave the project, undo history and all
  snapshots unchanged. Crop may drop placements or rebind clipped ones to new
  sub-rectangle resources; rotate/scale keep resource ids and sharing. See the
  exact coordinate/edge/sampling/overflow rules in
  [docs/API.md](docs/API.md#m3-additions-transforms-jpeg-and-diagnostics).
* **JPEG is explicit about loss and alpha.** Imported JPEG pixels are opaque
  (A=255), stored in their original top-down orientation (EXIF orientation is
  reported, never applied) and lose metadata. JPEG export accepts only fully
  opaque canvases; otherwise `QWI_E_FIDELITY` (`fidelity_loss`) is returned
  and nothing is encoded. `qwi_snapshot_diagnostics` and
  `qwi_encode_diagnostics` report these facts.

## Dart package

`bindings/dart/` is the `quirewise_image` package (Dart 3.11, `ffi` +
`test`). Load a native library from an **explicit path**; the loader validates
identity, ABI major and structure layout and never falls back:

```dart
import 'dart:typed_data';
import 'package:quirewise_image/quirewise_image.dart';

final runtime = QuirewiseImageRuntime.load(
  libraryPath: '/path/to/libquirewise_image_sdk.so', // or quirewise_image_sdk.dll
);
try {
  final project = await runtime.fromRgba((
    width: 1,
    height: 1,
    rgba: Uint8List.fromList([255, 0, 0, 255]),
  ));
  await project.duplicate('first', x: 1, y: 0);
  await project.apply('first', ImageOperation.grayscale);
  final snapshot = await project.snapshot();
  try {
    final png = await snapshot.encode(ImageOutput.png);
    final ir = await snapshot.saveIr(IrEncoding.text); // self-contained QWIR
    print(snapshot.instances); // [{id: first, resource: first-gray, ...}, ...]
  } finally {
    await snapshot.close();
  }
  await project.undo();
  await project.close();
} finally {
  await runtime.close();
}
```

The value API follows the public Dart contract: `QuirewiseImage`,
`ImageProject`, `ImageSnapshot`, `IrEncoding`, `ImageOutput`, `ImageOperation`,
`Instance`, `Raster`, `ImageSdkException` and `ImageFailure` (a strict superset
of the proposal's enum: the first eleven names are unchanged; four additional
values — `invalidArgument`, `memory`, `state`, `notFound` — cover native C
statuses the proposal did not name). `ImageInstance` /
`ImageSnapshot.instanceDetails` add the explicit paint `order`; the
`instances` record list is exactly `({String id, String resource, int x, int y})`.
`verifySharedImage(QuirewiseImage)` is shipped and runs unmodified against a
real runtime. See [bindings/dart/README.md](bindings/dart/README.md).

Pure-Dart CLI editor and runnable lessons (no Flutter):

```bash
cd examples/dart
dart pub get
dart run bin/qwi_editor.dart --lib /path/to/libquirewise_image_sdk.so demo --out-dir out/demo
dart run lessons/lesson_02_edit_shared_image.dart --lib /path/to/libquirewise_image_sdk.so
```

[examples/dart/README.md](examples/dart/README.md) documents all commands;
[docs/LESSONS.md](docs/LESSONS.md) is the guided English lesson text.

## M6 examples

The Dart examples under `examples/dart/bin/` run against the built shared
library (set `QWI_LIBRARY`; see [docs/BUILDING.md](docs/BUILDING.md) and
[docs/DART_INTEGRATION.md](docs/DART_INTEGRATION.md)):

* `qwi_inspect.dart` - probe a file: format, frame/page/layer facts, alpha,
  limitations and format capabilities.
* `qwi_thumbnails.dart` - bind a frame/page/cover and write a bounded NEAREST
  thumbnail.
* `qwi_viewport.dart` - render a viewport tile (scale/orientation/tile/origin)
  and print estimate/budget facts.
* `qwi_browse_workload.dart` - executor jobs, prefetch, cache stats,
  accounting and shutdown in one workload.
* `qwi_frames.dart` - host-clocked timeline positions over an animated
  APNG/GIF/WebP source.

## Tests

* **Native C tests** (`tests/native/`, built by CMake, run with CTest): seventeen
  executables covering ABI identity/layout (including wrong ABI, wrong
  identity and each public size/alignment), context options and lifetime/
  closed-handle rules, PNG acceptance/rejections and straight alpha, editing
  and sharing (a native mirror of `verifySharedImage`), and QWIR/QWB
  save/reopen/determinism/further-edit plus the hand-written host fixture and
  malformed/unknown-dialect cases; plus `qwi_jpeg_test` (JPEG import/export,
  opaque-only `fidelity_loss`, EXIF/XMP/progressive fixtures, malformed/
  truncated/unsupported cases, limits, metadata-free output, diagnostics) and
  `qwi_transform_test` (crop/rotate/scale exactness, clipping/sharing, empty
  canvases and IR round-trip, extreme ratios, limits, atomic failures,
  composed transforms); and the M6 suites `qwi_browse_test` (probe, source
  facts, frames/covers/pages, thumbnails, format capabilities),
  `qwi_view_test` (viewport tiles, scale/orientation/estimate) and
  `qwi_view_budget_test` (budget validation/refusal/per-frame/context limits),
  `qwi_async_test` (executor jobs, cancel, stale, prefetch, cache, accounting,
  shutdown) and `qwi_timeline_test` (host-clocked timeline: frozen timing
  points, cover mapping, seek/at errors and 23 reference composed-frame dumps),
  `qwi_m7_test` (streaming, path sources and session budgets), `qwi_owned_test`
  (owned raster delivery and lifecycle), `qwi_precision_test` (16-bit,
  metadata and APNG) and `qwi_rotate_angle_test` (arbitrary-angle rotation).
  `qwi_context_release` frees live handles;
  the suite is also run under AddressSanitizer + UndefinedBehaviorSanitizer
  with leak detection (see [docs/VERIFICATION.md](docs/VERIFICATION.md)).
* **External consumers** (`tests/external_consumer/`): standalone C11 and
  C++17 programs that only include the installed `qwi.h`, use
  `find_package(QuirewiseImageSdk CONFIG REQUIRED)` / `Quirewise::ImageSdk`,
  and exercise the loop against an installed prefix.
* **Dart tests** (`bindings/dart/test/`, `dart test`): real shared-library
  load from an explicit path, wrong-library/ABI/identity rejection (using the
  committed fakes and a real non-SDK library), `verifySharedImage` from the
  public Dart contract, I01 host text/binary fixture vs SDK creation, I03
  save/reopen with both encodings and continued editing, deterministic
  re-save, PNG transparency/rejections, JPEG import/export + opaque-only
  `fidelityLoss`, `SnapshotDiagnostics`/`EncodeDiagnostics`, crop/rotate/scale
  exactness, sharing, limits, atomic failures and composition, and closed
  handle behaviour.
  Tests fail loudly when `QWI_LIBRARY` and the rejection-library variables are
  not provided; nothing is simulated or skipped.

Tested configuration, exact commands and results (toolchain, platform, native
library SHA-256, test counts) are recorded in
[docs/VERIFICATION.md](docs/VERIFICATION.md). In short for 0.5.0: Windows x64
(MinGW-w64 GCC 15.2.0) and Linux x64 (Ubuntu, GCC) builds pass 17 native SDK
tests per variant and the Dart package passes analysis and 158 tests against
the shared library. Both external C11 and C++17 consumers run successfully
against each extracted static and shared package. Earlier verification
records remain in [docs/VERIFICATION.md](docs/VERIFICATION.md). Other
compilers or architectures (MSVC, clang, 32-bit) are **not verified**.

## Documentation index

* [docs/API.md](docs/API.md) — complete native C API reference (functions,
  structures, ownership, error codes, detail tokens, limits, ABI layout).
* [docs/ABI.md](docs/ABI.md) — ABI 1 identity, exported symbols, static/shared
  artifacts, compatibility policy and the no-fallback loading protocol.
* [docs/CAPABILITIES.md](docs/CAPABILITIES.md) — capability matrix, limits,
  and explicit non-goals.
* [docs/QWIR.md](docs/QWIR.md) — the `org.quirewise.image` v1 dialect, project
  semantics, sharing/ids and save/open rules.
* [docs/BUILDING.md](docs/BUILDING.md) — prerequisites, static/shared builds,
  install/export, external consumers, sanitizer run, Dart tests, CLI, Windows
  notes, troubleshooting.
* [docs/DART_INTEGRATION.md](docs/DART_INTEGRATION.md) - Dart FFI loading, library path, session/browse objects and threading.
* [docs/DART_CAPABILITIES.md](docs/DART_CAPABILITIES.md) - Dart-facing capability matrix and limits.
* [docs/PREVIEW.md](docs/PREVIEW.md) - read-only indexed previews (C and Dart).
* [docs/LESSONS.md](docs/LESSONS.md) — English guided lessons and expected
  output.
* [docs/THIRD-PARTY.md](docs/THIRD-PARTY.md) — dependency boundary, versions,
  SHA-256 values and license facts.
* [docs/VERIFICATION.md](docs/VERIFICATION.md) — tested platform/compiler/Dart/
  library SHA, exact commands and results, unverified items.
* [CHANGELOG.md](CHANGELOG.md).

## License

The files in this repository are licensed under the Apache-2.0 License. See
[LICENSE](LICENSE) and [NOTICE](NOTICE).

**Upstream licensing.** The `Quirewise::Ir` dependency
(`libraries/quirewise-ir`) is also Apache-2.0-licensed (see that repository's
`LICENSE` and README), so the reviewed native dependency set used by this SDK
is Apache-2.0-compatible. Other upstream components retain their own licenses; see
[NOTICE](NOTICE) and [docs/THIRD-PARTY.md](docs/THIRD-PARTY.md). This is a
license fact, not a tagged-release or redistribution certification.
