# `quirewise_image` — Dart FFI binding for the Quirewise Image SDK

Dart 3 package (`ffi ^2.1.0`) exposing the native **Quirewise Image SDK ABI 1**
as a small value API. Version **0.4.0** is the M7 streaming package on native
ABI major 1: it includes the M3 slice (JPEG import/export with the
opaque-only rule, crop/rotate/scale transforms, and provenance/loss/
metadata/orientation/opacity diagnostics) plus the M6 browse, view,
async/cache and animation-timeline surfaces.
There is no Flutter dependency and no code generation. Tested with Dart 3.11.5
against the shared library on Windows and Linux x86_64.

The binding owns native handle bookkeeping, ABI/layout validation, error
translation and buffer copying; callers work with Dart `String`, records,
`Uint8List` and enums only. No native pointer is exposed.

## M6-1 browse additions (appended to ABI major 1)

The read-only browse surface (native `qwi_browse.h`) is exposed on the same
runtime; the pre-M6 API above is unchanged and source-compatible.

* `QuirewiseImageRuntime.probe(Uint8List) → Future<ImageSourceInfo>` — content
  classification (`unknown` / `supported` / `knownUnsupported` / `corrupt`)
  and parse-only facts, no pixel decode.
* `QuirewiseImageRuntime.openInput(Uint8List) → Future<ImageInput>` and
  `openInputReadAt(totalSize:, readAt:)` — open a browse source from copied
  bytes or a positional reader. `openInput` copies before the Future returns.
* `ImageInput.info()`, `frameInfo(index)`, `thumbnail(boxWidth:, boxHeight:,
  frame:, orientation:, interpolation:, requireAlphaExact:)`,
  `shareTo(runtime)`, `close()` — source facts, per-index frame/page facts,
  fit-down NEAREST RGBA8 thumbnails with truthful source/orientation/
  limitation flags, cross-context share and idempotent close.
* `QuirewiseImageRuntime.formatCapabilities(String) → ImageFormatCapabilities`
  — static per-format record (`png`, `apng`, `jpg`, `gif`, `webp`, `tiff`,
  `psd`).
* Value types: `ImageSourceInfo`, `ImageFrameInfo`, `ImageThumbnail`,
  `ImageFormatCapabilities`; enums `ImageDetection`, `ImageSequenceKind`,
  `ImageDefaultRole`, `ImageFrameKind`, `ImageAlphaKind`,
  `ImageOrientationPolicy`, `ImageColourPolicy`,
  `ImageThumbnailInterpolation`, `ImageThumbnailSource`; callback typedef
  `ImageReadAt`.

Naming: the package already exports `ImageSource` (the provenance enum), so
the opened browse handle is `ImageInput` (native `QwiSource`) and the probe
facts type is `ImageSourceInfo`.

Browse symbols are resolved lazily on the first browse call and
`qwi_browse_abi_check()` is called there. A pre-M6 library (e.g. 0.2.0) still
loads and all pre-M6 calls work; browse calls fail with
`ImageFailure.unsupported` / detail `capability.missing`. A library exporting
browse symbols with a mismatching layout throws
`QuirewiseIncompatibleLibraryException`. `ImageFailure` gained the appended
`stale` and `timeout` values (statuses 15/16; produced by the M6-3 job API).

See [docs/DART_INTEGRATION.md](../../docs/DART_INTEGRATION.md) (access, lifetime,
ownership, error map, examples) and
[docs/DART_CAPABILITIES.md](../../docs/DART_CAPABILITIES.md) (per-format Dart
table split by editing vs browse path). The browse calls are still
synchronous FFI on the calling isolate inside Future-returning wrappers; the
M6-3 async/executor surface is described below.

## M6-2 view additions (appended to ABI major 1)

The read-only view surface (native `qwi_view_*`, same `qwi_browse.h`) is
exposed on the same runtime; the M6-1 API above is unchanged and source
compatible.

* `ImageInput.createView({ImageOrientationPolicy orientation = apply}) →
  Future<ImageView>` — a read-only view over the input.  It keeps the source's
  immutable content alive: closing the input/runtime does not invalidate an
  open view.  `ImageView.close()` is idempotent.
* `ImageView.estimate(ImageViewRequest) → Future<ImageViewCost>` and
  `ImageView.render(ImageViewRequest) → Future<ImageViewResult>` — a viewport
  (or a tile inside it) at a positive rational scale, a signed Q32.32 origin in
  scaled-display pixels and a frame/page index.  All-zero tile fields mean
  "whole viewport".  `q32FromPixels(num)` / `pixelsFromQ32(int)` convert the
  signed Q32.32 origin; the fraction floors (no sub-pixel interpolation).
* `QuirewiseImageRuntime.setBudget(ImageBudget) → Future<void>` — context
  budget caps for source/decoded/working/output/cache bytes and live jobs.
  Zero restores defaults; above-ceiling values → `outOfRange` /
  `budget.<category>` atomically; a request exceeding a cap is refused before
  decode with `tooLarge` / `budget.<category>` and publishes nothing.
* Value types: `ImageViewRequest` (viewport, tile, rational scale, signed
  Q32.32 origin, frame), `ImageViewResult` (Dart-owned RGBA8 `raster`, `flags`
  with `nativeRegion`/`postCrop`/`fromCache`/`orientationApplied`/`scaled`
  getters, `generation`, `decodedBytes`/`workingBytes`/`outputBytes`/
  `cacheBytes`), `ImageViewCost` (same geometry/flags without allocating;
  `decodedBytes` is conservative for some codecs), `ImageBudget`.
* The M6-2 view symbols are resolved lazily after the browse gate: a library
  with M6-1 browse but no view symbols still serves every M6-1 call, while
  `createView`/`setBudget` fail `unsupported` / `capability.missing`.  The five
  view structures are Dart-size-checked and header-validated per call; they are
  **not** part of the seven-structure `qwi_browse_abi_check()` layout gate.
* Every successful M6-2 render reports `POST_CROP` (full decode, then map).
  `NATIVE_REGION` and `FROM_CACHE` are never set (no codec region path, no
  cache; `cacheBytes` 0).  No asynchronous executor/cancel/job API exists in
  M6-2: calls run synchronously on the calling isolate; `generation` is the
  per-view render counter only.

See [docs/DART_INTEGRATION.md](../../docs/DART_INTEGRATION.md) §3 (view
geometry, flags, counters, budget, errors) and
[docs/DART_CAPABILITIES.md](../../docs/DART_CAPABILITIES.md) (view path).

## M6-3 async additions (appended to ABI major 1)

The M6-3 surface has two levels:

* **Sync wrappers on the same runtime** — `ImageCache`, `ImageExecutor`,
  `ImageJob` and `runtime.shutdown()/accounting()`, mirroring
  `qwi_cache_*`, `qwi_executor_*`, `qwi_job_*`, `qwi_context_shutdown`,
  `qwi_context_accounting`. `ImageInput.createView` gained optional `cache`
  and `revision`. These still call native synchronously on the caller's
  isolate (the caller is responsible for any isolate work).
* **`QuirewiseBrowseSession`** — the async browsing API. It owns a worker
  isolate with its own `QuirewiseImageRuntime` context, one native executor
  (`workers`, `queueDepth`, `maxLiveJobs`, `prefetch` off by default) and one
  output cache (`cacheBudget`). `probe`, `openInput`, `frameInfo`,
  `thumbnail`, `createView`, `estimate`, `submit`, `cancel`, `poll`,
  `accounting`, `cacheStats`, `close` all run as worker messages; the caller
  isolate only exchanges messages and receives `TransferableTypedData`
  copied into Dart-owned `Uint8List` results.
  `BrowseView.submit(req)` returns a `BrowseJob` whose `result` Future
  completes with the newest request's pixels or throws `stale`/`cancelled`/
  the native failure. `job.cancel()` returns immediately and never delivers
  pixels; `session.close()` fails outstanding jobs with
  `cancelled`/`job.cancelled` and is idempotent.

Value types: `ImageCacheStats`, `ImageAccounting` (live/peak source, decoded,
working, cache, output, job-metadata; cache hits/misses/evictions;
decode/copy calls; `scratchUnknown`/`scratchPeakBytes` — scratch is untracked
so `scratchPeakBytes == -1`), `ImageJobState` (`queued`, `running`,
`succeeded`, `failed`, `cancelled`), `BrowseSessionOptions`, `BrowseInput`,
`BrowseView`, `BrowseJob`.

Dart copy accounting is separate from native accounting:
`session.dartCopyBytes`/`dartCopyCount` count delivered pixel outputs,
`dartInputBytes` counts encoded inputs sent to the worker. Neither is part of
`ImageAccounting`.

See [docs/DART_INTEGRATION.md](../../docs/DART_INTEGRATION.md) §8 for the
worker-isolate model, generation/newest-wins rules, cache/revision keys,
cancellation granularity per format, accounting categories and limits.
`examples/dart/bin/qwi_browse_workload.dart` replays a JSON workload manifest
(open/view/switch/request/pan/zoom/prefetch/cancel/await/close) and emits a
JSON timing/counter report.

## M6-4 animation timeline additions (appended to ABI major 1)

`ImageInput.timeline()` → `ImageTimeline` for animated APNG, GIF and animated
WebP only (static PNG/JPEG, multi-page TIFF and cover-only sources throw
`unsupported` / `timeline.not_animated`).  The timeline is a read-only timing
plan; the host owns the clock — the package adds no timer or thread.

* `ImageTimeline.info()` → `ImageTimelineInfo` (`frameCount` animation frames
  cover-excluded, `hasLoop`, `loops` — `hasLoop && loops == 0` is infinite —
  `totalDurationMs`, plus `isInfinite`/`iterationCount` conveniences).
* `ImageTimeline.frame(animationIndex)` / `frames()` → `ImageTimelineFrame`
  (`frameIndex`, `delayMs`, `startMs`, `viewFrameIndex`).
  `viewFrameIndex = animationIndex + (hasCover ? 1 : 0)`; render a timeline
  frame through the ordinary view with `ImageViewRequest.frame =
  viewFrameIndex` (a separate APNG cover is view frame 0, excluded from the
  timeline). `ImageTimeline.seekIndex(i)` → frame i at iteration 0 start.
* `ImageTimeline.positionAt(timeMs)` → `ImageTimelinePosition` with
  `frameIndex`, `frameDelayMs`, `iteration`, `localMs` (**iteration-local**,
  0..total-1), `frameStartMs` (offset in one iteration), `iterationStartMs`,
  and `frameLocalMs` (time within the frame = localMs - frameStartMs).
  Boundaries start the next frame/iteration; infinite wraps; finite time
  at/past the end throws `outOfRange` / `timeline.time`; an out-of-range
  animation index throws `outOfRange` / `frame.index`.  All-zero delays:
  only t=0 is valid.  `ImageTimeline.close()` is idempotent; timelines are
  context-owned and keep their source content alive.  Queries still work
  after `runtime.shutdown()`; creating a timeline returns `closed` /
  `context.closed`.
* `ImagePlayback(timeline)` is a small deterministic host-driven helper
  (`elapsedMs`, `position()`, `advance(deltaMs)`, `reset()`); it never creates
  a timer.  Rendering/timing/cancellation/alpha facts are in
  [docs/DART_INTEGRATION.md](../../docs/DART_INTEGRATION.md) §9 and
  [docs/DART_CAPABILITIES.md](../../docs/DART_CAPABILITIES.md).
* `examples/dart/bin/qwi_frames.dart` walks timeline frames / TIFF pages,
  prints timing and positions, simulates a stepped clock and can write PNG
  frames.

## M7 large-image / streaming additions (appended to ABI major 1)

The M7 surface keeps ABI 1 and the M6 async session model; every addition is
appended, so an M6 library still loads and only the M7 calls fail with
`unsupported` / `capability.missing`.

* **Path-opened browse source.** `QuirewiseBrowseSession.openInputFile(path)`
  asks the worker's native library to open and positionally read a file
  (`qwi_source_open_path`); no bytes cross Dart, the file is never preloaded
  or copied whole, and the main isolate is not blocked.  The native reader is
  safe on executor worker threads (it is the library's own file I/O, not a
  Dart callback).  `QuirewiseImageRuntime.openInputPath(path)` is the
  synchronous equivalent; `openInputReadAt` stays for hosts whose Dart
  callback runs on the calling thread (its `NativeCallable.isolateLocal` must
  not be invoked from executor worker threads).  Paths are UTF-8.  Missing or
  unopenable paths fail with `notFound` / `input.open_file`, an empty file
  with `malformed` / `input.empty`, a file over the browse source cap with
  `tooLarge` / `budget.source`; the file handle is closed by the input,
  session or context close, including after a failed open.
* **Reader counters.** `ImageInput.readerStats({bool reset = false})` and
  `BrowseInput.readerStats(...)` return `ImageReaderStats`
  (`qwi_source_reader_stats`): `calls`, `requestedBytes`, `bytes`,
  `maxRequest`, `minOffset` (-1 when no read), `maxEnd`, `shortReads`.  The
  counters are handle-local, include the open-time header/directory reads and
  are cleared after a `reset: true` snapshot (as are `requestedBytes`/
  `readBytes` in `info()`/`refreshInfo()`).  Cache hits read zero source
  bytes.
* **Total session memory budget.** `QuirewiseImageRuntime.setMemoryBudget(bytes)`
  / `memoryUsage()` and the session equivalents (`setMemoryBudget`,
  `memoryUsage`) wrap `qwi_context_set_memory_budget` /
  `qwi_context_memory_usage`.  The default is 256 MiB of simultaneously live
  native bytes; a caller may tighten it, for example to 128 MiB for the
  324 MB PNG replay.  0 restores the default; a value above the native hard
  ceiling fails with `outOfRange` and changes nothing.  `ImageMemoryUsage`
  reports `budgetBytes`, `totalLive`/`totalPeak`, `reservedLive`/
  `reservedPeak`, the per-category live/peak bytes (`source`, `decoded`,
  `working`, `cache`, `output`, `job`), `scratchPeakBytes` and `flags` /
  `scratchUnknown` (true when a full-frame fallback used unobservable codec
  scratch; `scratchPeakBytes` is then the `0xffffffffffffffff` sentinel and
  must not be read as bytes).  `ImageAccounting` remains the detailed counter
  view; `totalLive` is the sum of the six categories plus `reservedLive`.
* **Decode-path query.** `ImageView.path(request)` / `BrowseView.path(request)`
  return `ImageViewPath` (`qwi_view_path`): `path` 1 = full decode then crop,
  2 = random native region, 3 = sequential scan retaining the target;
  `fallback` 0 = the path is available, otherwise a reason code (a render
  must not silently claim the path); `workingBytes`, `outputBytes`,
  `scanRows`.  It is a planning query and never decodes.
* **Cache modes.** `BrowseSessionOptions.cacheBudget` is nullable:
  omitted/`null` (auto) attaches no explicit cache, so a reader-backed view
  uses the native default internal cache (bounded by the session total
  budget); `0` is strict zero retention (an explicit zero-byte cache);
  `> 0` attaches an explicit session output cache with that byte cap.
  Recommended for browsing: `cacheBudget: 32 << 20` (the 32 MiB is inside the
  total session budget).  `ImageInput.createView(useDefaultCache: false)`
  sets `QWI_VIEW_OPTION_NO_DEFAULT_CACHE` for a host that passes no cache and
  wants no internal cache.  Cache hits deliver FROM_CACHE with zero decoded
  bytes, `decodedBytes`/`workingBytes` 0 and `cacheBytes` set;
  `cacheStats()`/`accounting()` expose hit/miss counts.  Bump the view
  `revision` when a file at a path is replaced, or call
  `invalidateRevision`/`clearCache`/`setCacheBudget(0)` to force misses.
* **Workload.** `examples/dart/bin/qwi_browse_workload.dart` adds
  `open_file`, `path`, `estimate`, `memory_usage`, `reader_stats`,
  `cancel_and_await`, `set_memory_budget`, `set_budget`, `sleep` and records
  per-step wall time, caller timer max gap, `ProcessInfo.currentRss`, reader
  deltas, `rgba_sha256` and optional rasters.  See the M7 section of
  `examples/dart/README.md`.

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
| `QuirewiseImageRuntime` | implements `QuirewiseImage`; `static load({required String libraryPath, QuirewiseImageLimits limits = const ...})`; getters `libraryPath`, `librarySha256`, `libraryId`, `abiVersion`, `versionString`, `isClosed`, `capabilities`; M3: `encodeDiagnostics(ImageOutput target) → EncodeDiagnostics` (stateless); M6: `probe(bytes)`, `openInput(bytes)`, `openInputReadAt(...)`, `formatCapabilities(format)`, `setBudget(ImageBudget)` |
| `ImageInstance` | `id`, `resource`, `x`, `y`, `order`; `toContractInstance()` |
| `IrEncoding` | `text`, `binary` |
| `ImageOutput` | `png` (lossless, any alpha), `jpeg` (lossy; opaque-only: requires every rendered alpha == 255, otherwise a native `ImageSdkException` with `code == ImageFailure.fidelityLoss`, `detail == 'encode.jpeg.alpha_not_opaque'`; nothing written, no flatten/drop/premultiply) |
| `ImageOperation` | `grayscale` |
| `ImageSource` | M3: `rgba8`, `png`, `jpeg`, `irText`, `irBinary` — provenance reported by `SnapshotDiagnostics.source` |
| `SnapshotDiagnostics` | M3: `source`, `lossySource`, `metadataDiscarded`, `exifOrientationPresent`, `exifOrientation` (raw 0..8, never applied), `opaque` (current canvas every alpha == 255; JPEG-export precondition) |
| `EncodeDiagnostics` | M3: `target`, `lossy`, `requiresOpaque`, `metadataFree`, `orientationIgnored` — per-target facts for `encode()` |
| `QuirewiseImageLimits` | `maxDimension`, `maxInstances`, `maxPixels`, `maxEncodedBytes`, `maxUndoDepth`; zero = default; explicit NULL/hard values documented in `docs/CAPABILITIES.md` |
| `ImageFailure` | enum: `incompatibleLibrary`, `malformed`, `unsupported`, `outOfRange`, `tooLarge`, `cancelled`, `closed`, `missingDialect`, `fidelityLoss`, `io`, `internal`, then `invalidArgument`, `memory`, `state`, `notFound`, and M6: `stale`, `timeout` |
| `ImageInput` (M6-1) | browse source: `info()`, `frameInfo(index)`, `thumbnail(...)`, `shareTo(runtime)`, `close()`, `isClosed` |
| `ImageSourceInfo` / `ImageFrameInfo` / `ImageThumbnail` / `ImageFormatCapabilities` (M6-1) | parse-only facts, per-index frame facts, thumbnail raster + flags, static per-format record |
| `ImageView` (M6-2) | `estimate(ImageViewRequest)`, `render(ImageViewRequest)`, `close()`, `isClosed` |
| `ImageViewRequest` / `ImageViewResult` / `ImageViewCost` / `ImageBudget` (M6-2) | request geometry (viewport/tile/scale/Q32.32 origin/frame), result raster + flags/counters + `generation`, estimate geometry/bytes, context budget caps |
| `ImageCache` / `ImageExecutor` / `ImageJob` (M6-3 sync) | output cache stats/clear/setBudget/invalidateSource/invalidateRevision; executor create/submit/drain/setPrefetch/close; job poll/wait/result/cancel/close; `runtime.accounting()`, `runtime.shutdown(timeoutMs)` |
| `ImageCacheStats` / `ImageAccounting` / `ImageJobState` (M6-3) | cache counters/limits; native live/peak byte categories + hits/misses/evictions/decodeCalls/copyCalls/scratch flag; job state enum |
| `QuirewiseBrowseSession` / `BrowseSessionOptions` / `BrowseInput` / `BrowseView` / `BrowseJob` (M6-3 async) | worker-isolate session: `load`, `probe`, `openInput`, `createView`, `setPrefetch`, `setBudget`, `accounting`, `cacheStats`, cache controls, `drain`, `close`; input facts/frameInfo/thumbnail; view estimate/submit/render; job result/cancel/poll; Dart copy counters |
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

## Scope and limitations (ABI 1, package 0.4.0 / M7 streaming)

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
  persisted undo history, caller-supplied allocators. See
  `docs/CAPABILITIES.md`. (M7 adds streaming/native-region browse views,
  cancellation, session budgets and path-opened sources; whole-image editing
  still decodes/copies a full raster.)
* Methods are `Future`-returning for an async-ready API, but native calls run
  synchronously on the calling isolate in ABI 1 (no worker-isolate offload, no
  cancellation). Do not call the same runtime concurrently from multiple
  isolates; a native context is single-threaded.
* Inputs are copied before the call returns; outputs are Dart-owned
  `Uint8List` copies and native buffers are released immediately. No native
  pointer escapes.
* The M6 loader/runtime never perform file I/O; callers read/write bytes
  themselves. The M7 path entry points (`openInputPath`, `openInputFile`)
  delegate file I/O to the native library (`qwi_source_open_path`); they do
  not expose paths, handles or native pointers to Dart.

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

M6-1 additions are in `test/browse_test.dart`: probe classification and
parse-only `ImageSourceInfo`/`ImageFrameInfo` facts (including the EXIF
orientation and APNG frame mappings), thumbnail geometry/pixels/flags against
the frozen NEAREST rule, `requireAlphaExact`, `openInputReadAt`, `shareTo`,
capability records, idempotent close and the appended `stale`/`timeout`
mapping. `examples/dart/bin/qwi_inspect.dart` and `qwi_thumbnails.dart` are
headless pure-Dart examples for the same surface.

M6-2 additions are in `test/view_test.dart` (15 tests; the full suite is 126):
estimate/render parity for geometry, flags and counters; whole-viewport versus
split-tile byte identity; rational scales 2/1, 3/2 and 2/3 against the frozen
nearest mapping; negative and fractional Q32.32 origins with transparent
outside fill; all 8 EXIF orientations versus the transposed stored pixels;
APNG animation frames, cover APNG (cover index 0), GIF/WebP frames and TIFF
pages; stable `view.viewport` / `view.tile` / `view.scale` / `frame.index`
details; generation; view lifetime after source/runtime close; and the context
budget (`budget.source`/`decoded`/`working`/`output`, ceiling validation,
atomicity, handle reuse).  Its small view fixtures are under
`test/fixtures/view/` (copies of the frozen M6 corpus items).
`examples/dart/bin/qwi_viewport.dart` is the headless viewport/tile renderer.

M6-3 additions are in `test/async_test.dart` (21 tests): sync cache hit/miss
(`FROM_CACHE`, zero decoded/working), source-content/revision keys,
invalidation/clear/budget, executor stale/poll/wait/result, prefetch opt-in
and cache warming, `budget.live_jobs`/`executor.options`/drain, accounting
, shutdown, plus async session probe/render parity, caller-isolate
responsiveness during a 4K job (timer gaps), queued and running cancellation,
A→B→A out-of-order stale suppression, close-during-flip, cache and prefetch
through the session, Dart copy counting and session live-jobs budget.
M6-3 test fixtures include 4K PNG/JPEG images and an alternate 9x7 PNG under
`test/fixtures/view/png/`.

M6-4 additions are in `test/timeline_test.dart` (10 tests): APNG
anim-blend-dispose facts/positions (750 ms, loops 3, t=2249 → frame 4,
iteration 2, local 749, frameLocal 49, 2250 → `timeline.time`); cover APNG
cover exclusion + viewFrameIndex + rendering via view; GIF dispose2
(580 ms, loops 3: 579 → frame 3 iteration 0 local 579 frameLocal 99, 580 →
(0,1,0), 1740 → out of range); GIF optimized infinite (10000 → frame 1,
iteration 22, local 100, frameLocal 40); WebP (700 ms, loops 2, 700 → (0,1,0),
1400 → out of range); static PNG/JPEG/TIFF `timeline.not_animated`;
seekIndex/frame-index mapping and distinct `frame.index` vs `timeline.time`;
deterministic `ImagePlayback` stepping across every APNG frame and loop
boundary; lifetime (source close, shutdown queries, refused create, idempotent
close).  The timeline capability id is appended (40 total).
