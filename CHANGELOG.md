# Changelog

All notable changes to the Quirewise Image SDK product repository are
recorded here. The native ABI major and the Dart package version are versioned
separately from the Quirewise IR and Image libraries.

## 0.5.0 (ABI major 1)

Version 0.5.0 keeps ABI major 1, the 116 exported symbols and 52 capability
IDs. Existing 0.4.0 call sequences remain compatible; new APIs require the
matching 0.5.0 native library and Dart binding. See the
[upgrade guide](docs/UPGRADE-0.5.0.md).

### Owned raster delivery (additive ABI 1 symbols)

Adds qwi_job_result_owned / qwi_raster_data / qwi_raster_release plus
the opaque QwiOwnedRaster (3 exported symbols, 116 total including the two
pre-existing rotate_angle exports now listed in .def/.map; capability table
unchanged at 52; QWI_ABI_VERSION still 1).  The owned path transfers the
job's existing result pixels to a caller-owned raster (no native second copy,
no Dart-heap pixel copy); qwi_job_result returns QWI_E_STATE
job.result_taken after it is taken, and a legacy copy delivered first makes
qwi_job_result_owned return the same STATE (legacy qwi_job_result stays
repeatable).  Export lists gain the two pre-existing `qwi_rotate_angle*`
symbols so Linux .so and Windows DLL both expose the required set (116).
Dart adds OwnedImageViewResult
(zero-copy view + idempotent dispose + Finalizer fallback; `rgba` throws
StateError after dispose) and BrowseView.submitOwned / BrowseOwnedJob;
session.close() fails pending owned jobs as cancelled. A pre-owned native
library with the complete required ABI 1 symbol set but without the owned
symbols reports ImageFailure.unsupported on submitOwned; the published 0.4.0
native library lacks the required rotate_angle exports and is rejected by the
0.5.0 loader as incomplete.
examples/dart/bin/qwi_browse_workload.dart now consumes owned results and
records owned_delivered/owned_released (legacy dart_copy_* counters and fields
stay).  Tests: tests/native/qwi_owned_test.c (pixels/metadata, stale and
result_taken, output accounting, discard, release after context close),
bindings/dart/test/owned_view_test.dart (pixels/copy counters, dispose/stale/
close/Finalizer) and owned_legacy_library_test.dart (QWI_LEGACY_LIBRARY).
See docs/OWNED_RASTER.md.

Test/doc fix (same ABI 1 surface, capability ids unchanged): the official
Dart suite's capability-id token regex in abi_test.dart now accepts `_` as a
separator (`^[a-z0-9]+([._][a-z0-9]+)*$`), matching the published M7 id
`loss.decode_report`; docs/CAPABILITIES.md and docs/DART_CAPABILITIES.md state
the id syntax.

### 16-bit precision, metadata/colour and APNG write (additive, ABI 1)

`qwi_precision.h` adds 20 exported symbols and 7 capability ids:
native 16-bit raster decode/encode (`qwi_pixels16_probe/decode/encode/release`),
a lossless 16-bit rotate/crop edit session with undo and retained original PNG
(`qwi_pixels16_edit_*`), an explicit down-conversion report for the legacy
8-bit decode (`qwi_decode_loss`), PNG metadata/colour read, authorized removal
and chunk-preserving embed (`qwi_metadata_*`), and APNG write for 8-bit and
16-bit animations (`qwi_apng_encode`).  The 8-bit editing/browse/encode surface
and ABI version are unchanged; `QwiBufferFormat` gains `QWI_BUFFER_ICC = 6`.
No colour transform is applied; 16-bit edit operations are lossless
permutations/crops only.  See `docs/PRECISION.md`.

### Image-owned project/edit state

Project/edit state now lives in `Quirewise::Image` (`quirewise/image/edit.h`):
SDK project handles hold an Image edit handle and snapshot handles hold an
Image immutable snapshot.  `qwi_project.c`, render/encode/diagnostics
(`qwi_output.c`), IR save/load (`qwi_ir.c`) and the old private state helpers
were switched to Image ownership; duplicate, grayscale, crop, quarter-turn
rotation, rational scale, undo, snapshots, shared resources and atomic commit
are delegated to Image while preserving the existing `qwi_*` contracts, ids,
error codes and diagnostics.  IR loading builds its initial state through
`qwimage_edit_create_parts`; IR saving reads snapshot instances/rasters.
No public header, signature or ABI version change.

### Added

- `qwi_rotate_angle(project, params)` (and `qwi_rotate_angle_params_init`): the
  explicit arbitrary-angle rotation API alongside the unchanged 1/2/3-only
  `qwi_rotate`.  Exact 90-degree multiples route to the lossless quarter-turn
  path, 0 mod 360 is a documented no-op, and other angles resample through
  Image→ImgProc with NEAREST/BILINEAR/AREA, the symmetric bounding box,
  transparent corners, rotated placement centres and one undoable revision.
  Non-finite angles report `QWI_E_OUT_OF_RANGE`/`rotate.angle`; failures leave
  the project, history and snapshots unchanged.
- Dart binding: `ImageProject.rotateAngle(angleDegrees:, sampleMode:)` with
  `qwiRotateSampleNearest`/`Bilinear`/`Area`; the loader resolves
  `qwi_rotate_angle_params_init` and `qwi_rotate_angle` eagerly.  The full
  Dart test suite (148 tests) passes, including exact 90-degree, 45-degree
  geometry/transparent corner and non-finite angle coverage.

### Capability gating

`qwi_format_capabilities()` now consults the loaded Image build
(`qwimage_build_format_enabled`) and returns `QWI_E_NOT_FOUND` for a format
record whose Image adapter is not compiled in. Full builds retain every
previously advertised browse record; subset Image builds no longer claim
disabled PNG/APNG/JPEG/GIF/WebP/TIFF support. No public structure, signature
or ABI version changes.

### Cache-key and Adam7 streaming follow-up

- View cache keys normalize equivalent scale ratios (for example 3/25 and
  1080/9000) so fit-to-zoom and block requests hit the same entry; no API/ABI
  change, verified by synchronous and asynchronous cache probes.
- Static Adam7 interlaced PNG now streams natively through the installed Image
  and PNG libraries (native sequential plan, no whole-frame raster); the
  existing view fallback test and API/CAPABILITIES documentation are updated.
  Animated PNG remains a fallback. No public structure or ABI version changes.

## 0.4.0 (ABI major 1)

Streaming browsing builds on 0.3.0: 91 exports (+6), 45 capability ids (+5); native
ABI major remains 1 and all 0.3.0 signatures/layouts are unchanged.

* Positional file sources: `qwi_source_open_path` (alias
  `qwi_source_open_file`) with UTF-8 paths, native thread-safe reads (Windows
  CreateFileW + OVERLAPPED, Linux open + pread, 64-bit offsets), owned handle
  closed with the source/context; `qwi_source_reader_stats` (104 B: calls,
  requested/read bytes, max request, offset range, short reads; optional reset).
* Unified session budget: `qwi_context_set_memory_budget` (default 256 MiB,
  explicit tightening) and `qwi_context_memory_usage` (192 B; legacy 72 B
  prefix accepted).  Every session-held byte (source copy, materialised
  reader bytes, decoded/working, stream session/index, cache/windows, output,
  job metadata, in-flight/pending-release reservations) is admitted before
  allocation; pressure stops prefetch, cancels stale jobs and evicts LRU cache
  entries before refusing with `QWI_E_LIMIT "budget.total"`.
* Stream views wired to the Image stream plan/session: per-view persistent
  session with bounded checkpoint index, per-view serialisation, plan-driven
  path/fallback (`qwi_view_path`), session+index+per-call working+output
  reserved up front; PNG/JPEG/BMP/TIFF/BigTIFF native paths where the Image
  build reports them; interlaced/animated/orientation/unsupported layouts
  reported as fallbacks; bounded full-decode fallback admitted only when the
  whole requirement fits the total budget; per-view frame-info cache so
  multi-page plans do not re-read the container.
* Default internal cache for reader-backed views (`min(32 MiB, total/4)`,
  lazy, released with view/context; `QWI_VIEW_OPTION_NO_DEFAULT_CACHE` or an
  explicit max_bytes=0 cache disables retention); reader cache identity =
  per-open identity + total size + revision; scaled-window cache for
  whole-viewport pan/zoom (whole scaled image when it fits, otherwise viewport
  plus pan margin); small downscaled JPEG viewports may reuse a horizontal band of up to
  8 MiB. Other small tiles use the direct session index and exact-tile cache.
* Large JPEG files opened by path on POSIX use a budgeted 128 KiB read
  window during native decoding. This reduces small reads on shared filesystems.
* POSIX read-ahead: 8 MiB ring + 1 MiB chunk for sequential PNG streams on
  SDK-owned path sources only (never BMP/TIFF/BigTIFF/JPEG/fallback/custom
  readers/Windows); 9 MiB admitted to working before start and released on
  stop; skipped when the budget cannot admit it; started just before a stream
  decode and stopped+joined when it returns; real file I/O counted in reader
  stats while active (ring hits not double-counted).
* Cancellation and close: queued/running cancel through read/decode/scale,
  final cancel/generation check before any cache write; no output/cache on
  cancel, no callback after close, session/index/cache/output reservations
  released with view/context.
* Reader browse limits separated from editing: default browse source cap
  1 TiB (not the default max_encoded_bytes; explicit tightening applies at
  open and view plan); default decoded/working/output caps for reader fallback
  come from the total budget (explicit QwiBudget and explicit max_pixels still
  apply); source geometry is not checked for streaming.
* Error attribution: nested internal public calls no longer replace the outer
  operation name or leave an ignored error behind.
* View fallback scaling (full-frame decode then crop/scale, including
  interlaced PNG, oriented JPEG/TIFF and other non-native paths) now uses the
  canonical v2 mapping `dx = min(dw-1, floor((2*sx+1)*dw/(2*sw)))` (and y),
  where `sw/sh` are the rounded scaled dimensions, matching thumbnails and
  codec `sampling=2`.  The earlier M6 rational `den/(2*num)` mapping differed
  for non-integer scales at non-zero origins; integer scaled dimensions are
  unchanged.  Native stream, scaled-window and cache paths already used the
  canonical mapping.
* Docs: M7 sections in API/CAPABILITIES/ABI; colour stays codec-RGBA8 without
  ICC/gamma management (`QWI_LIMIT_COLOUR_UNMANAGED`).

## 0.3.0

Read-only browse release (M6-1 .. M6-4) on ABI major 1.  Native product and
Dart package are 0.3.0.  **85 exports, 40 capability ids**; statuses 15
`QWI_E_STALE` (`stale`) and 16 `QWI_E_TIMEOUT` (`timeout`) are appended.  All
M2/M3 signatures, structure layouts and numeric values are unchanged; M6
appends symbols, a separate `qwi_browse_abi_check` gate, structures and
capability ids only.

### M6-1 - source probing, frame facts, thumbnails

* `qwi_probe_bytes` / `qwi_probe_readat`, `qwi_source_open_bytes` /
  `open_readat` / `share` / `release` / `info` / `frame_info` / `thumbnail`,
  `qwi_format_capabilities`, `qwi_browse_abi_check`; new structures
  `QwiSourceInfo`, `QwiFrameInfo`, `QwiThumbnailOptions`, `QwiThumbnailInfo`,
  `QwiFormatCapabilities`, `QwiSourceOptions`, `QwiBrowseAbiCheck` /
  `QwiBrowseLayout`.  Parse-only source/sequence facts (frames, covers, pages,
  layers, alpha, orientation, limitations), format capability records and
  boundary-safe NEAREST thumbnails with `QWI_THUMB_OPTION_REQUIRE_ALPHA_EXACT`.
  Caps `probe.info`, `probe.locatable`, `thumbnail`, `orientation.apply`,
  `format.capabilities` (55 exports after M6-1).

### M6-2 - view, estimate, budget

* `QwiView`: `qwi_view_create` / `render` / `estimate` / `release` and
  `qwi_context_set_budget`.  Viewport tiles with the frozen nearest mapping,
  rational scale, tile and origin, orientation and colour policy; `QwiViewOptions`
  (40 bytes since M6-3; the 36-byte M6-2 layout is still accepted as legacy),
  `QwiViewRequest`, `QwiViewResult`, `QwiViewCost`, `QwiBudget`.
  Caps `view`, `view.scale`, `view.estimate`, `view.orientation`, `budget.set`
  (60 exports after M6-2).

### M6-3 - executor, jobs, prefetch, cache, accounting, shutdown

* `qwi_executor_create` / `submit` / `drain` / `set_prefetch` / `release`,
  `qwi_job_poll` / `wait` / `result` / `cancel` / `release`,
  `qwi_cache_create` / `stats` / `clear` / `set_budget` / `invalidate_source` /
  `invalidate_generation` / `release`, `qwi_context_shutdown`,
  `qwi_context_accounting`.
* Job states, per-view uint64 generation and `QWI_E_STALE`, cancel from any
  thread (queued immediately; running cooperatively at decoder polls), prefetch
  off by default and cancelled eagerly by a current request,
  `QWI_E_LIMIT budget.live_jobs`.
* Output-tile-only LRU cache keyed by content tag, revision, frame,
  orientation, colour, output kind, scale, viewport/tile and origins; truthful
  `FROM_CACHE`; reader-backed sources are never cached.
* Accounting (source / decoded / working / cache / output / job metadata
  live+peak, cache/decode/copy counters) with codec scratch explicitly unknown;
  context shutdown refuses all new work (`QWI_E_CLOSED` `context.closed`).
* Caps `executor`, `job.cancel`, `job.generation`, `prefetch`, `cache`,
  `accounting`, `context.shutdown` (79 exports / 39 capability ids after M6-3).

### M6-4 - timeline

* Host-clocked animation timeline: `qwi_timeline_create` / `release` / `info` /
  `frame` / `at` / `seek_index`, `QwiTimelineInfo`, `QwiTimelineFrame`,
  `QwiTimelinePosition`.  APNG / GIF / animated WebP timing facts, per-frame
  delays/starts, loop wrap (infinite / N iterations / one play), `timeline.time`
  at the finite end, animation-frame indexes (cover excluded, `view_frame_index`
  mapping), `local_ms` iteration-local plus `frame_local_ms`; static PNG/JPEG and
  multi-page TIFF -> `timeline.not_animated`.  Cap `timeline` (85 exports / 40
  capability ids after M6-4).

### Dart and documentation

* Dart package `quirewise_image` 0.3.0: M6 browse/session, view, executor jobs,
  cache, accounting, shutdown and timeline APIs; examples `qwi_inspect`,
  `qwi_thumbnails`, `qwi_viewport`, `qwi_browse_workload`, `qwi_frames`;
  `docs/DART_INTEGRATION.md` and `docs/DART_CAPABILITIES.md`.
* Documentation: API.md sections 11-14 (M6), ABI.md export/layout records,
  CAPABILITIES matrix, VERIFICATION.md M6 record, BUILDING notes, README M6
  capabilities / docs index / examples.

### Known limits

* View output is POST_CROP only; no native region decode for the rendered tile.
* Cancellation is cooperative at decoder cancel polls (queued cancel is
  immediate); running jobs stop at the next poll.
* Reader-backed sources are never cached; the cache stores rendered output tiles
  only (no decoded-raster cache); codec scratch bytes are unaccounted
  (`QWI_ACCOUNTING_FLAG_SCRATCH_UNKNOWN`, UINT64_MAX).
* TIFF RGBA ExtraSamples=2 straight alpha is exact; ExtraSamples=1 associated
  alpha is still flattened and flagged `QWI_LIMIT_ALPHA_NOT_PRESERVED`.
* Colour is unmanaged (codec sample values; no ICC/gamma).
* Timeline is host-clocked (no timers, threads or audio), animation frames only.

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
  Image's public pixels API, RGB24/GRAY8 鈫?straight RGBA8 with A=255, 8-bit
  sample precision only; progressive accepted when Image decodes it. EXIF
  orientation is parsed and diagnosed but never applied; EXIF/XMP/ICC/COM
  metadata is discarded. Malformed/truncated headers (`jpeg.header`),
  decoder-rejected/truncated scans (`jpeg.decode`), unsupported precision
  (`jpeg.precision`), limits and empty/non-image input are explicit failures
  with no project published. Capability `open.jpeg`.
* **JPEG export** via `qwi_encode(QWI_OUTPUT_JPEG)` 鈫?`QWI_BUFFER_JPEG`:
  opaque-only; any rendered alpha != 255 returns the appended
  `QWI_E_FIDELITY = 13` (category `QWI_ERROR_FIDELITY_LOSS`, detail
  `encode.jpeg.alpha_not_opaque`, message names the first offending pixel and
  alpha) and writes nothing 鈥?alpha is never dropped, flattened or
  premultiplied. Opaque canvases encode deterministically to lossy JPEG at
  Image's built-in quality (RGB24; no quality control), with no EXIF/ICC/XMP/
  COM metadata and no orientation; output is re-checked against
  `max_encoded_bytes`. Capability `encode.jpeg`. The M2
  `encode.jpeg.unsupported` rejection is gone.
* **Whole-canvas transforms** (atomic, undoable, compose with existing edits):
  * `qwi_crop(project, x, y, width, height)` 鈥?new canvas `[x,x+w)脳[y,y+h)`;
    placements wholly inside keep their resource object, wholly outside are
    dropped, straddling placements are clipped into new sub-rectangle
    resources (shared when they shared the old resource and the same
    sub-rectangle); derived ids `<old>-crop-<l>-<t>-<w>-<h>` made unique;
    uncovered pixels stay transparent; zero instances allowed and round-trips
    through IR. Errors: `crop.region`, `crop.out_of_bounds` (never clamped).
  * `qwi_rotate(project, quarter_turns)` 鈥?90/180/270 clockwise; every RGBA
    byte moves exactly; dimensions swap for 90/270; resources keep their ids,
    so sharing and distinct bindings are preserved; other values (including 0)
    鈫?`rotate.quarters`.
  * `qwi_scale(project, numerator, denominator)` 鈥?exact rational nearest-
    neighbour centre sampling with integer round-half-up dimensions
    (`max(1, (v*num + den/2)/den)`), origin mapping with right/down clamp only;
    resources keep ids, sharing preserved; 64-bit intermediates checked against
    `max_dimension`/`max_pixels` before allocation; zero ratio 鈫?
    `scale.ratio`, limits 鈫?`limit.dimension`/`limit.pixels`.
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
  `ImageSnapshot.diagnostics()` 鈫?`SnapshotDiagnostics`, runtime
  `encodeDiagnostics(ImageOutput)` 鈫?`EncodeDiagnostics`, `ImageSource` enum;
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

## 0.1.0 鈥?M2 candidate (unreleased; historical)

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
  save鈫抩pen鈫抯ave byte-identical) and `qwi_buffer_data`/`info`/`release`.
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
