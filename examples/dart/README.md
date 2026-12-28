# Quirewise Image SDK — pure-Dart CLI editor and lessons

A small pure-Dart package (`examples/dart`) that uses the `quirewise_image`
FFI package to edit image projects from the command line and to teach the SDK
through six runnable lessons. No Flutter, no plugins, no code generation.
It targets native SDK 0.4.0 / ABI 1 (M7 streaming: editor plus M6 browse/view/
async-cache/timeline examples).

```
examples/dart/
  pubspec.yaml            path dependency on ../../bindings/dart
  bin/qwi_editor.dart     CLI editor: capabilities | inspect | edit | demo
  bin/qwi_inspect.dart    M6-1 probe/info/frame facts and capability dump
  bin/qwi_thumbnails.dart M6-1 headless thumbnail generator + contact sheet
  bin/qwi_viewport.dart   M6-2 headless viewport/tile renderer (rational scale,
                          Q32.32 origin, split grid, budget caps, JSON report)
  bin/qwi_browse_workload.dart  M6-3 async browse workload replayer (worker
                          isolate session; JSON timings/counters/accounting)
  bin/qwi_frames.dart     M6-4 timeline / frame walker (timing, positions,
                          seekIndex, --step-ms playback, --out PNG frames)
  workloads/sample_workload.json  sample workload manifest
  lib/png_write.dart      small static RGBA8 PNG writer used by qwi_thumbnails /
                          qwi_viewport
  lessons/lesson_01_verify_runtime.dart
  lessons/lesson_02_edit_shared_image.dart
  lessons/lesson_03_projects_and_ir.dart
  lessons/lesson_04_png_transparency.dart
  lessons/lesson_05_errors_and_limits.dart
  lessons/lesson_06_jpeg_and_transforms.dart
```

The guided English text for the lessons is [`docs/LESSONS.md`](../../docs/LESSONS.md).
The M6-1 browse API (probe, source facts, frame/page facts, thumbnails) and
the M6-2 view API (viewport/tile/rational scale/Q32.32 origin, budgets) are
documented in [`docs/DART_INTEGRATION.md`](../../docs/DART_INTEGRATION.md) and
[`docs/DART_CAPABILITIES.md`](../../docs/DART_CAPABILITIES.md).

## M6-1 browse tools

`qwi_inspect` classifies files by content without decoding pixels and prints
parse-only source facts; for a supported source it also lists the per-index
frame/page facts. `qwi_thumbnails` writes fit-down NEAREST RGBA8 thumbnails
and can compose a contact sheet.

```bash
dart run bin/qwi_inspect.dart --lib "$QWI_LIBRARY" info photo.jpg
dart run bin/qwi_inspect.dart --lib "$QWI_LIBRARY" --json info photo.jpg png/rgba-pattern-9x7.png
dart run bin/qwi_inspect.dart --lib "$QWI_LIBRARY" caps png jpg gif tiff

dart run bin/qwi_thumbnails.dart --lib "$QWI_LIBRARY" --out out/thumbs \
  --box 256x256 --grid out/contact.png \
  ../../tests/fixtures/sample-3x2.png ../../tests/fixtures/jpeg-exif-orient6-4x3.jpg
```

`qwi_thumbnails` options: `--box WxH`, `--frame N` (SDK-addressable index),
`--orientation apply|stored`, `--require-alpha-exact` (reject inputs whose
decoder flattens alpha instead of returning a result with the limitation
flag), `--json`, `--grid <png>`, `--columns N`, `--gap N`. It exits 1 if any
input failed but still writes the outputs that succeeded.

## M6-2 view tool

`qwi_viewport` renders a viewport — or one tile inside it — from a read-only
view at a positive rational scale and a signed Q32.32 origin in scaled-display
pixels.  The default viewport is the scaled display size of the selected frame.
It prints the view flags and byte counters, writes a static RGBA8 PNG and can
emit one JSON report (`--json`) containing the estimate and the result.

```bash
# whole viewport, 3/2 scale, negative origin (all values explicit)
dart run bin/qwi_viewport.dart --lib "$QWI_LIBRARY" --out out/view \
  --scale 3/2 --origin -3,-2 --viewport 64,48 photo.jpg

# one tile inside a 20x20 viewport; fractional origin floors to pixels
dart run bin/qwi_viewport.dart --lib "$QWI_LIBRARY" --out out/view \
  --viewport 20,20 --tile 3,4,10,7 --origin -3.5,0.75 png/rgba-pattern-9x7.png

# an even 3x2 tile grid: renders the whole viewport and every tile, checks each
# tile against the whole crop and the stitched result against the whole render
# byte-for-byte, and writes out/<name>.tiles/r* c*.png
dart run bin/qwi_viewport.dart --lib "$QWI_LIBRARY" --out out/view \
  --scale 3/2 --origin -3,-2 --viewport 37,29 --split 3x2 png/rgba-large-257x193.png

# frame/page index and stored (non-EXIF-rotated) orientation
dart run bin/qwi_viewport.dart --lib "$QWI_LIBRARY" --out out/view \
  --frame 1 --orientation stored --viewport 20,20 \
  ../../bindings/dart/test/fixtures/view/tiff/pages-3.tif

# context budget caps: a request that needs more is refused (tooLarge /
# budget.working) and nothing is written; exit code 1, no pixels published
dart run bin/qwi_viewport.dart --lib "$QWI_LIBRARY" --out out/view \
  --budget-working 1000 ../../bindings/dart/test/fixtures/view/png/rgba-large-257x193.png
```

Options: `--frame N`, `--orientation apply|stored`, `--scale NUM/DEN`,
`--origin X,Y` (fractional/negative allowed), `--viewport W,H`,
`--tile X,Y,W,H`, `--split COLSxROWS`, `--budget-source|decoded|working|output|cache <bytes>`,
`--budget-jobs N`, `--out <dir>`, `--json`.  `qwi_viewport` uses the sync
view path (no cache attached): every view reports POST_CROP and never
NATIVE_REGION/FROM_CACHE.  Use `qwi_browse_workload` for the M6-3 async
session/cache/executor surface.

## M6-3 async browse workload tool

`qwi_browse_workload` loads a `QuirewiseBrowseSession` (worker isolate with
its own native context, executor worker threads and output cache), replays a
JSON manifest of browse/pan/zoom/prefetch/cancel/close steps, and prints a
JSON report with per-step timings, per-job outcomes (`delivered`, `stale`,
`cancelled`, `failed`), cache stats, native accounting, Dart copy counters and
caller-isolate timer gaps (`responsiveness.max_gap_ms`).

```bash
dart run bin/qwi_browse_workload.dart --lib "$QWI_LIBRARY" \
  --manifest workloads/sample_workload.json --out out/workload.json
```

Manifest shape: `{"options": {...}, "steps": [...]}` where `options` accepts
`workers`, `queueDepth`, `prefetch` (default false), `cacheBudget`,
`cacheMaxEntries`, `cacheMaxEntryBytes`, `maxLiveJobs`, `closeTimeoutMs`.
Step ops: `open` (`name`, `file` relative to the manifest), `view`/`switch`
(`name`, `input`, optional `revision`, `orientation`), `request`/`pan`/`zoom`/
`prefetch` (`name`, optional `view`, request fields `frame`, `viewport`
`[w,h]`, `tile` `[x,y,w,h]`, `scale` `[num,den]` or `"num/den"`, `origin`
`[x,y]` in display pixels), `cancel` (`job`), `await` (`job`), `drain`,
`accounting`, `cache_stats`, `clear_cache`, `invalidate_source` (`tag`),
`invalidate_revision` (`revision`), `close` (`what`: `view`/`input`/`session`,
`name`, optional `timeoutMs`). `view`/`switch` make the new view the default
for later steps that omit `view`. `await` records a stale/cancelled job as
`outcome` (not a tool failure). The tool exits 0 when the manifest was
replayed, 1 on manifest/load error, 2 on usage error.

See `docs/DART_INTEGRATION.md` §8 for the async session model, generation
rules, cache/revision keys, cancellation granularity and accounting.

### M7 large-image replay additions

The same tool replays the M7 large-image flow.  `open_file` opens a browse
source by path through the native positional reader (`openInputFile`): no
host preload, no whole-file copy and no Dart callback on executor threads.
`path`/`estimate` record the `qwi_view_path` and `view.estimate` planning
records, `memory_usage` records `qwi_context_memory_usage`, `reader_stats`
samples the native reader counters, `cancel_and_await` cancels a job and
waits for its terminal outcome (recording `cancel_confirm_ms`),
`set_memory_budget`/`set_budget` tighten limits in-run, and `sleep` is a
deterministic delay.

Manifest options: `cacheBudget` omitted = auto (reader-backed views use the
native default internal cache), `0` = strict zero retention, `> 0` = explicit
session cache byte cap (recommended: `33554432`, counted inside the total
budget).  `budget.totalBytes` sets the total session budget after load;
`budget.source`/`decoded`/`working`/`output`/`cache`/`liveJobs` set
`ImageBudget` caps.  `accountingEveryStep: true` appends memory usage,
accounting and cache stats to every step.

Every report step carries `ms`, `timer_max_gap_ms` (largest caller-isolate
timer gap observed during the step), `rss_bytes` (`ProcessInfo.currentRss`)
and, for read-producing steps, the native reader delta since the previous
sample (`reader`: calls/bytes/requested/max request/offset range).  A
delivered `await` records `rgba_sha256`, cache flags, byte counters and
optionally `dump: "file.rgba"`; `expect_error` (a code string or
`{"code":...,"detail":...}`) and `expect_outcome` turn matching negatives into
passing steps.  The report adds `process` (RSS before the session, after
session load, at exit, max) and a summary with `cache_mode`, `budget_bytes`,
`max_rss_bytes`, `max_native_total_peak` and reader totals.

```bash
# S-PNG324, 1920x1080 viewport, 256x256 tiles, explicit 32 MiB cache
dart run bin/qwi_browse_workload.dart --lib "$QWI_LIBRARY" \
  --manifest "$MANIFEST" \
  --out out/spng324_default.json
```

Set `MANIFEST` to the path of a local workload JSON file using the fields
above. Input paths must point to files available on the host.

## M6-4 timeline / frame walker

`qwi_frames` walks an animated source through its `ImageTimeline`
(APNG/GIF/animated WebP) or a static/TIFF source through its frames/pages.
It prints animation timing facts (delays, starts, view frame indexes, loops,
total duration) and host-clock positions (`--positions 0,99,100,750,2250`),
`seekIndex` for every animation frame, and optionally simulates a stepped
clock (`--step-ms 50`). Static PNG/JPEG and TIFF report
`timeline.not_animated` and list their frames/pages instead (TIFF pages are
not an animation timeline). With `--out <dir>` every walked frame is rendered
through the public view API to a PNG; timeline frames use the reported
`viewFrameIndex` (animation index + 1 when an APNG cover is present).

```bash
dart run bin/qwi_frames.dart --lib "$QWI_LIBRARY" \
  --positions 0,99,100,300,750,1500,2249,2250 --step-ms 50 \
  ../../bindings/dart/test/fixtures/view/apng/anim-blend-dispose-8x6.png
dart run bin/qwi_frames.dart --lib "$QWI_LIBRARY" --json --out out/frames \
  ../../bindings/dart/test/fixtures/view/apng/cover-plus-anim-8x6.png \
  ../../bindings/dart/test/fixtures/view/tiff/pages-3.tif
```

Options: `--lib <path>`, `--json`, `--out <dir>`, `--positions ms,ms,...`,
`--step-ms <ms>`, `--help`.

## Setup

1. Build/install the **shared** native SDK (see
   [`docs/BUILDING.md`](../../docs/BUILDING.md)); the loader needs a shared
   library (`.so` / `.dll`), not the static archive.
2. Dart ≥ 3.11 (`dart --version`; tested 3.11.5 `linux_x64`).
3. In this directory: `dart pub get` (uses the cached/online `ffi`, `test`,
   `lints` packages; the local `quirewise_image` path dependency is resolved
   from the checkout).

Every command takes the native library path **explicitly** via `--lib <path>`
(the CLI also accepts `QWI_LIBRARY`; lessons accept `--lib` or `QWI_LIBRARY`).
There is no default library name, no search and no fallback: a wrong/missing
path is reported, never silently replaced.

```bash
export QWI_LIBRARY=/abs/path/to/libquirewise_image_sdk.so   # convenience
```

In the tool examples below, input names such as `photo.jpg` and `png/...` are
placeholders for files you supply; repository fixtures use the explicit
`../../tests/fixtures/...` or `../../bindings/dart/test/fixtures/view/...`
paths shown in the commands.

## CLI: `bin/qwi_editor.dart`

```
dart run bin/qwi_editor.dart --lib <native-library> <command> [options]
```

| Command | What it does |
|---|---|
| `capabilities` | Prints library path, identity, ABI major, release version, SHA-256 and the 40 capability ids. |
| `inspect <file>` | Detects content from bytes (PNG signature or JPEG `FF D8` → `openBytes`; leading `qwir` → `openIr(text)`; else `openIr(binary)`), prints canvas size and each instance (`id -> resource at (x,y), order n`), and renders once. |
| `edit <file> [options]` | Opens a PNG/JPEG/QWIR/QWB project, applies the requested edits, prints the resulting instances and can write the rendered PNG, JPEG and/or a self-contained project. |
| `demo [--out-dir <dir>]` | Runs the shared-image acceptance sequence (fromRgba → duplicate → snapshot → grayscale → snapshot → save/reopen both encodings → PNG flatten round trip → undo) with `PASS` checks; optionally writes the artifacts. |
| `help` | Usage summary. |

### `edit` options

| Option | Meaning |
|---|---|
| `--out <file.png>` | Write the final rendered canvas as a static 8-bit RGBA PNG. |
| `--jpeg-out <file.jpg>` | Write the final rendered canvas as lossy JPEG. Allowed only when every rendered alpha is 255; a non-opaque canvas fails with `fidelityLoss` / `encode.jpeg.alpha_not_opaque` and no JPEG is written (no flattening/drop). |
| `--ir <file>` | Write the final project as self-contained QWIR text or QWB binary. |
| `--encoding text\|binary` | Encoding for `--ir` (default `text`). |
| `--duplicate-first` | Duplicate the `"first"` instance to its right: `duplicate("first", x: canvasWidth, y: 0)`; the canvas grows right, the clone shares the `"source"` resource. |
| `--gray <instance-id>` | Apply `ImageOperation.grayscale` to that instance only. |
| `--crop <x,y,w,h>` | `project.crop(x: x, y: y, width: w, height: h)` — integer whole-canvas crop; never clamped (out-of-canvas fails `outOfRange` / `crop.out_of_bounds`). |
| `--rotate <1\|2\|3>` | `project.rotate(quarterTurns: q)` — whole canvas clockwise 90°/180°/270°. |
| `--scale <num>/<den>` | `project.scale(numerator: num, denominator: den)` — rational nearest-neighbour whole-canvas scale. |
| `--undo` | Undo the last edit before rendering/exporting. |

Flags apply in this fixed order: duplicate-first → grayscale → crop → rotate →
scale → undo. Parent
directories of output files are created as needed. Errors are printed to
stderr as `error: <code>: <message> [<detail>]` with a non-zero exit code; a
format argument error exits 2.

### Examples

```bash
# identity / capabilities
dart run bin/qwi_editor.dart --lib "$QWI_LIBRARY" capabilities

# inspect the host text fixture (two placements sharing "source", 32x16)
dart run bin/qwi_editor.dart --lib "$QWI_LIBRARY" inspect ../../tests/fixtures/host-32x16.qwir

# edit a transparent 2x2 PNG: append a duplicate of "first" to its right,
# grayscale only "first", write PNG + QWIR text
dart run bin/qwi_editor.dart --lib "$QWI_LIBRARY" \
  edit ../../tests/fixtures/transparent-2x2.png --duplicate-first --gray first \
  --out out/edited.png --ir out/edited.qwir --encoding text
# result: canvas 4x2; first -> first-gray at (0,0) order 0; second -> source at (2,0) order 1

# reopen the saved project (self-contained; no dependency on the PNG)
dart run bin/qwi_editor.dart --lib "$QWI_LIBRARY" inspect out/edited.qwir

# full demo, writing artifacts
dart run bin/qwi_editor.dart --lib "$QWI_LIBRARY" demo --out-dir out/demo

# M3: open a JPEG fixture (opaque RGB 4x3), inspect diagnostics and write PNG
dart run bin/qwi_editor.dart --lib "$QWI_LIBRARY" inspect ../../tests/fixtures/jpeg-rgb-4x3.jpg

# M3: rotate 90 CW (32x16 -> 16x32), scale by 2 (-> 32x64, still opaque) on the
# host IR project, then write PNG + JPEG + QWIR in one run
dart run bin/qwi_editor.dart --lib "$QWI_LIBRARY" \
  edit ../../tests/fixtures/host-32x16.qwir --rotate 1 --scale 2/1 \
  --out out/rotated-scaled.png --jpeg-out out/rotated-scaled.jpg \
  --ir out/rotated-scaled.qwir
# reopen the JPEG: inspect reports JPEG provenance is not shown by the CLI, but
# rendering succeeds with 32x64 opaque pixels.
```

`demo --out-dir out/demo` writes `original-2x1.png`, `edited-2x1.png`,
`edited.qwir`, `edited.qwb`, `flat-2x1.png` and `undone-2x1.png`, and prints
`PASS` lines for sharing, selective rebinding, both IR encodings, PNG
flattening, undo/old-snapshot immutability, ending with
`demo: OK (ABI 1, 0.4.0)`.

## Lessons

| Lesson | File | Teaches |
|---|---|---|
| 1 | `lessons/lesson_01_verify_runtime.dart` | Explicit-path loading; identity, ABI, SHA-256 and capabilities; why a wrong library is rejected. |
| 2 | `lessons/lesson_02_edit_shared_image.dart` | fromRgba, duplicate with shared resource, grayscale selective rebinding, immutable old/new snapshots, undo restoring sharing. |
| 3 | `lessons/lesson_03_projects_and_ir.dart` | QWIR text/QWB project save/reopen: ids, sharing, distinct bindings, self-contained payload, deterministic re-save, further edits after reopen. |
| 4 | `lessons/lesson_04_png_transparency.dart` | Lossless static 8-bit RGBA PNG output; straight alpha (RGB under A=0) preserved; tight rows. |
| 5 | `lessons/lesson_05_errors_and_limits.dart` | Explicit loader/native errors and detail tokens, wrong-library rejection, opaque JPEG success vs non-opaque `fidelityLoss`, empty-undo state, closed handles, limits. |
| 6 | `lessons/lesson_06_jpeg_and_transforms.dart` | M3: source/loss/EXIF/opacity diagnostics, 90° rotation and 2× scaling, crop, opaque JPEG export and lossy reopen, non-opaque JPEG refusal with `fidelityLoss` and PNG fallback. |

Run any lesson with:

```bash
dart run lessons/lesson_02_edit_shared_image.dart --lib "$QWI_LIBRARY"
```

Lesson 5 additionally accepts `--wrong-lib <non-SDK-shared-library>` (for
example the shared `libquirewise_ir.so`; falls back to `QWI_WRONG_LIBRARY` if
set) to demonstrate wrong-library rejection; without it that one check is
skipped with a printed note. Every lesson prints `PASS ...` lines and ends with
`Lesson N OK: ...`; a failed check throws and exits non-zero.

## Notes and limitations

* The CLI detects content from bytes only: PNG signature or JPEG SOI
  (`FF D8`), then QWIR text prefix `qwir`, otherwise QWB binary. It does not
  consult file extensions.
* PNG/JPEG input flattens to one instance (`first` → `source`); `--duplicate-first`
  on such input duplicates that single instance to the right, doubling the canvas
  width. IR input keeps its instances, sharing and ids; `--gray` names an
  existing instance.
* The ABI 1 / 0.4.0 feature set is exposed: straight RGBA8, static 8-bit PNG,
  JPEG import, opaque-only deterministic lossy JPEG export, QWIR/QWB projects,
  immutable snapshots, duplicate, grayscale, undo, whole-canvas crop/rotate/
  scale, render, lossless PNG encode. Not available in this editor API: JPEG
  quality/metadata/orientation options, applying EXIF orientation on import,
  per-instance transforms, flips, arbitrary-angle rotation, filtering/blending,
  or animation editing (the M6 browse/view/timeline tools above are separate
  read-only examples).
  The CLI never substitutes another format; `inspect` does not print
  diagnostics (use the Dart API `diagnostics()` / `encodeDiagnostics()` or
  lesson 6).
* The synchronous CLI/lesson tools call a runtime from one isolate; do not use
  one runtime concurrently from several isolates. Native calls are synchronous
  inside `Future`-returning methods. `qwi_browse_workload` instead uses the
  M6-3 async session (worker isolate + native executor threads).
* The CLI/lessons do file I/O with `dart:io`; the SDK itself only consumes and
  produces bytes.
* This example package is not published; its only dependency is the local
  `quirewise_image` path (plus `lints` for development).
