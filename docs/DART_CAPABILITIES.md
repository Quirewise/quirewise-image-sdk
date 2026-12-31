# Dart capabilities — per format, split by access path

The Dart package exposes several access paths with different scope (editing,
browse, view, async session and timeline).  Use the right column for your
task; a cap in one path is not a promise for the other.

| Path | Entry points | What it is for |
|---|---|---|
| **Editing path** | `openBytes`, `fromRgba`, `openIr` → `ImageProject` / `ImageSnapshot` → `render`, `renderRegion`, `encode`, `saveIr` | Mutable projects: static 8-bit PNG / JPEG / QWIR only. EXIF orientation is reported but **never applied**. |
| **Browse path** (M6-1) | `probe`, `openInput`, `openInputReadAt` → `ImageInput.info`, `frameInfo`, `thumbnail` | Read-only content probe/facts/thumbnails; applies EXIF orientation by default. No pixels are decoded in Dart. |
| **View path** (M6-2) | `ImageInput.createView` → `ImageView.estimate` / `render` with `ImageViewRequest`; `runtime.setBudget(ImageBudget)` | Read-only viewport/tile rendering at a rational scale with a signed Q32.32 origin; same display/orientation rules as browse. Full decode then crop/scale (POST_CROP only). M6-3 adds an optional output cache (`createView(cache:, revision:)`, `FROM_CACHE`). |
| **Async session** (M6-3) | `QuirewiseBrowseSession.load` → `openInput`, `createView`, `view.submit` / `render`, `job.result` / `cancel`, `accounting`, `cacheStats`, `close` | Worker-isolate browse session with its own context, native executor worker threads, output cache, prefetch and cancellation; caller isolate stays responsive. |
| **Timeline** (M6-4) | `ImageInput.timeline` → `ImageTimeline.info` / `frame` / `frames` / `positionAt` / `seekIndex`; `ImagePlayback` | Read-only host-clocked timing plan for animated APNG, GIF and animated WebP; no timeline over static/TIFF/cover-only sources; frame pixels render through the view path using `viewFrameIndex`. |

The native source of truth is [CAPABILITIES.md](CAPABILITIES.md) and
[API.md](API.md); this table states what the **Dart** surface exposes and what
was verified through it. Unlisted formats are not claimed.

## Browse path (M6-1)

`qwi_format_capabilities` in this build lists: `png`, `apng`, `jpg`, `gif`,
`webp`, `tiff`, `psd`. The table below is the Dart view of those rows.

| Format | Probe / info | Frames, pages, timing | Thumbnail | Orientation | Alpha / colour | Reference status |
|---|---|---|---|---|---|---|
| **PNG** static 8-bit (colour types 0/2/3/4/6, tRNS) | supported; stored = display dims; `format` `png` | frame 0 `defaultImage`; no timing | `fullDecodeSampled` | none (tag 0) | straight alpha where the source has it; `colourUnmanaged` | **exact** (all corpus PNGs decoded pixel-exact) |
| **PNG** indexed 4-bit / low-depth | supported (browse only) | frame 0 `defaultImage` | `fullDecodeSampled` | none | straight alpha + tRNS preserved | **exact** (browse decode); the editing path rejects it |
| **APNG** (animation, incl. separate cover) | supported; `sequenceKind.animation`; `animationFrameCount` excludes a cover; `hasCover` + `defaultRole` state the cover case | indexes per frozen mapping: 0..n-1 `animation`, or index 0 `cover` then 1..n `animation`; `delayMs`, `loops`, `hasLoop` (`loops==0 && hasLoop` = infinite) | `fullDecodeSampled` per frame index | none (PNG) | straight alpha, blend/dispose composed by the engine | **exact** (frames, delays, loops; cover corpus verified in M6-1) |
| **JPEG** 8-bit (baseline / progressive / grey) | supported; `stored*` = frame dims, `display*` = post-orientation dims; raw `orientation` 0..8; `orientationWillApply` | frame 0 `defaultImage`; no timing | `fullDecodeSampled`; APPLY (default) applies the EXIF orientation once, STORED keeps stored pixels | APPLY default; STORED explicitly | opaque (alpha always 255); `colourUnmanaged` | **T-JPEG**: full decode within max-abs 4 of the Pillow/libjpeg reference (measured 2 and 4); region/anchor results must equal the SDK full decode byte-exactly |
| **GIF** animation | supported; `animationFrameCount` = frames; `isAnimated` | 0..n-1 `animation`; `delayMs`, `loops`, `hasLoop`; **timing verified exact** | `fullDecodeSampled`; default APPLY for orientation (n/a) | none | **straight alpha preserved** (M6-1b GIF transparency fix): `info.alpha == straight`, `alphaNotPreserved == false`, `requireAlphaExact` succeeds. If an older engine reports `alpha == lost` / `alphaNotPreserved`, trust those flags; `requireAlphaExact` then fails with `unsupported`/`alpha.unsupported` | **exact**: frames, delays, loops and transparent alpha (all 8 frozen GIF frames byte-exact in M6-1b) |
| **WebP** lossless animation | supported; `animationFrameCount` = frames; `isAnimated` | 0..n-1 `animation`; `delayMs`, `loops`, `hasLoop` | `fullDecodeSampled` | none | straight alpha (corpus lossless animation) | **exact** (frames, delays, loops). Other WebP variants are not exercised by the M6-1 corpus |
| **TIFF** multi-page | supported; `sequenceKind.pages`; `pageCount` = pages; frame dims per page | 0..n-1 `page`; `frameInfo` gives each page's independent dims; no timing (`canTiming` false) | `fullDecodeSampled` | TIFF tag reported; the decoder returns upright pages (`orientationApplied`), never applied twice | **M6-3**: straight RGBA TIFF (ExtraSamples=2) is exact straight RGBA32 (`alpha == straight`, no `alphaNotPreserved`; `requireAlphaExact: true` succeeds). Associated-alpha TIFF (ExtraSamples=1) still flattens: `alpha == lost`, `alphaNotPreserved`, exact-alpha request → `unsupported`/`alpha.unsupported`. RGB/gray exact | RGB/gray and ExtraSamples=2 RGBA pages **exact**; ExtraSamples=1 RGBA pages remain limited and excluded from a full-support claim |
| **PSD / PSB** layered | listed by `qwi_format_capabilities` (layered); index 0 `composite`, 1..n `layer` per the frozen mapping | not covered by the M6-1 corpus | advertised (full decode sampled) | not verified in Dart | not verified | **advertised but not Dart-verified** in M6-1 |

Notes that apply to every browse row:

* `probe` is classification only (no pixel decode). `openInput` accepts only
  `supported` content; unknown → `probe.unknown_format`, known-unsupported →
  `probe.known_unsupported` (both `unsupported`), corrupt → `probe.corrupt`
  (`malformed`), empty → `input.empty` (`malformed`).
* Thumbnail is fit-down, never upscales, NEAREST only, codec RGBA8 only
  (`colourUnmanaged` is always set); `ImageThumbnail.source` is truthful
  (`fullDecodeSampled` in this baseline — no embedded/reduced claim).
* Reading a frame beyond `frameCount` → `outOfRange` / `frame.index`.
* Not advertised by `qwi_format_capabilities` in this build: do not claim them.
  The editing path formats below do not become browse formats just because the
  Image registry can detect them.

## View path (M6-2)

`qwi_view_*` renders the same display RGBA8 pixels the browse path reads
(orientation APPLY by default, STORED per view).  It adds a viewport, a tile
inside it, a positive rational scale (`scaleNumerator / scaleDenominator`) and
a signed Q32.32 origin in scaled-display pixels:

```text
sw = max(1, floor((dw*num + floor(den/2)) / den))       (likewise sh)
sx = floor(origin_x_q32 / 2^32) + viewport_x
dx = min(dw-1, floor((2*sx+1)*dw / (2*sw)))
dy = min(dh-1, floor((2*sy+1)*dh / (2*sh)))             (canonical rounded dst)
inside 0<=sx<sw and 0<=sy<sh: display pixel (dx,dy); outside: 0,0,0,0
```

* The mapping is nearest (centre sampled), exact and byte-identical between a
  whole-viewport render and the union of split tiles.  Fractional Q32.32
  bits floor and never interpolate; negative origins and margins outside the
  image are transparent black.  Verified by `bindings/dart/test/view_test.dart`
  and a lead-oracle view dump.
* **POST_CROP only**: every view decodes the full frame, then maps the tile.
  There is no codec region path (`NATIVE_REGION` never set). With the M6-3
  cache attached a hit sets `FROM_CACHE`, `decodedBytes`/`workingBytes` 0 and
  `cacheBytes` = entry bytes; without a cache/hit `FROM_CACHE` is never set
  and `cacheBytes` is 0. `SCALED` is set iff `sw/sh` differ from `dw/dh`;
  `ORIENTATION_APPLIED` is set only when an EXIF transform actually ran
  (never for identity orientation 1 or STORED).
* Frames follow the M6-1 SDK frame space (APNG cover at 0 then animation
  frames; TIFF pages). Since M6-3 straight RGBA TIFF (ExtraSamples=2) is
  exact straight RGBA32 in the view too; only associated-alpha TIFF
  (ExtraSamples=1) keeps the declared flattened-alpha limitation (`info`
  reports `alphaNotPreserved`). No other per-format behaviour changes:
  PNG/APNG (incl. cover frames)/GIF (since M6-1b)/WebP exact, JPEG within
  T-JPEG (max-abs ≤ 4), RGB/gray and ExtraSamples=2 TIFF exact.
* `estimate` reports the same geometry and path flags as a successful render,
  without allocating pixels.  `estimate.decodedBytes` is conservative for GIF
  optimized frames (the decoder's actual `result.decodedBytes` can be smaller,
  e.g. 384 estimated vs 288 actual at 12x8); `workingBytes = dw*dh*4`,
  `outputBytes = tile_w*tile_h*4`.  Counters are not process-memory accounting.
* Context budget: `runtime.setBudget(ImageBudget(...))` with `maxSourceBytes`,
  `maxDecodedBytes`, `maxWorkingBytes`, `maxOutputBytes`, `maxCacheBytes`,
  `maxLiveJobs`; zero restores defaults, non-zero above the context ceiling →
  `outOfRange` / `budget.<category>` (atomic); a request that exceeds a cap is
  refused before decode with `tooLarge` / `budget.<category>` without
  publishing pixels, and the view stays usable. In M6-3 `cache` caps output
  cache bytes (context `maxCacheBytes` 0 = no context-level cap) and
  `liveJobs` caps queued+running executor jobs (exceeding it → `tooLarge` /
  `budget.live_jobs`).
* M6-3 adds the executor/job surface (`ImageExecutor`, `ImageJob`,
  `ImageCache` sync wrappers) and the async `QuirewiseBrowseSession`. The
  legacy sync view path still runs synchronously on the calling isolate
  behind Future wrappers; `generation` is the per-view render counter, bumped
  by every render call reaching the handle and by every current job submit,
  not by estimate or prefetch. Cancellation is cooperative: queued jobs
  cancel immediately, running jobs at the decoder poll boundary (APNG/GIF
  inline frame polls, WebP boundary, static PNG/JPEG/TIFF per decode chunk).
* **M6-3 cache**: entries are keyed by source `contentTag`, orientation,
  request geometry and the caller `revision`; new bytes at the same path/dims
  miss; `invalidateSource`, `invalidateRevision`, `clearCache`,
  `setCacheBudget(0)` are exposed; prefetch (opt-in, OFF by default) warms
  the cache without bumping the generation. Reader-backed sources are never
  cached. `ImageAccounting` reports native live/peak byte categories and
  counters (scratch is untracked: `scratchUnknown == true`,
  `scratchPeakBytes == -1`); Dart-side copy bytes are separate counters
  (`session.dartCopyBytes`, `dartCopyCount`, `dartInputBytes`) and are not
  folded into the native numbers.

## Editing path (unchanged from pre-M6, for contrast)

| Format | `openBytes` / project | Notes |
|---|---|---|
| PNG static 8-bit, colour types 0/2/3/4/6 (+tRNS) | supported | 16-bit/1-bit/4-bit/APNG/other colour types rejected (`png.bit_depth`, `png.animated`, `png.color_type`, …) |
| PNG 4-bit indexed | rejected `unsupported` / `png.bit_depth` | browse decodes it (see above) |
| APNG, animated PNG | rejected | browse reads frames/timing |
| JPEG 8-bit baseline/progressive/grey | supported | EXIF orientation parsed for diagnostics, **never applied**; alpha always 255; metadata discarded |
| GIF, WebP, TIFF, PSD, HEIC/AVIF/JXL/JP2, … | rejected (`unsupported`) | browse covers GIF/WebP/TIFF in this revision |
| QWIR text / QWB binary | supported via `openIr` / `saveIr` | not a pixel format |
| RGBA8 memory | `fromRgba` | straight, tight, top-down |

Editing outputs: PNG (static 8-bit RGBA, lossless, any alpha) and JPEG (lossy,
opaque-only: any alpha != 255 → `fidelityLoss` / `encode.jpeg.alpha_not_opaque`,
never flattened/dropped/substituted).

## What "exact" means here

* **T-EXACT**: decoded RGBA8 equals the frozen independent reference
  byte-for-byte (PNG types 2/3/4/6 + tRNS, APNG incl. blend/dispose/cover,
  animated WebP lossless, GIF straight alpha since M6-1b, RGB/gray TIFF
  pages and since M6-3 straight RGBA TIFF ExtraSamples=2 pages). Any
  remaining flattening (associated-alpha TIFF ExtraSamples=1) must be
  reported as a limitation and excluded from a full-support claim — never
  silently tolerated.
* **T-JPEG**: full decode vs the Pillow/libjpeg reference uses max-abs ≤ 4 per
  channel with alpha exactly 255; region/thumbnail sampling must equal the
  SDK's own full decode mapped by the frozen geometry byte-for-byte.
* Geometry (display dimensions, orientation mapping, thumbnail dims, frame
  bounds) is exact; out-of-range requests are rejected, never clipped.

## Verification

* Dart browse tests: `bindings/dart/test/browse_test.dart` (real library from
  `QWI_LIBRARY`); view tests: `bindings/dart/test/view_test.dart` (15 tests,
  M6-2); M6-3 cache/executor/accounting/shutdown + async session tests:
  `bindings/dart/test/async_test.dart` (21 tests); M6-4 timeline tests:
  `bindings/dart/test/timeline_test.dart` (10 tests). Total **126**
  real-library tests, re-run on the final M6-5 0.3.0 candidate DLL
  (`73d1fc4c…`, c2; earlier `323c91ff…`, c1) with 126/126 pass. Pre-existing
  editing tests stay in the other `test/*.dart`.
* The M6 acceptance corpus and independent references live outside the product
  repository (internal evidence). The Dart cross-language comparison in M6-0
  covered the PNG/JPEG/GIF/APNG/WebP/TIFF rows above; M6-1 re-runs the corpus
  through `probe`/`openInput`/`frameInfo`/`thumbnail` against the handed-over
  DLL named in the M6-1 Dart report. GIF was alpha-flattened in the M6-0
  baseline and fixed to straight alpha in M6-1b; associated-alpha RGBA TIFF
  (ExtraSamples=1) remains an explicit limitation (straight RGBA TIFF
  ExtraSamples=2 became exact in M6-3).  M6-2 re-runs the view path (all 8
  orientations, rational scales,
  negative/fractional origins, split tiles, animation frames and TIFF pages)
  against the official M6-2 DLL and a lead `oracle_view.py` dump. M6-3 re-runs
  the corpus/view oracle against the official M6-3 DLL: straight RGBA TIFF
  pages become exact (no alpha limitation for pages-3); only
  ExtraSamples=1 keeps the limitation. M6-4 adds the animation timeline tests
  and the 23-frame per-frame dump (`c/m6-4-frame-dump.json`, APNG 5, cover
  APNG cover+2 animation, GIF dispose2 4, GIF optimized 4, WebP 4, TIFF pages
  3) read through the public Dart view/timeline path: lead `oracle_view.py`
  reports **bad=0 entries=23**, all exact.  M6-5 re-runs the corpus and all
  three oracles on the final 0.3.0 candidate DLL (c2 `73d1fc4c…`): corpus 32
  results / 0 mismatches, thumbnail 74 PASS, view 78 PASS, frame 23 PASS
  (`c/m6-5-c2-final-*.json`).
* Not verified in this revision: Linux x64 (WSL unavailable at the time),
  PSD, WebP variants other than the corpus lossless animation, embedded or
  reduced-scale thumbnail paths (reported as not run), colour management,
  native region decoding (never claimed).

## Animation timeline (M6-4)

`ImageInput.timeline()` returns an `ImageTimeline` for **animated APNG, GIF and
animated WebP** only.  The timeline is a read-only timing plan; the host owns
the clock (`positionAt(ms)`), no binding or native timer runs.  Timeline
animation frame indexes exclude a separate APNG cover; `ImageTimelineFrame`
carries `view_frame_index` for rendering through the existing view
(`animation index + (hasCover ? 1 : 0)`).

| Format | Timeline | Timing / loops / cover | Reference / exactness |
|---|---|---|---|
| **APNG** animation (`anim-blend-dispose-8x6.png`) | yes | 5 animation frames: 100/200/300/100/50 ms = 750 ms; `loops=3`, `hasLoop=1`; timeline frame index == view frame index when no separate cover | **exact** frames 0..4 (blend/dispose/OVER on straight alpha composed by the engine) |
| **APNG** with separate cover (`cover-plus-anim-8x6.png`) | yes | animation frames 2: 200/300 ms = 500 ms; `loops=1`, `hasLoop=1`; cover is frameInfo/view index 0 and is **excluded** from the timeline; animation frame 0→viewFrameIndex 1, 1→2 | **exact** cover frame 0 plus animation frames 1,2 |
| **GIF** animation (`anim-12x8-dispose2.gif`) | yes | 4 frames: 80/160/240/100 ms = 580 ms; `loops=3`, `hasLoop=1` | **exact** dispose2 frames 0..3 (straight alpha since M6-1b) |
| **GIF** optimized (`anim-12x8-optimized.gif`) | yes | 4 frames: 60/120/180/90 ms = 450 ms; `hasLoop=1`, `loops=0` = infinite | **exact** optimized frames 0..3 |
| **WebP** lossless animation (`anim-12x8-lossless.webp`) | yes | 4 frames: 70/140/210/280 ms = 700 ms; `loops=2`, `hasLoop=1` | **exact** frames 0..3 |
| **TIFF** multi-page (`pages-3.tif`) | **no** — `unsupported` / `timeline.not_animated` | independent pages (not an animation): 6x4, 3x5, 8x2; read with `view` frame/page index / `frameInfo` | RGB/gray and straight RGBA ExtraSamples=2 pages **exact**; ExtraSamples=1 associated-alpha stays limited (`alphaNotPreserved`) |
| **PNG / JPEG** static | no — `unsupported` / `timeline.not_animated` | one `defaultImage` frame | unchanged browse/view exactness (JPEG T-JPEG max-abs ≤ 4) |
| PSD/PSB layered, other WebP variants, other static formats | no timeline claimed / not Dart-verified | — | same limitations as the browse/view tables above |

Timeline rules (M6-4 header c2710cf):

* `QwiTimelineInfo` → `frameCount` (animation frames only, cover excluded,
  >=1), `hasLoop`, `loops` (`hasLoop && loops==0` infinite), `totalDurationMs`
  (sum of delays = one iteration).  `hasLoop==0` is one play.
* `positionAt(ms)` → `ImageTimelinePosition`: `frameIndex` (animation),
  `frameDelayMs`, `iteration` (0-based), **`localMs` since the iteration start
  (`0..total-1`)**, `frameStartMs` (frame offset within one iteration),
  `iterationStartMs` (absolute iteration start), and **`frameLocalMs =
  localMs - frameStartMs`** (time within the frame, `0..delay-1`).  Example:
  APNG 750 ms at t=2249 → frame 4, iteration 2, local 749, frameStart 700,
  frameLocal 49, iterationStart 1500.  Boundaries belong to the next
  frame/iteration: APNG t=300 → frame 2 local 300; t=750 → (0,1,0).
* `seekIndex(i)` → frame i, iteration 0, `localMs=startMs[i]`,
  `frameLocalMs=0`, `iterationStartMs=0`, `frameDelayMs=delay[i]`.
* Frozen finite points: APNG 2250 → out of range (`timeline.time`); cover APNG
  500 → out of range; GIF dispose2 total 580 loops 3: 579 → (frame 3,
  iteration 0, local 579, frameLocal 99), 580 → (0,1,0), 1740 → out of range;
  GIF optimized infinite at 10000 → (frame 1, iteration 22, local 100,
  frameLocal 40); WebP 700 → (0,1,0), 1400 → out of range.  `frame.index` is
  the distinct error for animation index outside `0..frameCount-1`.
* All-zero delays: total 0, only t=0 valid; any time > 0 → `timeline.time`.
* **Not supported:** timeline over static PNG/JPEG, multi-page TIFF,
  cover-only APNG (no animation frames), PSD/non-animated sources
  (`timeline.not_animated`); TIFF pages are not an animation timeline; there is
  no timeline editing, no timer thread, and no AVIF/HEIC/JXL/JP2 claim.
* **Lifetime:** a timeline holds the source content alive after input close;
  closing the runtime closes timelines.  After `runtime.shutdown()` queries
  (info/frame/positionAt/seekIndex) still work, creating a new timeline is
  `closed` / `context.closed`.  `ImageTimeline.close()` is idempotent.
* **Cancel granularity:** unchanged from M6-3 — cooperative decoder polling.
  Animated frame loops (APNG/GIF) are cancelled inline per frame; WebP at the
  WebP boundary; static PNG/JPEG/TIFF before/after a decode chunk.  Async
  `QuirewiseBrowseSession` does not expose a timeline handle (use the sync
  timeline alongside the existing async view/session or your own isolate).
* **Alpha exactness:** APNG/GIF straight alpha and WebP lossless are exact
  as in the browse/view tables; GIF transparency fix (M6-1b) and M6-3 TIFF
  ExtraSamples=2 straight-RGBA exactness still apply; ExtraSamples=1 stays
  an explicit limitation.

## Additive precision, metadata and APNG bindings (src/precision.dart)

QuirewisePrecision resolves the additive qwi_precision.h symbols from the
same shared library the runtime already validated: probePixels16,
decodePixels16, encodePixels16, decodeLoss, openMetadata
(ImageMetadataHandle), createPixels16Edit (ImagePixels16Edit) and
encodeApng. Capability ids added: png16.decode, png16.encode,
png16.edit, loss.decode_report, metadata.read, metadata.edit,
apng.write (52 ids total). precision_test.dart exercises the 16-bit round
trip, the lossless edit session, the legacy down-conversion report, metadata
removal/embed and 8/16-bit APNG write against the real shared library and the
precision/ fixtures. No colour transform is applied; 16-bit editing is
lossless rotate/crop/undo only.

## Additive owned raster delivery (src/owned.dart)

`BrowseView.submitOwned` / `BrowseOwnedJob` / `OwnedImageViewResult` expose
the additive owned-raster symbols `qwi_job_result_owned`, `qwi_raster_data`
and `qwi_raster_release` (no new capability id; the table stays at 52, and
`QWI_ABI_VERSION` stays 1).  A delivered tile has a zero-copy `rgba` view and
does not increment `dartCopyBytes`/`dartCopyCount`; `dispose()` is idempotent
and a `Finalizer` on the view releases the raster as a fallback.  After
`dispose()` `rgba` throws `StateError`.  `session.close()` fails pending owned
jobs as cancelled. An older library that exports the complete required ABI 1
symbol set but lacks the three owned symbols keeps the legacy copy path;
`submitOwned` then fails with `ImageFailure.unsupported` /
`view.result.owned_unavailable`. The published 0.4.0 native library lacks the
required `rotate_angle` exports and is rejected by the 0.5.0 loader as
incomplete before its copy path is used. `owned_view_test.dart` covers pixels,
copy counters, dispose/stale/close/Finalizer; `owned_legacy_library_test.dart`
(`QWI_LEGACY_LIBRARY`) covers the pre-owned compatible-library fallback.

## Capability id syntax check

The official Dart suite's `abi_test.dart` validates every advertised
capability id against `^[a-z0-9]+([._][a-z0-9]+)*$`: lowercase ASCII
letters/digits in non-empty segments separated by `.` or `_`, with no leading,
trailing or doubled separator.  The M7 precision id `loss.decode_report`
contains an underscore and remains unchanged (the published 52-id list,
`qwi_abi.c` and A3 `FROZEN_CAPABILITY_IDS` are the authority).
