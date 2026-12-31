# Dart integration guide — access, lifetime, ownership and errors

This is the English access guide for the pure-Dart `quirewise_image` package
(`bindings/dart`). It covers the pre-existing ABI-1 API plus the appended M6-1
read-only browse surface (content probe, source info, frame/page facts and
thumbnails), the M6-2 view surface (viewport/tile/rational-scale rendering
and context budgets) and the M6-3 asynchronous browse session (worker isolate,
native executor/jobs, cancellation, generations, output cache, prefetch
and accounting), and the M6-4 animation timeline / host-driven playback surface
(APNG/GIF/animated WebP timing, loop positions, seek index and frame rendering).
The native contract is authoritative in
[API.md](API.md), [ABI.md](ABI.md) and [CAPABILITIES.md](CAPABILITIES.md); the
per-format Dart picture is in [DART_CAPABILITIES.md](DART_CAPABILITIES.md).

There is no Flutter dependency, no code generation and no codec library in
Dart: the package talks to the real shared native library and copies values.

## 1. Load the real library

The loader takes an **explicit path** and never searches, never reads an
environment variable and never falls back to another copy:

```dart
import 'package:quirewise_image/quirewise_image.dart';

final runtime = QuirewiseImageRuntime.load(
  libraryPath: r'C:\sdk\bin\quirewise_image_sdk.dll', // or .../libquirewise_image_sdk.so
  // limits: const QuirewiseImageLimits(maxDimension: 4096, maxPixels: 8 << 20),
);
try {
  print(runtime.abiVersion);      // 1
  print(runtime.versionString);   // e.g. 0.5.0
  print(runtime.librarySha256);   // pin this value if you like
  print(runtime.capabilities);    // 40 ids; appended: probe.info, probe.locatable,
                                  // thumbnail, orientation.apply, format.capabilities,
                                  // view, view.scale, view.estimate, view.orientation,
                                  // budget.set, executor, job.cancel, job.generation,
                                  // prefetch, cache, accounting, context.shutdown,
                                  // timeline
  // ...
} finally {
  await runtime.close();
}
```

`load` validates the file step by step: `qwi_abi_version()` (ABI major 1),
`qwi_abi_library_id()` (`quirewise_image_sdk`), every required pre-M6 symbol,
Dart-side structure sizes and then `qwi_abi_check()`. An unreadable path throws
`QuirewiseLibraryLoadException` (`ImageFailure.io`); a wrong library, ABI,
identity, missing required symbol or layout throws
`QuirewiseIncompatibleLibraryException` (`ImageFailure.incompatibleLibrary`,
with `reportedAbi`/`expectedAbi` where known).

### Browse symbols are optional at load time

The M6 browse symbols are appended to ABI major 1. They are resolved **lazily**
on the first browse call, and `qwi_browse_abi_check()` is called once at that
point. A library from before M6 (for example 0.2.0) still loads and every
pre-M6 method keeps working; only browse calls fail, with
`ImageFailure.unsupported` and detail `capability.missing`. If a library
exports the symbols but the browse structures/version do not match, the first
browse call throws `QuirewiseIncompatibleLibraryException` instead of
mis-reading them. Use `runtime.capabilities` to discover support up front.

A Dart binding is 64-bit only; the browse structures are checked against the
ABI-1 sizes (24, 152, 60, 44, 64, 48, 72 bytes) before the native gate runs.

The M6-2 view/budget symbols are resolved lazily in the same way, after the
browse gate: a library that exports the M6-1 browse symbols but not the view
symbols keeps every probe/source/thumbnail call working, while `createView`
and `setBudget` throw `ImageFailure.unsupported` / `capability.missing`.  The
view structures are **not** part of the seven-structure
`qwi_browse_abi_check()` layout gate (it still checks 7 structures / 56-byte
layout); Dart size-checks them itself (40, 72, 72, 88, 64 bytes for
`QwiViewOptions`, `QwiViewRequest`, `QwiViewResult`, `QwiViewCost`,
`QwiBudget`) and every native call validates the struct_size/version headers.
In M6-3 `QwiViewOptions` grew to 40 bytes (cache pointer at 24, uint64
revision at 32); the native gate still accepts a legacy 36-byte struct.

M6-3 resolves 19 further symbols lazily together with the view gate
(`qwi_executor_*`, `qwi_job_*`, `qwi_context_shutdown`,
`qwi_context_accounting`, `qwi_cache_*`).  A library without them keeps
M6-1/M6-2 calls working while the sync executor/cache/accounting wrappers and
`QuirewiseBrowseSession.load` throw `ImageFailure.unsupported` /
`capability.missing`.  Dart size-checks `QwiExecutorOptions` 32,
`QwiCacheOptions` 40, `QwiCacheStats` 120 and `QwiAccounting` 192 bytes.

M6-4 resolves six further symbols lazily after that gate
(`qwi_timeline_create/release/info/frame/at/seek_index`).  A library without
them keeps all earlier calls working while timeline calls throw
`ImageFailure.unsupported` / `capability.missing`.  Dart size-checks
`QwiTimelineInfo` 48, `QwiTimelineFrame` 48 and `QwiTimelinePosition` 64
bytes (refreshed header: `frame_local_ms` replaces a reserved word at 48).

## 2. M6-1 browse API

| Native (`qwi_browse.h`) | Dart public API |
|---|---|
| `qwi_probe_bytes` | `runtime.probe(Uint8List encoded)` → `Future<ImageSourceInfo>` |
| `qwi_source_open_bytes` | `runtime.openInput(Uint8List encoded)` → `Future<ImageInput>` |
| `qwi_source_open_readat` | `runtime.openInputReadAt(totalSize:, readAt:)` → `Future<ImageInput>` |
| `qwi_source_info` | `ImageInput.info()` → `Future<ImageSourceInfo>` |
| `qwi_source_frame_info` | `ImageInput.frameInfo(int index)` → `Future<ImageFrameInfo>` |
| `qwi_source_thumbnail` | `ImageInput.thumbnail(...)` → `Future<ImageThumbnail>` |
| `qwi_source_share` | `ImageInput.shareTo(QuirewiseImageRuntime target)` → `Future<ImageInput>` |
| `qwi_source_release` | `ImageInput.close()` → `Future<void>` (idempotent) |
| `qwi_format_capabilities` | `runtime.formatCapabilities(String format)` → `ImageFormatCapabilities` |
| `QwiSource` | `ImageInput` |
| `QwiSourceInfo` / `QwiFrameInfo` / `QwiThumbnailInfo` | `ImageSourceInfo` / `ImageFrameInfo` / `ImageThumbnail` |

`ImageSource` was already the provenance enum used by `SnapshotDiagnostics`;
the opened browse handle is therefore called **`ImageInput`** in Dart. The
native name `QwiSource` is used throughout the C docs.

### Probe (no pixel decode)

```dart
final info = await runtime.probe(bytes);
switch (info.detect) {
  case ImageDetection.supported:
    print('${info.format}: ${info.storedWidth}x${info.storedHeight} stored, '
        '${info.displayWidth}x${info.displayHeight} display, '
        'orientation ${info.orientation}, frames ${info.frameCount}');
  case ImageDetection.knownUnsupported:
    print('recognised container, no browse path in this build');
  case ImageDetection.unknown:
  case ImageDetection.corrupt:
    print('not a supported image: ${info.detect.name}');
}
```

`probe` classifies by content (file extension is never consulted) and fills
the parse-only facts: canonical `format`, `sequenceKind`, `defaultRole`,
stored/display dimensions, raw EXIF/TIFF `orientation` (0 absent, 1..8),
`orientationApplied` (decoder already returned upright pixels) and
`orientationWillApply` (browse applies the tag), `bitDepth`, `channels`,
`alpha`, `frameCount`, `animationFrameCount`, `pageCount`, `layerCount`,
`hasCover`, `hasEmbeddedThumbnail`, the `flags`/`operations`/`limitations`
bitmasks, `totalBytes`, `contentTag` and `colourPolicy`.

`probe` is context-free and applies no limits: a header-valid 100000×100000
PNG is reported as `supported` with those dimensions; `openInput` then fails
with `ImageFailure.tooLarge` / `limit.dimension` before any pixel allocation.

### Open a source

```dart
final input = await runtime.openInput(bytes);   // bytes copied before the Future returns
try {
  final facts = await input.info();
  for (var i = 0; i < facts.frameCount; i++) {
    final f = await input.frameInfo(i);          // parse-only, never decodes
    print('${f.index} ${f.kind.name} ${f.width}x${f.height} '
        'delay=${f.delayMs} loops=${f.loops} hasLoop=${f.hasLoop}');
  }
  final thumb = await input.thumbnail(boxWidth: 256, boxHeight: 256);
  print('${thumb.width}x${thumb.height} ${thumb.rgba.length} bytes');
} finally {
  await input.close();
}
```

`openInput` accepts only `supported` content. Unknown / known-unsupported /
corrupt / empty input throw `ImageSdkError` with the stable details listed in
§4. `ImageInput.info()` returns the same facts plus the handle-local
`requestedBytes`/`readBytes` counters. `frameInfo` uses the SDK-addressable
frame index space (`0 .. frameCount-1`); an out-of-range index throws
`ImageFailure.outOfRange` with detail `frame.index`.

Frame index mapping (frozen): a static image is index 0 `defaultImage`; a GIF
or animated WebP uses 0..n-1 `animation`; multi-page TIFF uses 0..n-1 `page`
with independent dimensions; PSD/PSB is index 0 `composite` then `layer`;
APNG uses 0..n-1 `animation` when the default image is animation frame 0, and
with a separate cover index 0 is `cover` and animation frames start at 1.
`animationFrameCount` never includes a cover.

### Thumbnails

```dart
final t = await input.thumbnail(
  boxWidth: 256, boxHeight: 256,       // one zero -> square box; both zero -> error
  frame: 0,
  orientation: ImageOrientationPolicy.apply, // default; .stored keeps stored pixels
  requireAlphaExact: false,
);
```

Frozen rules (see [API.md §11.3](API.md)):

* fit on display-oriented dimensions, **never upscaled**: if the image fits in
  the box the output is the image; otherwise `f = min(bw/dw, bh/dh)` and
  `out = max(1, floor(dim*f + 0.5))`;
* NEAREST centre sampling: `src = min(dim-1, floor((2*d + 1)*dim / (2*out)))`;
* only `ImageThumbnailInterpolation.nearest` and
  `ImageColourPolicy.codecRgba8` exist in this revision (no colour management,
  no gamma);
* `ImageThumbnail.source` truthfully says which path ran
  (`fullDecodeSampled`, `reducedDecode`, `embedded`; the M6-1 baseline always
  runs `fullDecodeSampled`), `orientationApplied` says whether the EXIF
  orientation was applied, and `limitations` carries the facts that limit
  exactness (`alphaNotPreserved`, `colourUnmanaged`, `bitDepthReduced`);
* `requireAlphaExact: true` turns "the decoder flattens source alpha" into
  `ImageFailure.unsupported` / `alpha.unsupported`. Without it the flattened
  result is returned but `alphaNotPreserved` is set — never silently dropped.
  Since M6-3, straight RGBA TIFF (ExtraSamples=2) is decoded to straight
  RGBA32 **exact**: pages-3 report `alpha == straight`, no `alphaNotPreserved`
  limitation, and `requireAlphaExact: true` succeeds.  Only RGBA TIFF with
  associated alpha (ExtraSamples=1) keeps the declared flattening limitation
  (`alpha == lost`, `alphaNotPreserved`); GIF transparency is preserved with
  straight alpha since the M6-1b engine fix (an older engine that still
  flattens it reports `alpha == lost`, and the same flags apply).

The returned `ImageThumbnail.raster` is a Dart-owned tight straight RGBA8
`Uint8List`; native buffers are copied and released before the Future
completes. `decodedBytes` / `outputBytes` are the native accounting facts for
this call; Dart copies are not folded into them.

### Positional reader (`readat`)

```dart
final input = await runtime.openInputReadAt(
  totalSize: bytes.length,
  readAt: (int offset, Uint8List destination) {
    // Caller supplies the bytes; must stay valid until the input is closed.
    final n = math.min(destination.length, bytes.length - offset);
    destination.setRange(0, n, bytes, offset);
    return n; // bytes supplied; a short read before totalSize is an IO error
  },
);
```

The reader is called synchronously on the calling isolate (the binding uses a
`NativeCallable.isolateLocal` trampoline and keeps it alive until close). The
library never asks for bytes at or beyond `totalSize`. A short read that ends
before `totalSize` fails with detail `source.short_read` (category IO); a short
read that reaches exactly `totalSize` is EOF. Reader-backed sources report
`readerBacked == true` and `contentTagKnown == false`, and cannot be shared
(`ImageFailure.unsupported` / `source.not_shareable`).

### Share and format capabilities

```dart
final shared = await input.shareTo(otherRuntime);   // copied-byte sources only
final caps = runtime.formatCapabilities('png');     // static per-format record
```

`shareTo` creates an independent handle in the target runtime's context: it
shares the immutable content and parsed facts, has its own counters and keeps
working after the original context is released. `formatCapabilities` returns
the build's static record for a canonical format id (`png`, `apng`, `jpg`,
`gif`, `webp`, `tiff`, `psd`; `jpeg`/`tif` are accepted spellings); an unknown
id throws `ImageFailure.notFound` / `format.unknown`. Per-input facts always
come from `probe`/`info`, never from this table.

## 3. M6-2 view API (viewport / tile / rational scale)

The appended `qwi_view_*` surface renders a requested viewport or tile from a
source into straight RGBA8.  It is read-only and deterministic: nearest
sampling with the frozen geometry below, no filtering, no gamma, no colour
management.  There is **no native region decoder** in this revision: every
render is a full-frame decode followed by a crop/scale map and reports the
`POST_CROP` flag; `NATIVE_REGION` is never set.  Since M6-3 `createView`
accepts an optional `ImageCache` and a caller `revision` token: a full output
can be served from the cache (`FROM_CACHE` set, `decodedBytes`/`workingBytes`
0, `cacheBytes` = stored entry bytes).  M6-2 never reported `FROM_CACHE`.

| Native (`qwi_browse.h`) | Dart public API |
|---|---|
| `qwi_view_create` | `ImageInput.createView({ImageOrientationPolicy orientation = apply, ImageCache? cache, int revision = 0})` → `Future<ImageView>` |
| `qwi_view_release` | `ImageView.close()` → `Future<void>` (idempotent) |
| `qwi_view_estimate` | `ImageView.estimate(ImageViewRequest)` → `Future<ImageViewCost>` |
| `qwi_view_render` | `ImageView.render(ImageViewRequest)` → `Future<ImageViewResult>` |
| `qwi_context_set_budget` | `QuirewiseImageRuntime.setBudget(ImageBudget)` → `Future<void>` |
| `QwiView` / `QwiViewOptions` | `ImageView` / `createView(orientation: …)` (colour is always CODEC_RGBA8, flags 0) |
| `QwiViewRequest` / `QwiViewResult` / `QwiViewCost` / `QwiBudget` | `ImageViewRequest` / `ImageViewResult` / `ImageViewCost` / `ImageBudget` |

### Request and geometry (frozen)

```dart
final view = await input.createView();               // APPLY: display pixels
final result = await view.render(const ImageViewRequest(
  viewportWidth: 64, viewportHeight: 48,
  scaleNumerator: 3, scaleDenominator: 2,            // default 1/1
  originXQ32: q32FromPixels(-3), originYQ32: q32FromPixels(-2),
  frame: 0,                                          // SDK frame/page index
));                                                  // all tile fields 0 = whole viewport
final cost = await view.estimate(/* same request */);
await view.close();
```

`ImageViewRequest` fields: `viewportWidth`, `viewportHeight` (required, > 0),
`tileX`, `tileY`, `tileWidth`, `tileHeight`, `scaleNumerator`,
`scaleDenominator`, `originXQ32`, `originYQ32`, `frame`.  **All four tile
fields zero means "the whole viewport".**  Otherwise the tile must be non-empty
and inside the viewport (`tileX + tileWidth <= viewportWidth`, likewise Y).
`q32FromPixels(num)` / `pixelsFromQ32(int)` convert between pixels and the
signed Q32.32 origin; the geometry uses `floor(origin_q32 / 2^32)` (Dart `>> 32`),
so fractional origin bits never add sub-pixel interpolation (for example
`-3.25` floors to -4).  The full request range is unsigned 32-bit except the
two signed 64-bit origins.

With display dimensions `(dw, dh)` for the chosen orientation policy:

```text
sw = max(1, floor((dw*num + floor(den/2)) / den))       (likewise sh)
viewport pixel (vx, vy):
    sx = floor(origin_x_q32 / 2^32) + vx
    sy = floor(origin_y_q32 / 2^32) + vy
    if 0 <= sx < sw and 0 <= sy < sh:
        dx = min(dw - 1, floor((2*sx + 1) * dw / (2*sw)))
        dy = min(dh - 1, floor((2*sy + 1) * dh / (2*sh)))
        pixel = display RGBA8 pixel (dx, dy)
    else:
        pixel = transparent black (0, 0, 0, 0)
```

Output tile pixel `(ox, oy)` is viewport pixel `(tileX+ox, tileY+oy)`.  A tile
render equals the matching crop of the whole-viewport render **byte for byte**
(verified for split 3x2 grids).  Output is tight top-down straight RGBA8.

Orientation policy lives on the view (it is not per request):
`ImageOrientationPolicy.apply` (default) maps display pixels after EXIF
orientation; `stored` maps the stored raster.  `ImageViewResult.frame` echoes
the request frame; the SDK frame space includes a separate APNG cover at index
0 (animation frames follow, `animationFrameCount` excludes the cover) and TIFF
pages.  Since M6-3 straight RGBA TIFF pages (ExtraSamples=2) are exact; only
associated-alpha TIFF (ExtraSamples=1) keeps the declared limitation.

### Result, flags, counters and generation

`ImageViewResult` has `raster` (`width`, `height`, `rgba`), `frame`, `flags`,
`generation`, `decodedBytes`, `workingBytes`, `outputBytes`, `cacheBytes`, and
`width`/`height`/`rgba` conveniences.  `ImageViewCost` has the same request
geometry: `decodedWidth`/`decodedHeight` (stored decode raster),
`displayWidth`/`displayHeight`, `scaledWidth`/`scaledHeight`,
`outputWidth`/`outputHeight`, `flags`, and the four byte counters.  An
estimate reports the same geometry and path flags as a successful render,
without allocating pixels or decoding.  `estimate.decodedBytes` is a
conservative estimate for decoders whose frames actually decode less: for GIF
optimized frames it reports the full-frame RGBA size (e.g. 384 bytes at 12x8)
while the render reports the smaller actually-decoded raster (e.g. 288 bytes).
`workingBytes`, `outputBytes` and `cacheBytes` match the render; a multi-frame
positional source's estimate reads metadata only.

| flag | getter | M6-3 |
|---|---|---|
| `QWI_VIEW_FLAG_NATIVE_REGION` (1) | `nativeRegion` | never set (no codec region path) |
| `QWI_VIEW_FLAG_POST_CROP` (2) | `postCrop` | always set on a successful render |
| `QWI_VIEW_FLAG_FROM_CACHE` (4) | `fromCache` | set when the output came from the attached `ImageCache` (decoded/working 0, `cacheBytes` = entry bytes) |
| `QWI_VIEW_FLAG_ORIENTATION_APPLIED` (8) | `orientationApplied` | set only when an EXIF transform actually ran (identity orientation or STORED never sets it) |
| `QWI_VIEW_FLAG_SCALED` (16) | `scaled` | set when `sw/sh` differ from `dw/dh` |

`ImageViewResult.decodedBytes` is the full-frame codec raster bytes actually
decoded (the estimate's `decodedBytes` is conservative for GIF optimized
frames, see above), `workingBytes` is `dw*dh*4` (the RGBA8 display raster
staged for the mapping),
`outputBytes` is `width*height*4`.  `cacheBytes` is 0 without a cache or for a
result that is not retained, the stored entry bytes on a stored miss, and the
served entry bytes on a hit.  `generation` starts at 0 for a fresh view and is
bumped by exactly one on **every** `qwi_view_render` call that reaches the view
handle (including a request later refused for `view.*` / `frame.index` /
`budget.*`) and by every current `qwi_executor_submit` on the view; an
`estimate` and a prefetch submit never bump it.  A job result carries the
generation its submit carried and is refused as `job.stale` when a newer
current submit happened.  A first successful render usually reports generation 1.

### Budget (`runtime.setBudget`)

`ImageBudget` fields (all default 0): `maxSourceBytes`, `maxDecodedBytes`,
`maxWorkingBytes`, `maxOutputBytes`, `maxCacheBytes`, `maxLiveJobs`.  `0`
restores that category's default/inherited cap; a non-zero value tightens it
and must be `<=` the context ceiling.  A value above the ceiling fails with
`ImageFailure.outOfRange` and detail `budget.<category>` and changes nothing
(atomic).  View/estimate check the effective caps **before** any full-frame
decode, in the order source → decoded → working → `limit.dimension` /
`limit.pixels` → output; a refused request fails with
`ImageFailure.tooLarge` and detail `budget.<category>`, publishes no pixels and
leaves the view usable for a smaller request or after a later `setBudget`
call.  In M6-3 `cache` caps the output cache bytes and `live_jobs` caps the
count of queued+running executor jobs (exceeding it at submit is `tooLarge` /
`budget.live_jobs`); a context budget `max_cache_bytes` of 0 means "no
context-level cap" in M6-3.  All-zero `ImageBudget.defaults` restores the
defaults.

M6-3 error details appended to this surface: `executor.options` (bad worker
count/queue depth/prefetch value), `budget.live_jobs`, `view.prefetch_disabled`
(prefetch submitted while the executor has prefetch off), `job.stale` (a newer
current request superseded the job), `job.cancelled` (cancelled or shutdown),
`job.not_ready` (result/wait before terminal), `job.timeout` /
`executor.timeout` / `context.timeout` (bounded wait expired) and
`context.closed` (new work after `shutdown`).  A missing async symbol reports
`unsupported` / `capability.missing`.

Error details specific to M6-2 (all `outOfRange` unless noted):

| situation | `detail` |
|---|---|
| viewport width or height 0 | `view.viewport` |
| tile non-empty/inside-viewport rule violated | `view.tile` |
| scale numerator or denominator 0 | `view.scale` |
| frame index outside `0 .. frameCount-1` | `frame.index` |
| budget request refused before decode | `tooLarge`, `budget.source` / `budget.decoded` / `budget.working` / `budget.output` |
| `setBudget` above a hard ceiling | `budget.source` / `budget.decoded` / `budget.working` / `budget.output` / `budget.cache` / `budget.live_jobs` |
| view/budget symbols absent (library has M6-1 browse only) | `unsupported`, `capability.missing` |

Dart rejects negative values for the unsigned request fields with the same
`outOfRange` detail before calling native; a zero scale or zero viewport is
validated natively.  An `ImageOrientationPolicy.unknown` enum value throws
`ArgumentError` before the call.  A closed view/runtime throws `closed` /
`closed.handle`.

## 4. Lifetime, ownership and concurrency

* **Runtime.** One `QuirewiseImageRuntime` owns one native context. `close()`
  is idempotent: it stops accepting work, closes tracked executors and caches,
  closes tracked view handles, timelines, projects, snapshots and inputs, then
  releases the context. Any operation after close throws `ImageSdkException` with code
  `ImageFailure.closed`. `runtime.shutdown(timeoutMs)` asks the native context
  to stop: it cancels queued/running jobs and refuses all new work (source
  open, view create, timeline create, executor/cache create, submit, render →
  `closed` / `context.closed`); wait/poll/result/cancel/release and
  `accounting()` stay usable. `shutdown` returns false when the bounded
  drain timed out and can be called again.
* **Source (`ImageInput`).** Context-owned. `close()` is idempotent and every
  later call throws `ImageFailure.closed` (`closed.handle`). Closing the
  runtime closes every source it still tracks. `shareTo` handles belong to the
  target runtime and are independent.
* **View (`ImageView`).** Context-owned, created by `ImageInput.createView`.
  A view keeps the source's immutable content alive: closing the input (or its
  runtime) does not invalidate an open view. `close()` is idempotent; later
  calls throw `ImageFailure.closed` (`closed.handle`). Closing the runtime
  closes every view it still tracks (before its inputs). A view handle cannot
  be shared into another runtime. M6-3 adds `ImageInput.createView(cache: …,
  revision: …)`; the cache must belong to the same runtime.
* **Cache / executor / job.** `ImageCache`, `ImageExecutor` and `ImageJob` are
  context-owned native handles with idempotent `close()`. `ImageJob.result()`
  returns a fresh Dart copy on success; on stale/cancelled/failed it throws
  and yields no pixels. Jobs hold their view/source references until the job
  itself is closed. Closing a runtime closes its executors (cancelling jobs)
  then caches then views/inputs. `executor.drain(timeoutMs)` waits on native
  workers; `job.wait(timeoutMs)` returns the terminal state or null on
  timeout.
* **Async session (`QuirewiseBrowseSession`).** A Dart session owns a worker
  isolate with its own `QuirewiseImageRuntime` context, native executor and
  one output cache. It is independent of the caller's sync runtime/context.
  `close()` is idempotent: it immediately fails every outstanding job with
  `cancelled` / `job.cancelled` (no pixels can arrive later), stops accepting
  new work, and asks the worker to `shutdown(timeoutMs)` (cancel + drain
  bounded by `closeTimeoutMs`), then releases handles and stops the worker
  isolate. A second `close()` returns the same completed future. After close
  every session call throws `closed` / `closed.handle`.
* **Inputs.** `openInput` copies the bytes before its Future returns; a caller
  may reuse or overwrite its buffer immediately. A `readat` reader is the only
  borrowed input: it must stay valid and unchanged until `close()`.
  `QWI_SOURCE_OPEN_BORROW` is not exposed by Dart.
* **Outputs.** Every `Raster`, `ImageThumbnail.rgba` and encoded output is a
  Dart-owned `Uint8List` copy. Native buffers are released immediately after
  the copy; no native pointer escapes the package. Returned thumbnails and
  view tiles survive source/view/runtime close.
* **Counters.** `requestedBytes`/`readBytes` are handle-local counters of the
  input reader. They are not process memory or cache accounting. Dart-side
  copies are separate and are not included.
* **Threading.** A native context is single-threaded. The per-runtime sync
  wrappers (M6-1/M6-2 `probe`, `openInput`, `render`, `estimate`, `setBudget`,
  the M6-4 timeline calls and the new sync
  `ImageCache`/`ImageExecutor`/`ImageJob` wrappers) call
  native synchronously on the calling isolate inside Future-returning
  functions; do not use one runtime from several isolates concurrently.
  `QuirewiseBrowseSession` is the async surface: every browse/view call goes
  to the worker isolate that owns the context; the caller isolate only
  exchanges messages and never blocks on a native decode (measured 4K timer
  gap 16 ms, see evidence). The caller-side per-view sequence and the native
  view generation both enforce newest-wins. The native executor's own
  worker threads do the decodes.
* **Budget.** `setBudget` mutates the runtime's native context, so it affects
  every view of that runtime (and is reset with an all-zero `ImageBudget`). A
  refused request publishes nothing and leaves the view usable.
* **Deterministic cleanup.** Always `await input.close()` and
  `await runtime.close()` (or `await session.close()`) in `finally` blocks.
  Handles are freed by their owning context even if a caller forgets, but
  relying on context release keeps memory visible.

## 5. Error map

`ImageSdkException` is the common interface (`code`, `operation`, `message`,
`detail`). Native failures are `ImageSdkError` with the native status
(`status`, `statusName`) and the stable `detail` token. Loader failures are
`QuirewiseLibraryLoadException` / `QuirewiseIncompatibleLibraryException`.

`ImageFailure` (append-only): `incompatibleLibrary`, `malformed`, `unsupported`,
`outOfRange`, `tooLarge`, `cancelled`, `closed`, `missingDialect`,
`fidelityLoss`, `io`, `internal`, `invalidArgument`, `memory`, `state`,
`notFound`, then the M6 appended `stale` (status 15) and `timeout` (status 16).
The appended statuses keep distinct `ImageFailure` values even though their
native category is an existing one; they are produced by the M6-3 job API, not
by M6-1 calls.

| Situation | `code` | `detail` |
|---|---|---|
| probe: unknown content | — (`detect == unknown`) | — |
| `openInput`: unknown content | `unsupported` | `probe.unknown_format` |
| `openInput`: recognised but no browse path | `unsupported` | `probe.known_unsupported` |
| `openInput`: recognised invalid/truncated/zero-dim | `malformed` | `probe.corrupt` |
| `openInput`: zero-length input | `malformed` | `input.empty` |
| parsed dims/pixels exceed the context limits | `tooLarge` | `limit.dimension` / `limit.pixels` |
| thumbnail box both zero | `outOfRange` | `thumbnail.box` |
| frame index out of range (also negative via Dart) | `outOfRange` | `frame.index` |
| alpha not preserved and `requireAlphaExact: true` | `unsupported` | `alpha.unsupported` |
| share of a readat source | `unsupported` | `source.not_shareable` |
| readat supplied too few bytes before `totalSize` | `io` | `source.short_read` |
| unknown format id in `formatCapabilities` | `notFound` | `format.unknown` |
| view: zero viewport / invalid tile / zero scale | `outOfRange` | `view.viewport` / `view.tile` / `view.scale` |
| view: frame index out of range (also negative via Dart) | `outOfRange` | `frame.index` |
| view request exceeds an effective cap | `tooLarge` | `budget.source` / `budget.decoded` / `budget.working` / `budget.output` |
| `setBudget` above a hard ceiling | `outOfRange` | `budget.source` / `budget.decoded` / `budget.working` / `budget.output` / `budget.cache` / `budget.live_jobs` |
| use of a closed handle/runtime | `closed` | `closed.handle` |
| browse, view, M6-3 async or M6-4 timeline symbols absent in the loaded library | `unsupported` | `capability.missing` |
| unsupported enum value (native) | `invalidArgument` | `argument.enum` |
| job superseded by a newer current submit on its view | `stale` | `job.stale` |
| job cancelled (queued/running cancel) or context shutdown | `cancelled` | `job.cancelled` |
| job submission over `maxLiveJobs` / queue caps | `tooLarge` | `budget.live_jobs` |
| invalid executor worker/queue/prefetch value | `outOfRange` | `executor.options` |
| prefetch submitted while the executor has prefetch off | `unsupported` | `view.prefetch_disabled` |
| new work after `runtime.shutdown` | `closed` | `context.closed` |
| bounded wait timeout (job/executor/context) | `timeout` | `job.timeout` / `executor.timeout` / `context.timeout` |
| result requested before a job is terminal | `state` | `job.not_ready` |
| timeline on a static/TIFF/cover-only source | `unsupported` | `timeline.not_animated` |
| timeline position negative or at/after total duration | `outOfRange` | `timeline.time` |
| timeline animation index out of range (also negative via Dart) | `outOfRange` | `frame.index` |

Dart-side argument checks throw `ImageSdkError(outOfRange)` for
`frame.index`/`thumbnail.box`/`view.*` where a native value cannot be
represented (negative indices/sizes); `ImageFailure` codes and details are
stable tokens, not message text. Existing editing calls keep their earlier
mapping (`png.bit_depth`, `crop.out_of_bounds`, `encode.jpeg.alpha_not_opaque`, …).

## 6. Examples and tests

All examples are pure Dart and take `--lib <native-library>` (or `QWI_LIBRARY`)
explicitly:

```bash
cd examples/dart
dart pub get

# M6-1: probe/info and static per-format capability dump
dart run bin/qwi_inspect.dart --lib <dll> info ../../tests/fixtures/jpeg-exif-orient6-4x3.jpg
dart run bin/qwi_inspect.dart --lib <dll> --json caps png jpg gif tiff

# M6-1: thumbnails (individual PNGs and an optional contact sheet)
dart run bin/qwi_thumbnails.dart --lib <dll> --out out/thumbs \
  --box 256x256 --grid out/contact.png \
  ../../tests/fixtures/sample-3x2.png ../../tests/fixtures/jpeg-exif-orient6-4x3.jpg

# M6-2: viewport/tile/rational-scale renderer (whole viewport, one tile, or
# an even tile grid with a byte-for-byte stitch check)
dart run bin/qwi_viewport.dart --lib <dll> --out out/view \
  --scale 3/2 --origin -3,-2 --viewport 64,48 \
  ../../tests/fixtures/jpeg-exif-orient6-4x3.jpg
dart run bin/qwi_viewport.dart --lib <dll> --out out/view \
  --scale 3/2 --origin -3.5,0.75 --viewport 37,29 --split 3x2 \
  $CORPUS/png/rgba-large-257x193.png
dart run bin/qwi_viewport.dart --lib <dll> --out out/view --json \
  --frame 1 --orientation stored --viewport 20,20 \
  ../../bindings/dart/test/fixtures/view/tiff/pages-3.tif
dart run bin/qwi_viewport.dart --lib <dll> --out out/view \
  --budget-working 1000 ../../bindings/dart/test/fixtures/view/png/rgba-large-257x193.png
  # refused: budget.working (exit 1, no output written)

# M6-3: async browse session replaying a JSON workload manifest
# (open / view / switch / request(pan, zoom) / prefetch / cancel / await / close)
dart run bin/qwi_browse_workload.dart --lib <dll> \
  --manifest workloads/sample_workload.json --out out/workload.json

# M6-4: timeline / frame walker (positions, seekIndex, --step-ms host clock,
# optional PNG frames through the public view API)
dart run bin/qwi_frames.dart --lib <dll> --positions 0,99,100,300,750,1500,2249,2250 \
  --step-ms 50 ../../bindings/dart/test/fixtures/view/apng/anim-blend-dispose-8x6.png
dart run bin/qwi_frames.dart --lib <dll> --json --out out/frames \
  ../../bindings/dart/test/fixtures/view/apng/cover-plus-anim-8x6.png \
  ../../bindings/dart/test/fixtures/view/tiff/pages-3.tif

# pre-existing editor and lessons keep working
dart run bin/qwi_editor.dart --lib <dll> demo --out-dir out/demo
dart run lessons/lesson_01_verify_runtime.dart --lib <dll>
```

The real-library Dart tests run with the environment described in
[bindings/dart/README.md](../bindings/dart/README.md) and
[tests/scripts/run_dart_tests.sh](../tests/scripts/run_dart_tests.sh). The M6
browse tests are in `bindings/dart/test/browse_test.dart`; the M6-2 view
tests are in `bindings/dart/test/view_test.dart` (15 tests: identity/estimate,
split-tile byte identity, rational scales, negative/fractional origins,
all 8 EXIF orientations, APNG cover/animation and TIFF pages, range details,
generation, lifetime, context budget).  Their view fixtures live under
`bindings/dart/test/fixtures/view/` (small copies of the M6 corpus items plus
the M6-3 4K PNG/JPEG and an alternate 9x7 PNG for content-change tests).
The M6-3 cache/executor/accounting/shutdown tests and the async session tests
are in `bindings/dart/test/async_test.dart` (21 tests).  The M6-4 timeline
tests are in `bindings/dart/test/timeline_test.dart` (10 tests: frozen APNG /
GIF / WebP timing points, cover exclusion, animated index → view frame
mapping, static/TIFF `timeline.not_animated`, seekIndex/frame.index vs
timeline.time, deterministic playback across loop boundaries, lifetime).
The complete M6-4 real-library suite is **126 tests** (58 baseline + 22 M6-1 + 15 M6-2 + 21 M6-3 + 10 M6-4).

## 7. What the Dart binding does not do (M6-4)

* No pixel decoding in Dart: only native calls and copies.
* No frame-rate scheduler or internal playback clock: `ImageTimeline` is a
  read-only timing plan and the host calls `positionAt`; `ImagePlayback` is
  only a deterministic integer-ms helper. No timeline editing, no timeline
  over TIFF pages/static/cover-only sources, and no timeline handle in the
  async `QuirewiseBrowseSession`. No background polling outside a session's
  short 1 ms job-state timer.
* The async session accepts encoded bytes only: it does not wrap
  `openInputReadAt` reader-backed sources, cross-runtime `shareTo` handles or
  the synchronous runtime's handles. Existing previews (`openPreview`) remain
  the pre-M6 read path.
* No native region decoding: every view decodes the full frame and crops /
  scales (POST_CROP always; NATIVE_REGION never reported). `FROM_CACHE` only
  appears on an output-cache hit; the cache stores complete view results (not
  per-tile regions) and is per-session, in-memory only. Reader-backed sources
  are never cached.
* No filesystem or format handling by the package: read/write bytes yourself.
* No colour management, no ICC/gamma: output is codec sample RGBA8, marked
  `colourUnmanaged`. View resampling is the frozen nearest mapping only.
* No upscale for thumbnails (thumbnail fit is down-only); a view's rational
  scale may enlarge (`SCALED`). No filters beyond NEAREST, no
  embedded/reduced-scale thumbnail path is claimed unless
  `ImageThumbnail.source` says it actually ran.
* No alpha restoration for associated-alpha TIFF (ExtraSamples=1): it still
  reports the declared `alphaNotPreserved` limitation and view output carries
  the same flattened pixels. Since M6-3 straight RGBA TIFF (ExtraSamples=2)
  is exact straight RGBA32 and `requireAlphaExact: true` succeeds.
* Cancellation is cooperative, not preemptive. A queued job is cancelled
  immediately; a running job stops at the decoder's next poll boundary
  (APNG/GIF per frame inline; WebP at the WebP boundary; static PNG/JPEG/TIFF
  only before/after a decode chunk). In our M6-3 async measurements the
  end-to-end cancel latency (call to cancelled result future) was ~14–16 ms
  for APNG/WebP and for the GIF/TIFF samples that were caught running, ~77–94 ms
  for a 4K JPEG and ~173–208 ms for a 4K PNG across runs; a few GIF/TIFF attempts
  completed before cancel was observed. These numbers include worker
  hand-off and timer scheduling and are in `c/m6-3-async-dump.json`. A job
  never delivers partial pixels; its `result` completes with `cancelled` /
  `job.cancelled`.
* The executor never preempts a running decoder beyond the above; a
  `shutdown`/`close` timeout returns false and may leave native workers busy
  until their next cancellation boundary. Dart's `QuirewiseBrowseSession`
  then closes locally and stops waiting.

## 8. M6-3 asynchronous browse session

Use `QuirewiseBrowseSession` when browsing should not block the caller
isolate. It is a Dart-level worker-isolate design on top of the M6-3 native
executor/cache API:

```dart
final session = await QuirewiseBrowseSession.load(
  libraryPath: r'C:\sdk\bin\quirewise_image_sdk.dll',
  options: const BrowseSessionOptions(
    workers: 2, queueDepth: 8, prefetch: false, cacheBudget: 32 << 20),
);
try {
  final input = await session.openInput(bytes);       // parse + info in worker
  final view = await session.createView(input, revision: 3); // cache attached
  final job = await view.submit(const ImageViewRequest(
      viewportWidth: 800, viewportHeight: 600,
      scaleNumerator: 1, scaleDenominator: 2));
  job.cancel();                                        // control message only
  try {
    final result = await job.result;                   // cancelled / stale / ...
  } on ImageSdkException catch (e) { /* e.code.name, e.detail */ }
  final ImageAccounting acc = await session.accounting();
  final ImageCacheStats cs = await session.cacheStats();
  print('${session.dartCopyBytes} Dart copy bytes; native decodeCalls=${acc.decodeCalls}');
} finally {
  await session.close();                               // idempotent
}
```

`BrowseSessionOptions`: `workers` (native worker threads, 1..64),
`queueDepth` (1..4096), `prefetch` (**false by default**), `cacheBudget` (0 =
cache disabled), `cacheMaxEntries`, `cacheMaxEntryBytes`, `maxLiveJobs`
(0 = inherit; queued+running jobs count) and `closeTimeoutMs` (default 5000).
Invalid executor counts throw `outOfRange` / `executor.options` at load;
over-cap submission throws `tooLarge` / `budget.live_jobs`.

What runs where:

* The session owns **one worker isolate** with its own
  `QuirewiseImageRuntime` context (one native context, used only by that
  worker), one `ImageExecutor` and one `ImageCache`. No native pointer ever
  crosses an isolate boundary.
* Every session call is a command message: `probe`, `formatCapabilities`,
  `openInput`, `BrowseInput.refreshInfo`/`frameInfo`/`thumbnail`,
  `createView`, `estimate`, `submit`, `poll`, `cancel`, `setPrefetch`,
  `setBudget`, `accounting`, cache helpers, `close`.
* The worker isolate's event loop never calls a blocking native wait for
  jobs. It polls unfinished jobs with non-blocking `qwi_job_poll` on a 1 ms
  timer, so cancel/close control messages are handled while native worker
  threads decode. `session.drain(timeoutMs)` is a caller-side wait for zero
  outstanding jobs.
* Pixel outputs of the legacy path are sent back as `TransferableTypedData`
  and materialised as Dart-owned `Uint8List`. `session.dartCopyBytes` /
  `dartCopyCount` count delivered pixel outputs of that path; `dartInputBytes`
  counts encoded bytes sent to the worker for probe/open. These Dart-side
  counters are **not** part of the native accounting. An owned submission
  (`submitOwned`) sends only the native raster address, data address, size
  and metadata; it does not increment the copy counters.

Main caller API (all Future-returning): `probe(bytes)`,
`formatCapabilities(format)`, `openInput(bytes) → BrowseInput`,
`createView(input, {orientation, revision}) → BrowseView`,
`setPrefetch(bool)`, `setBudget(ImageBudget)`, `accounting()`, `cacheStats()`,
`clearCache()`, `setCacheBudget(int)`, `invalidateSource(contentTag)`,
`invalidateRevision(revision)`, `drain({timeoutMs})`, `close({timeoutMs})`.
`BrowseInput`: `info`, `refreshInfo()`, `frameInfo(index)`,
`thumbnail(...)`, `close()`. `BrowseView`: `estimate(req)`,
`submit(req, {prefetch = false}) → BrowseJob`,
`submitOwned(req, {prefetch = false}) → BrowseOwnedJob`, `render(req)`,
`close()`.
`BrowseJob`: `result` Future, `cancel()`, `poll()`, `terminalState`,
`prefetch`, `seq`, `id`.
`BrowseOwnedJob`: `result` Future of `OwnedImageViewResult`, `cancel()`,
`poll()`, `terminalState`.

### Owned raster results (zero-copy)

`BrowseOwnedJob.result` completes with an `OwnedImageViewResult` whose RGBA8
pixels stay in native memory; `rgba` is a zero-copy `Uint8List` view and the
Dart copy counters do not move. Call `dispose()` once done: it is idempotent
and releases the native raster; a `Finalizer` attached to the `rgba` view is
the fallback when the wrapper and view become unreachable. After `dispose()`
the `rgba` getter throws `StateError`, metadata getters stay readable and
`rasterAddress` is 0. `session.close()` fails still-pending owned jobs with
`ImageFailure.cancelled`; stale/superseded/closed/discarded results are
released exactly once. The release entry point does not depend on the native
context, so a delivered result may still be read and disposed after the
session is closed. The path requires a library exporting
`qwi_job_result_owned`/`qwi_raster_data`/`qwi_raster_release`; with a
pre-owned library that exports the complete required ABI 1 set but lacks those
three symbols, `submitOwned` fails with `ImageFailure.unsupported` detail
`view.result.owned_unavailable` while `submit`/`render` keep working. The
published 0.4.0 native library is rejected earlier at load because it lacks
the required `rotate_angle` exports.

```dart
final BrowseOwnedJob ownedJob = await view.submitOwned(request);
final OwnedImageViewResult r = await ownedJob.result;
try {
  hash(r.rgba);                 // zero-copy native pixels
} finally {
  r.dispose();                  // release once; idempotent
}
```

### Generation and newest-wins (stale suppression)

The native view generation starts at 0. Every `qwi_view_render` reaching the
handle bumps it by one (as in M6-2), and every **current**
`qwi_executor_submit` on the view bumps it by one and carries the new
generation. A **prefetch** submit never bumps it and carries the current
generation. On top of that the Dart session assigns a per-view sequence
synchronously inside `BrowseView.submit` (before its first `await`) for
current requests. A newer current submit therefore supersedes every earlier
current job on that view **immediately at the caller**; a prefetch becomes
stale as soon as a later current submit happens on its view. When a worker
result message arrives, the session checks the sequence again:

* superseded → the job's `result` fails with `stale` / `job.stale`; no
  `ImageViewResult` and no pixels are delivered (the Dart copy counters do not
  move);
* cancelled / closed → `cancelled` / `job.cancelled`;
* newest current and succeeded → the Dart-owned result is delivered exactly
  once.

A fast later job may complete at the native worker while a slow earlier job
is still running; that is normal out-of-order completion. If a third request
came after the fast one before its result was delivered, even the fast job's
`result` is stale — the test `A→B→A` verifies that B's worker terminal state
was `succeeded` (`terminalState`) while `await b.result` threw stale, and the
final A succeeded.

`stale`, `cancelled` and failure are the only outcomes for a stale/cancelled
job; `job.result` never returns partial pixels.

### Output cache, revision and invalidation

`ImageInput.createView(cache: cache, revision: n)` (sync path) or
`session.createView(input, revision: n)` (session always attaches its own
cache) makes a view cache-aware. A successfully rendered full result is
stored keyed by the source `contentTag` (byte content identity), view
orientation and request geometry and the caller revision token. A later
identical request on a view with the same cache and revision is served from
the cache: `flags` includes `FROM_CACHE`, `decodedBytes` and `workingBytes`
are 0, `cacheBytes` is the entry's bytes, and `generation` still advances.
A job submitting such a request returns the same from-cache result.

* New bytes at the same path/dimensions have a different `contentTag`, so the
  old entry is never served (verified: `rgba-pattern-9x7.png` vs
  `rgba-pattern-9x7-alt.png`).
* A different caller `revision` is a different key (miss), not a hit.
* `invalidateSource(contentTag)`, `invalidateRevision(revision)`,
  `clearCache()` and `setCacheBudget(0)` / new budget, `cacheStats()` exist
  on the session and the sync `ImageCache`. Counters are cumulative;
  `clearCache` drops entries/bytes but keeps counters and `peakBytes`.
  `setCacheBudget(0)` disables retention (output still renders with
  `cacheBytes == 0`).
* Prefetch (opt-in via `BrowseSessionOptions.prefetch` or
  `session.setPrefetch(true)`) warms the cache without bumping the
  generation; a later current render of the same request is `FROM_CACHE`.
  Submitting prefetch while disabled throws `unsupported` /
  `view.prefetch_disabled`. Prefetches are counted by the live-jobs budget
  and are cancelled eagerly when queued behind a later current submit.
* Reader-backed sources (`openInputReadAt`) are never cached; the async
  session only accepts encoded bytes.
* Cache entries live in native memory in the session context only; there is
  no disk persistence.

### Cancellation granularity (per format)

`BrowseJob.cancel()` sends one control message and returns immediately; the
worker calls the native atomic `qwi_job_cancel`. A **queued** job becomes
`cancelled` immediately (the test waits for state `queued`, calls cancel and
gets `cancelled` / `job.cancelled` in a few milliseconds while the only
worker is busy with a 4K decode). A **running** job is cooperative: the
decoder aborts at its next cancellation poll.

* APNG / GIF animation frame loops: poll inline per frame; cancellation is
  handled during the loop (measured ~15–16 ms end-to-end for those samples
  cancelled while running; some fast attempts completed first).
* Animated WebP: abort at the WebP boundary between rows/frames (~15–16 ms
  measured end-to-end).
* Static PNG / JPEG / TIFF: cancellation is observed before/after a decode
  chunk, so a running cancel can wait up to roughly one decode chunk. Our
  Dart async session measured end-to-end ~76–109 ms for a 4K JPEG and
  ~173–208 ms for a 4K PNG across runs (including worker hand-off and timer
  scheduling);
  a TIFF page caught running was cancelled in ~15–17 ms, while fast attempts
  completed before cancel was observed. Exact samples are in
  `c/m6-3-async-dump.json`.
* `session.close()` / `runtime.shutdown(timeoutMs)` cancel queued and running
  jobs and bound their wait with the timeout; they can return `false` with
  workers still finishing a decoder, in which case Dart's session is closed
  locally and no late result can be delivered.

### Accounting (`ImageAccounting`)

`session.accounting()` returns the worker context's native counters:

* byte categories, each live / peak: `source`, `decoded`, `working`,
  `cache`, `output`, `jobMetadata`;
* counters: `cacheHits`, `cacheMisses`, `cacheEvictions`, `decodeCalls`,
  `copyCalls` (native copies; not Dart copies);
* `scratchPeakBytes` and `flags`; `scratchUnknown` is true when
  `flags & 1`, then `scratchPeakBytes == -1` (UINT64_MAX, "not tracked").

These are native context byte/counter categories, not process RSS. Cache hit
does not increment `decodeCalls`; a live job handle contributes to
`jobMetadataLive`; cache hits contribute to `cacheLive`; after a successful
render the delivered Dart buffer is not a native live output (it is a Dart
copy). Dart adds `dartCopyBytes`/`dartCopyCount` (pixel outputs) and
`dartInputBytes` (encoded inputs) separately; they are not included in any
native category. `runtime.accounting()` is the sync counterpart.

### Session/context close

`session.close({timeoutMs})` is idempotent. It synchronously fails all
outstanding job futures with `cancelled` / `job.cancelled` (no pixels can be
delivered), rejects new operations with `closed` / `closed.handle`, sends a
shutdown to the worker (`qwi_context_shutdown(timeoutMs)`), releases
executor/cache/views/inputs/context and stops the worker isolate. A result
message that arrives after close is ignored. The second `close()` returns the
same completed future and is harmless.

## 9. M6-4 animation timeline (host-owned clock)

The appended `qwi_timeline_*` symbols add a read-only timing plan over an
animated source.  The library **never runs a timer or a clock**: the host
passes elapsed playback time in milliseconds to `positionAt`; the caller owns
the clock.  `ImagePlayback` is a tiny deterministic helper that only advances
an integer elapsed-ms clock when the host calls `advance`.

| Native (`qwi_browse.h`) | Dart public API |
|---|---|
| `qwi_timeline_create` | `ImageInput.timeline()` → `Future<ImageTimeline>` |
| `qwi_timeline_release` | `ImageTimeline.close()` (`Future<void>`, idempotent) |
| `qwi_timeline_info` | `ImageTimeline.info()` → `Future<ImageTimelineInfo>` |
| `qwi_timeline_frame` | `ImageTimeline.frame(animationIndex)` → `Future<ImageTimelineFrame>`; `frames()` convenience |
| `qwi_timeline_at` | `ImageTimeline.positionAt(timeMs)` → `Future<ImageTimelinePosition>` |
| `qwi_timeline_seek_index` | `ImageTimeline.seekIndex(animationIndex)` → `Future<ImageTimelinePosition>` |
| `QwiTimeline` | `ImageTimeline` (context-owned) |

```dart
final input = await runtime.openInput(bytes);
final timeline = await input.timeline();        // static/TIFF → unsupported/timeline.not_animated
try {
  final ImageTimelineInfo info = await timeline.info();
  // frameCount = real animation frames (a separate APNG cover is excluded)
  // hasLoop/loops (hasLoop && loops == 0 = infinite), totalDurationMs
  final List<ImageTimelineFrame> frames = await timeline.frames();
  final ImageTimelineFrame f = frames[2];
  final ImageTimelinePosition p = await timeline.positionAt(2249);
  final ImageTimelinePosition start = await timeline.seekIndex(2); // frame 2, iteration 0
  final view = await input.createView();
  final r = await view.render(ImageViewRequest(
      viewportWidth: input.info.displayWidth, viewportHeight: input.info.displayHeight,
      frame: f.viewFrameIndex));                  // view frame index, not animation index for cover APNG
} finally {
  await timeline.close();
}
```

### Value semantics (M6-4 refreshed header c2710cf)

* `ImageTimelineInfo`: `frameCount` (animation frames only; cover excluded;
  >= 1), `hasLoop`, `loops` (`hasLoop && loops == 0` = infinite),
  `totalDurationMs` (sum of all animation frame delays = one iteration).
  `isInfinite` and `iterationCount` are Dart conveniences
  (`iterationCount == null` for infinite, 1 when `hasLoop` is false).
* `ImageTimelineFrame`: `frameIndex` (animation index 0..n-1), `delayMs`,
  `startMs` (offset within one iteration), `viewFrameIndex`.
  **View mapping:** `viewFrameIndex = animationIndex + (hasCover ? 1 : 0)`
  for a source with a separate cover (APNG with a default image); otherwise
  `viewFrameIndex == animationIndex`.  Render a timeline frame through the
  ordinary view with `ImageViewRequest.frame = viewFrameIndex`.  A separate
  cover is frame index 0 in the view/frameInfo space but is not a timeline
  animation frame.
* `ImageTimelinePosition`: `frameIndex` (animation index), `frameDelayMs`,
  `iteration` (zero-based loop), **`localMs` = time since the iteration's
  start (`0 .. totalDurationMs-1`)**, `frameStartMs` (frame offset within one
  iteration), `iterationStartMs` (absolute time at which this iteration
  started), and **`frameLocalMs` = localMs - frameStartMs**
  (`0 .. frameDelayMs-1`, time within the frame).  The refreshed header's
  example: APNG 750 ms at t=2249 → frame 4, iteration 2, localMs 749,
  frameStartMs 700, frameLocalMs 49, iterationStartMs 1500.  `animationFrame`
  is an alias for `frameIndex`.

### Boundary and loop rules

* Boundaries start the next frame / next iteration: t = a frame's end time is
  that next frame's local 0; t = iteration duration starts frame 0 of the next
  iteration.  `seekIndex(i)` is the start of animation frame i in iteration 0:
  `frameIndex=i`, `iteration=0`, `localMs=startMs[i]`, `frameLocalMs=0`,
  `iterationStartMs=0`, `frameDelayMs=delay[i]`.
* `hasLoop = 1, loops = 0` is infinite and wraps for any uint64 time.
  `hasLoop = 1, loops = N` allows iterations 0..N-1 and rejects
  `timeMs >= N * totalDurationMs` with `outOfRange` / `timeline.time`.
  `hasLoop = 0` is one play only.  The 64-bit product is overflow-checked.
* If all delays are zero the total is 0: only t=0 is valid (frame 0,
  iteration 0); any time > 0 is `outOfRange` / `timeline.time`.
* Errors are distinct: static/TIFF/cover-only creation →
  `unsupported` / `timeline.not_animated` (no handle); finite time at/after
  the end → `outOfRange` / `timeline.time`; animation index outside
  `0..frameCount-1` → `outOfRange` / `frame.index` (also for negative Dart
  arguments); a closed timeline/runtime → `closed` / `closed.handle`.
* `ImageTimeline` holds a reference to its source's immutable content: it
  stays valid after the input is closed.  An `ImageTimeline` is context-owned;
  closing the runtime closes it.  After `runtime.shutdown()` the queries
  `info`/`frame`/`positionAt`/`seekIndex`/`frames` still work, while creating a
  new timeline returns `closed` / `context.closed`.
* `ImageTimeline.close()` is idempotent; later queries throw `closed` /
  `closed.handle`.  Timing value objects are Dart values and stay valid after
  close.
* `ImagePlayback(timeline)`: `elapsedMs`, `position()`, `advance(deltaMs)`
  (non-negative ms; updates the clock and returns the position), `reset()`.
  It creates no timer/thread; a finite timeline throws `timeline.time` when
  advanced at/past its end.  `examples/dart/bin/qwi_frames.dart --step-ms N`
  shows a deterministic stepped clock across frame/loop boundaries.

### Frozen timing points (official M6-4 DLL tests)

| source | frames / delays | total / loops | positions (frame, iteration, localMs, frameLocalMs) |
|---|---|---|---|
| APNG `anim-blend-dispose-8x6.png` | 5: 100,200,300,100,50 ms | 750 ms, loops 3 | 0→(0,0,0,0); 99→(0,0,99,99); 100→(1,0,100,0); 300→(2,0,300,0); 750→(0,1,0,0); 1500→(0,2,0,0); 2249→(4,2,749,49); 2250→`timeline.time` |
| APNG `cover-plus-anim-8x6.png` | animation 2: 200,300 ms; view indexes 1,2 (cover excluded) | 500 ms, loops 1 | 0→(0,0,0,0); 200→(1,0,200,0); 500→`timeline.time` |
| GIF `anim-12x8-dispose2.gif` | 4: 80,160,240,100 ms | 580 ms, loops 3 | 579→(3,0,579,99) (`frameStartMs=480`, `iterationStartMs=0`); 580→(0,1,0,0) (`iterationStartMs=580`); 1740→`timeline.time` |
| GIF `anim-12x8-optimized.gif` | 4: 60,120,180,90 ms | 450 ms, hasLoop=1 loops=0 infinite | 10000→(1,22,100,40); wraps for any uint64 time |
| WebP `anim-12x8-lossless.webp` | 4: 70,140,210,280 ms | 700 ms, loops 2 | 700→(0,1,0,0); 1400→`timeline.time` |
| TIFF `pages-3.tif` | 3 independent pages (6x4, 3x5, 8x2) | — | `input.timeline()` → `unsupported` / `timeline.not_animated`; pages are read through the view/frameInfo frame space, not a timeline |
| static PNG/JPEG | 1 frame | — | `unsupported` / `timeline.not_animated` |

Playback simulation in `timeline_test.dart` steps an `ImagePlayback` clock from
0 to 2249 ms across every APNG frame and both loop boundaries, then expects
2250 ms to throw `timeline.time`.  APNG blend/dispose and separate-cover
composition, GIF straight-alpha disposal frames, WebP lossless frames, and
TIFF pages are verified pixel-exact against the frozen references through the
public view/timeline path (`c/m6-4-frame-dump.json` + `c/m6-4-frame-rgba/`,
oracle `oracle_view.py`).  GIF straight alpha (M6-1b), APNG straight-alpha
OVER composition, and WebP lossless exactness are unchanged; M6-3's
ExtraSamples=2 TIFF straight-RGBA exactness still applies.  M6-4 adds no new
cancellation surface: async cancellation remains cooperative at the decoder
poll boundary as described in §8.
