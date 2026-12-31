# Capabilities (native ABI 1)

This table is authoritative for what the product actually supports. The
static table returned by `qwi_capabilities()` lists exactly the implemented and
tested features below; absence means "not supported in ABI 1", not "unknown".
Every "supported" row is exercised by the C test suite and/or the real-library
Dart tests (see [VERIFICATION.md](VERIFICATION.md)).  M3 additions keep the
same ABI major 1 and append symbols, one status (`QWI_E_FIDELITY = 13`), one
buffer format (`QWI_BUFFER_JPEG = 5`) and two structures; no existing
signature, numeric value or structure layout changed.

## Published capabilities (40 ids, in table order)

### M2 capabilities (preserved)

| Capability id | Behaviour | Evidence |
|---|---|---|
| `open.rgba8` | `qwi_from_rgba`: tight, top-down, straight RGBA8 (`width*height*4` bytes, no row padding); dimensions positive, within limits; alpha copied verbatim, never premultiplied | `qwi_edit_test`, `qwi_lifecycle_test`, `qwi_png_test` (grayscale alpha), Dart `contract_test`, `png_test` |
| `open.png.static8` | One static 8-bit PNG, colour types 0 (grey), 2 (RGB), 3 (indexed, incl. `tRNS`), 4 (grey+alpha), 6 (RGBA); expanded to straight RGBA8 with A=255 where the source has no alpha; alpha from `tRNS`/RGBA preserved exactly | `qwi_png_test`, Dart `png_test` |
| `open.ir.text` | QWIR 0.1 text using the `org.quirewise.image` v1 dialect (module `image`); semantic validation as described in [QWIR.md](QWIR.md) | `qwi_ir_test`, Dart `ir_test` |
| `open.ir.binary` | QWB binary using the same dialect; unknown required capabilities/chunks and unknown dialects are rejected | `qwi_ir_test`, Dart `ir_test` |
| `snapshot.immutable` | `qwi_snapshot()` captures the current state; edits, undo, transforms and project release never change it; it stays readable until its own release or context release | all native edit/transform tests, Dart `contract_test`, `transform_test`, `errors_limits_test` |
| `edit.duplicate` | Clone the selected instance bound to the same resource object at integer `(x, y)`; new order = current maximum + 1; new unique id; canvas grows right/down when needed (never shrinks); negative offsets rejected | `qwi_edit_test`, `qwi_ir_test`, Dart `contract_test`, `ir_test` |
| `edit.grayscale` | `Y = (77R + 150G + 29B + 128) >> 8`, `R=G=B=Y`, `A` unchanged; new resource, only the selected instance rebound; other bindings/sharing untouched | `qwi_edit_test`, `qwi_png_test`, Dart `contract_test`, `png_test` |
| `edit.undo` | Restore the previous state including bindings and sharing; history bounded by `max_undo_depth` (oldest dropped); empty history → `QWI_E_STATE`; no redo in ABI 1 | `qwi_edit_test`, `qwi_lifecycle_test`, `qwi_transform_test`, Dart `contract_test`, `errors_limits_test`, `transform_test` |
| `render.rgba8` | Tight, top-down, straight RGBA8; placements copied in ascending order, later overwrites earlier byte-for-byte (no blending, filtering, scaling or premultiplication); uncovered pixels `(0,0,0,0)` | all edit/IR/PNG/transform tests |
| `encode.png` | Static 8-bit colour-type-6 (RGBA) PNG via Image's pixels API; lossless for the rendered RGBA8 bytes; only IHDR/IDAT/IEND chunks (no metadata, no animation) | `qwi_png_test`, Dart `png_test`, `contract_test`, `jpeg_test` |
| `save.ir.text` | Self-contained QWIR text: one `Canvas`, one `Rgba8Image` per distinct resource object (payload embedded once as a block), one `Placement` per instance; ids, sharing, coordinates, order and pixel bytes preserved; zero instances save/reopen; save→open→save byte-identical | `qwi_ir_test`, `qwi_transform_test` (empty + after transforms), Dart `ir_test`, `transform_test` |
| `save.ir.binary` | Self-contained QWB binary with the same semantics and determinism | `qwi_ir_test`, `qwi_transform_test`, Dart `ir_test`, `transform_test` |

### M3 capabilities (new in 0.2.0)

| Capability id | Behaviour | Evidence |
|---|---|---|
| `open.jpeg` | Decode one JPEG (baseline or progressive when Image's decoder accepts it; 8-bit sample precision) through Image's public pixels API. RGB24 → straight RGBA8 with A=255; GRAY8 → RGB grey with A=255. JPEG pixels are always opaque. The stored pixel orientation is kept: **EXIF Orientation is parsed for diagnostics and never applied**; EXIF/XMP/ICC/COM metadata is ignored. Output dimensions equal the JPEG frame dimensions. Rejections: non-PNG/non-JPEG (`png.signature` token kept from M2), zero dims/short SOF/no SOS/truncated marker stream (`jpeg.header`), decoder format/decode errors incl. truncated entropy/EOI and corrupt scan headers (`jpeg.decode`), sample precision != 8 (`jpeg.precision`, unsupported), dimension/pixel limits (`limit.dimension`/`limit.pixels`), input bytes limit (`input.too_large`) | `qwi_jpeg_test`, Dart `jpeg_test` |
| `encode.jpeg` | Lossy JPEG export from the rendered canvas via Image's public pixels encoder (RGB24 input). Built-in encoder quality and subsampling only — no quality control in ABI 1. **Opaque-only rule:** every rendered pixel must have alpha 255; if any alpha != 255 the call returns `QWI_E_FIDELITY` (category `QWI_ERROR_FIDELITY_LOSS`, detail `encode.jpeg.alpha_not_opaque`) naming the first offending pixel, publishes nothing, and never drops alpha, flattens onto a background, premultiplies or substitutes PNG. The output is deterministic for one snapshot, writes no EXIF/ICC/XMP/COM metadata and no orientation (codec JFIF APP0 plus DQT/SOF/DHT/SOS/EOI only); pixels are in the canvas's existing orientation. Decoding is lossy (solid opaque red 16×16 measured max channel error 4; saturated multi-colour content can differ substantially) | `qwi_jpeg_test`, Dart `jpeg_test` |
| `edit.crop` | `qwi_crop(project, x, y, width, height)`: new canvas is `[x, x+width) × [y, y+height)` of the current canvas. A placement wholly inside keeps its id/order/same resource object and moves to `(px-x, py-y)`; wholly outside is dropped; straddling a crop edge keeps id/order, moves to the intersection offset and is rebound to a new resource holding only the intersected sub-rectangle. Placements sharing one old resource with the same intersection sub-rectangle share one new resource (derived id `<old>-crop-<left>-<top>-<w>-<h>`); different sub-rectangles get distinct resources. Uncovered pixels stay transparent black; zero instances is valid. Negative origin/zero size → `QWI_E_OUT_OF_RANGE` (`crop.region`); rectangle outside the canvas → `QWI_E_OUT_OF_RANGE` (`crop.out_of_bounds`), never clamped | `qwi_transform_test`, Dart `transform_test` |
| `edit.rotate` | `qwi_rotate(project, quarter_turns)` with 1 = 90° CW, 2 = 180°, 3 = 270° CW. Canvas and resource dimensions swap for 1 and 3. Every RGBA byte moves exactly: new local `(nx,ny)` samples old `(x=ny, y=h-1-nx)` for 1, `(w-1-nx, h-1-ny)` for 2, `(x=w-1-ny, y=nx)` for 3. New origins: 1 → `(H-py-h, px)`; 2 → `(W-px-w, H-py-h)`; 3 → `(py, W-px-w)`. Each distinct resource becomes one rotated resource with the **same resource id**; shared placements stay shared and distinct bindings stay distinct. Other values (including 0) → `QWI_E_OUT_OF_RANGE` (`rotate.quarters`) | `qwi_transform_test`, Dart `transform_test` |
| `edit.scale` | `qwi_scale(project, numerator, denominator)` with positive 32-bit integers (need not be reduced). Exact integer nearest-neighbour centre sampling: `scaled(v) = max(1, floor((v*num + floor(den/2)) / den))`; destination index `d` samples source `min(v-1, floor(((2d+1)*den) / (2*num)))`. Canvas and every resource scale by the same factor; each distinct old resource becomes one scaled resource with the **same resource id** (sharing/distinct bindings preserved). Placement origin `(px,py)` maps to `(floor((px*num+den/2)/den), floor((py*num+den/2)/den))`, clamped right/down only when `origin + scaled resource size` exceeds the scaled canvas. Zero numerator/denominator → `QWI_E_OUT_OF_RANGE` (`scale.ratio`); derived dimensions above `max_dimension` → `QWI_E_LIMIT` (`limit.dimension`); derived pixel count above `max_pixels` → `QWI_E_LIMIT` (`limit.pixels`), checked before allocation; 64-bit intermediates make extreme ratios like `UINT32_MAX/1` or `1/UINT32_MAX` safe | `qwi_transform_test`, Dart `transform_test` |
| `diagnostics.source` | `qwi_snapshot_diagnostics(snapshot, &info)` reports source provenance (`rgba8`/`png`/`jpeg`/`ir_text`/`ir_binary`), raw EXIF orientation 0..8 and whether it is present with value 2..8 (never applied), whether JPEG metadata was discarded, and whether the current rendered canvas is **fully opaque** (every alpha == 255, including uncovered pixels). Provenance travels with the state across edits/undo/transforms; it is not serialised in IR (reopening reports `ir_text`/`ir_binary`) | `qwi_jpeg_test`, `qwi_transform_test`, Dart `jpeg_test`, `transform_test` |
| `diagnostics.encode` | `qwi_encode_diagnostics(target, &info)`: PNG → `METADATA_FREE | ORIENTATION_IGNORED`; JPEG → `LOSSY | REQUIRES_OPAQUE | METADATA_FREE | ORIENTATION_IGNORED`. Unknown target → `QWI_E_INVALID_ARGUMENT` (`argument.enum`) | `qwi_jpeg_test`, Dart `jpeg_test` |

### Read-only preview additions

The final three identifiers are documented in [Preview access](PREVIEW.md).

| Capability | Operation | Verification |
|---|---|---|
| `render.region` | Intersect placements with a rectangle, preserving paint order | C and Dart preview tests |
| `preview.indexed` | Indexed decode, timing, bounded retention and independent output | C and Dart preview tests |
| `preview.rows` | Read selected RGBA spans directly through a C callback | C preview test |

### M6-1 browse additions

| Capability | Behaviour |
|---|---|
| `probe.info` | `qwi_probe_bytes` classifies encoded bytes (unknown / supported / known-unsupported / corrupt) without decoding pixels; `qwi_source_info` reports parse-only format, stored/display dimensions, raw orientation, alpha semantics, bit depth, channels, frame/page/layer/animation counts, cover, operations, limitations and content tag; `qwi_source_frame_info` reports per-index kind/dimensions/bbox/delay/loop facts without decoding |
| `probe.locatable` | `qwi_source_open_readat` opens a source from a positional `QwiReadAt` reader: bounded reads (never past total size), handle-local requested/read counters, short-read classification, no full copy |
| `thumbnail` | `qwi_source_thumbnail` produces a fit-down RGBA8 `QwiBuffer` with NEAREST mapping, no upscale, truthful source (`FULL_DECODE_SAMPLED` / `REDUCED_DECODE` / `EMBEDDED`), orientation, colour and limitation facts |
| `orientation.apply` | Browse display dimensions and `QWI_ORIENTATION_APPLY` thumbnails apply EXIF orientation once (JPEG 1..8); the editing API still never applies it |
| `format.capabilities` | `qwi_format_capabilities` returns a static per-format record (`flags`, `operations`, `limitations`, `colour_policy`, `format`) for the formats verified by this build |
| `view` | `qwi_view_create`/`qwi_view_render` render a viewport tile from a full-frame decoded raster with the frozen nearest mapping: rational scale, signed Q32.32 origin, tiles byte-identical to the whole-viewport crop, transparent outside the scaled image, per-frame (cover/pages) addressing. `QWI_VIEW_FLAG_POST_CROP` always; `NATIVE_REGION`/`FROM_CACHE` never set |
| `view.scale` | rational scale `num/den`: `sw = max(1, floor((dw*num + floor(den/2))/den))`; `QWI_VIEW_FLAG_SCALED` when the scaled dims differ from the display dims; checked 64-bit arithmetic for extreme ratios/origins |
| `view.estimate` | `qwi_view_estimate` reports decoded/working/output/cache bytes and path flags (same validation as render) without allocating pixels or decoding; budget pre-flight refuses before any full-frame decode |
| `view.orientation` | `QwiViewOptions.orientation`: APPLY (display-orientation dims, one EXIF transform, `ORIENTATION_APPLIED` only when a transform actually ran) or STORED (stored raster, no flag) |
| `budget.set` | `qwi_context_set_budget` replaces the context caps (source/decoded/working/output/cache/live jobs); 0 = default/inherit; values above hard ceilings -> `QWI_E_OUT_OF_RANGE` `budget.<category>`; exceeding at estimate/render -> `QWI_E_LIMIT` `budget.<category>` before allocation |
| `executor` | `qwi_executor_create`/`submit`/`drain`/`release`: worker-pool executor, FIFO queue, poll/wait/result/release jobs; default 1 worker, 32 queued, max_live_jobs inherited from the context budget |
| `job.cancel` | `qwi_job_cancel`: callable from any thread; queued jobs become CANCELLED immediately, running jobs stop at the next decode cancel poll, terminal jobs unchanged; never waits on the queue |
| `job.generation` | per-view uint64 generation bumped by a current submit (and by qwi_view_render); a newer current request makes older job results `QWI_E_STALE` (`job.stale`), never delivered |
| `prefetch` | `QWI_VIEW_REQUEST_PREFETCH` / `qwi_executor_set_prefetch`: lowest-priority prefetch (off by default), does not bump generation, warms the view cache; a current submit eagerly cancels queued prefetch |
| `cache` | bounded LRU cache of rendered output tiles (not decoded rasters), keyed by content tag/size+revision+frame+orientation+colour+output kind+scale+viewport+tile+origins; FROM_CACHE truthful; stats/clear/set_budget/invalidate_source/invalidate_generation; reader-backed sources are not cached |
| `accounting` | `qwi_context_accounting`: live/peak bytes for source, decoded, working, cache, output, job_metadata; cache/decode/copy counters; scratch is explicitly unknown (flag + UINT64_MAX) |
| `context.shutdown` | `qwi_context_shutdown`: refuses all new work (`context.closed`), cancels and drains jobs up to a timeout, repeatable; queries/stats/release keep working |
| `timeline` | `qwi_timeline_create/release/info/frame/at/seek_index`: host-clocked animation timing plan for APNG/GIF/animated WebP (QwiTimelineInfo/Frame/Position): per-frame delays/starts, loop wrap (infinite / N iterations / one play), finite end -> `timeline.time`, boundaries start the next frame/iteration, cover-excluded animation indexes with view_frame_index mapping, static/TIFF -> `timeline.not_animated` |

All transforms are whole-canvas, all-or-nothing edits: success publishes a new
immutable state and records the previous state for `qwi_undo`; failure leaves
the project, undo history and every existing snapshot unchanged and publishes
nothing. Transforms compose in call order and share undo history with
duplicate/grayscale.

## Recognised but unsupported / explicit rejections

| Input / request | Result | Detail token |
|---|---|---|
| JPEG export when any rendered alpha != 255 (JPEG has no alpha) | `QWI_E_FIDELITY` (category `fidelity_loss`); nothing encoded; no drop/flatten/premultiply/substitution | `encode.jpeg.alpha_not_opaque` |
| JPEG with frame sample precision != 8 (e.g. 12-bit) | `QWI_E_UNSUPPORTED` (checked from SOF before decoding) | `jpeg.precision` |
| Truncated JPEG header (no SOF/SOS, short segment, EOF in markers, zero frame dims) | `QWI_E_CORRUPT` | `jpeg.header` |
| JPEG decoder rejects entropy/scan data or header is corrupt beyond the marker walk (truncated entropy/EOI, corrupt SOS header) | `QWI_E_CORRUPT` | `jpeg.decode` |
| JPEG decoder reports an unsupported variant | `QWI_E_UNSUPPORTED` | `jpeg.unsupported` |
| Input that is neither PNG nor JPEG | `QWI_E_UNSUPPORTED` (`png.signature`, token kept from M2) | `png.signature` |
| Non-PNG/non-JPEG or malformed IR bytes / empty input | `QWI_E_CORRUPT` (`input.empty`) etc. | see API.md |
| PNG APNG/`acTL`/multi-frame, bit depth != 8, colour type outside 0/2/3/4/6 | `QWI_E_UNSUPPORTED` / `QWI_E_CORRUPT` as in M2 | `png.animated`, `png.multi_frame`, `png.bit_depth`, `png.color_type`, ... |
| Crop origin negative or width/height zero | `QWI_E_OUT_OF_RANGE`; never clamped | `crop.region` |
| Crop rectangle extends outside the canvas | `QWI_E_OUT_OF_RANGE`; never clamped or wrapped | `crop.out_of_bounds` |
| Rotate quarter-turns not 1, 2 or 3 (0, 4, 5, ... UINT32_MAX) | `QWI_E_OUT_OF_RANGE` | `rotate.quarters` |
| Scale numerator or denominator zero | `QWI_E_OUT_OF_RANGE` | `scale.ratio` |
| Scale result above `max_dimension` / `max_pixels` | `QWI_E_LIMIT`; nothing allocated/published | `limit.dimension`, `limit.pixels` |
| Unknown IR dialect types / malformed QWIR/QWB | unchanged from M2 | `ir.unknown_type`, `ir.corrupt`, ... |
| Unknown instance id / undo with empty history / released or wrong-kind handle | unchanged | `instance.not_found`, `undo.empty`, `closed.handle` |
| Unknown output format, IR encoding, operation or enum argument | `QWI_E_INVALID_ARGUMENT` | `argument.enum` |

## Editing limitations

* Any lossy **decode** other than JPEG (no HEIC/WebP/AVIF/etc. via this API);
  no animated JPEG/MPO, no JPEG 2000 through this product, no JPEG with alpha.
* JPEG encode options: quality, chroma subsampling, progressive output,
  optimised Huffman tables, restart markers, EXIF/ICC/XMP writing/orientation
  application. Encoder output is Image's built-in default.
* EXIF orientation **application** or other metadata-driven rotation on import.
  Orientation is reported (raw tag + present flag), never applied.
* Transforms on a **selected instance only** (crop/rotate/scale are whole
  canvas + all placements/resources); arbitrary-angle rotation, flip/mirror,
  shear, perspective, arbitrary resampling filters, anti-aliasing, blending,
  alpha compositing/flattening.
* PNG/JPEG metadata preservation or passthrough (ICC, EXIF, XMP, text chunks).
* Multi-page editing, edit cancellation, caller-supplied allocators and a
  worker-isolate execution policy.
* Streaming/incremental codecs, parallel codecs, benchmark
  claims; 32-bit hosts (Dart binding rejects non-64-bit layouts).
* Redo, branching history, persisted undo history across save/reopen.

## Limits

Zero in `QwiContextOptions` (or `QuirewiseImageLimits`) selects the default.
Nonzero values may only tighten a limit; a value above the hard ceiling is
rejected by context creation.  M3 transforms and JPEG use the same limits:

| Limit | Option field | Default | Hard ceiling | Applies to |
|---|---|---|---|---|
| Per-axis pixels | `max_dimension` | 8192 | 32768 | Canvas/resource dims, PNG IHDR, JPEG SOF dims, duplicate/crop/scale/rotate-derived dims, `from_rgba` |
| Pixels | `max_pixels` | 16,777,216 | 20,000,000 | Canvas and each resource, PNG/JPEG dimensions, duplicate extent, scale-derived canvas/pixels |
| Instances | `max_instances` | 64 | 4096 | Placement count/resources in a project, IR object count |
| Encoded bytes | `max_encoded_bytes` | 134,217,728 | 536,870,912 | PNG/JPEG/QWIR/QWB input; PNG/JPEG/QWIR/QWB output (checked against encoder options and re-checked after encoding) |
| Undo depth | `max_undo_depth` | 32 | 256 | Retained previous states across duplicate/gray/crop/rotate/scale; oldest dropped when full |

* JPEG decode uses the SDK limits on parsed SOF dimensions before decoding and
  passes `max_width`, `max_height`, `max_pixels`, `max_decoded_bytes =
  max_pixels*4` to Image's decoder; decoder `RESOURCE_LIMIT` maps to
  `QWI_E_LIMIT` (`jpeg.limit`). JPEG encode passes `max_pixels` and
  `max_encoded_bytes` to Image's encoder; a result over `max_encoded_bytes`
  returns `QWI_E_LIMIT` (`limit.encoded_bytes`).
* Scale limit checks happen on 64-bit derived dimensions **before** any state
  or pixel allocation; e.g. `4×4` scaled by `UINT32_MAX/1` reports
  `limit.dimension` rather than overflowing.
* QWIR text is hex-encoded (roughly 2× payload + overhead), QWB is roughly
  payload + graph overhead; a maximal default-limits image may need a larger
  `max_encoded_bytes` to save as text. PNG/JPEG output sizes count against
  `max_encoded_bytes`; JPEG is commonly far smaller than the raw RGBA bytes.

## Determinism and byte-level guarantees

* Straight alpha: `from_rgba -> render` and `open_bytes(RGBA PNG) -> render`
  preserve every RGBA byte (including RGB under A=0 and partial alpha).
* Rows are tight: `render` size is exactly `width*height*4`; no padding.
* PNG encode is lossless for rendered pixels, 8-bit RGBA, only IHDR/IDAT/IEND.
* JPEG decode: source RGB/grey values are quantised by the codec; the decoded
  RGBA alpha is exactly 255 for every pixel; orientation is stored, not
  applied; metadata is not represented.
* JPEG encode is deterministic for a snapshot at the linked Image's default
  quality; it is lossy (decoding does not return the original pixels) and
  refuses non-opaque canvases.
* Rotate/scale preserve every RGBA byte under their documented mapping
  (including alpha; alpha 0/64/... move unchanged; rotation never premultiplies).
  Scale is nearest-neighbour replication/centre sampling, no filtering.
* Crop keeps full-inside resources as the same object; clipped resources are
  new pixel-exact sub-rectangles; identities/sharing rules are deterministic
  (derived ids plus collision suffixes).
* Save→open→save is byte-identical for both QWIR text and QWB binary, including
  after transforms and for zero-instance projects.
* Rasterization is a byte copy: later placements replace every covered pixel
  (including alpha), no blending; overlaps are defined by paint order.

## Diagnostics and status additions (M3)

* `QWI_E_FIDELITY = 13` (name `fidelity`) appended to `QwiStatus`; existing
  codes 0..12 and their names/values unchanged. Its category is the existing
  `QWI_ERROR_FIDELITY_LOSS = 9` (now produced, no longer reserved); Dart maps
  it to `ImageFailure.fidelityLoss`.
* `QwiSnapshotDiagnostics` (16 bytes): `struct_size`, `flags`
  (`QWI_SNAPSHOT_INFO_LOSSY_SOURCE`, `_EXIF_ORIENTATION`, `_METADATA_DISCARDED`,
  `_OPAQUE`), `source_format` (`QwiSourceFormat` 1..5), `exif_orientation` 0..8.
  `LOSSY_SOURCE` means the state originated from a JPEG decode; it remains set
  across edits/transforms of that project and is not set after an IR reopen.
  `EXIF_ORIENTATION` is set only when the raw tag is in 2..8 (requires a
  transform); the value 1 is reported raw without the flag. `METADATA_DISCARDED`
  is set for JPEG inputs carrying APP1..APP15 or COM (EXIF, XMP, ICC, Adobe,
  comments); APP0 JFIF alone is not counted. `OPAQUE` is computed from the
  current state's rendered alpha coverage (uncovered pixels count as 0).
* `QwiEncodeDiagnostics` (16 bytes): `struct_size`, `format`, `flags`
  (`QWI_ENCODE_INFO_LOSSY`, `_REQUIRES_OPAQUE`, `_METADATA_FREE`,
  `_ORIENTATION_IGNORED`), `reserved` 0.  PNG flags: `METADATA_FREE |
  ORIENTATION_IGNORED`; JPEG flags: `LOSSY | REQUIRES_OPAQUE | METADATA_FREE |
  ORIENTATION_IGNORED`.

## Version of the format/dialect

* Dialect namespace `org.quirewise.image`, version `1`, host module `image`
  (unchanged by M3; transforms and provenance are state properties, not new IR
  types).
* QWIR text prototype `0.1` and QWB binary prototype `0.1` produced by the
  linked Quirewise IR 0.1.0; prototypes, not frozen standards.
* Product/native release `0.5.0` with ABI major `1` (appended
  symbols/status/buffer format/structures only); Dart package
  `quirewise_image` `0.5.0`.
  The SDK exposes 116 symbols and 52 capability IDs.
* Capability id syntax: lowercase ASCII letters/digits in non-empty segments
  separated by `.` or `_` (no leading, trailing or doubled separator); e.g.
  `thumbnail`, `view.path` and `loss.decode_report`.  The underscore in
  `loss.decode_report` is part of the published M7 id and is not renamed.

## M6-1 browse additions (probe, source, frame facts, thumbnails)

Appended to ABI 1: 10 symbols (55 exports), 5 capability ids above, statuses
`QWI_E_STALE = 15` and `QWI_E_TIMEOUT = 16` (names `stale`, `timeout`; produced
by the later M6-3 job API), new structures only, and a separate
`qwi_browse_abi_check()` layout gate. `QWI_BROWSE_API_VERSION` is 1. See
[API.md §11](API.md#11-m6-1-browse-additions-source-probe-frames-thumbnails)
and the contract comments in `qwi_browse.h`.

* **Classification.** `qwi_probe_bytes` returns `QWI_OK` with
  `QwiSourceInfo.detect` = unknown / supported / known-unsupported / corrupt,
  without decoding pixels and without context limits. `qwi_source_open_bytes` /
  `qwi_source_open_readat` accept only supported content:
  `QWI_E_UNSUPPORTED` + `probe.unknown_format` or `probe.known_unsupported`,
  `QWI_E_CORRUPT` + `probe.corrupt` (zero-length input: `input.empty`).
  Parsed header dimensions above the context limits return `QWI_E_LIMIT` +
  `limit.dimension` / `limit.pixels` before any pixel allocation (e.g. a
  header-valid 100000x100000 PNG). Extensions are never consulted; wrong
  extensions decode by content.
* **Orientation (browse only).** Display dimensions are post-orientation:
  EXIF orientation n = 1..4 keeps stored dimensions, 5..8 swaps them; the
  mapping is the eight-case EXIF transpose. `QWI_ORIENTATION_APPLY` is the
  thumbnail default; `QWI_ORIENTATION_STORED` returns stored pixels. A decoder
  that already returns upright pixels sets `QWI_SOURCE_FLAG_ORIENTATION_APPLIED`
  and nothing is applied twice. The editing API is unchanged: JPEG import
  never applies orientation.
* **Frame indexes.** Addressable index space = `0 .. frame_count-1`; see
  API.md §11.2. A separate APNG cover is index 0 kind `QWI_FRAME_COVER` and is
  excluded from `animation_frame_count`; the animation frames follow it. The
  cover is never counted as animation support. TIFF pages and PSD layers keep
  their independent per-index geometry; indices outside the range are
  `QWI_E_OUT_OF_RANGE` (`frame.index`).
* **Thumbnail geometry.** Contain fit, never upscale:
  `dw<=bw && dh<=bh` -> `(dw,dh)`; otherwise `f=min(bw/dw,bh/dh)` and
  `dst=max(1,floor(d* f+0.5))`. NEAREST only:
  `src_x=min(dw-1,floor((2*dx+1)*dw/(2*dst_w)))` (same on y) on
  display-oriented pixels. `box_width`/`box_height` one zero = the other side;
  both zero = `QWI_E_OUT_OF_RANGE` (`thumbnail.box`). Only
  `QWI_THUMB_NEAREST` and `QWI_COLOUR_CODEC_RGBA8` are implemented and
  advertised. The full-decode+NEAREST path is the baseline; `EMBEDDED` and
  `REDUCED_DECODE` are reported only when that path actually ran.
* **Limitations are explicit.** `QwiSourceInfo.limitations` and
  `QwiThumbnailInfo.limitations` carry `QWI_LIMIT_ALPHA_NOT_PRESERVED` when the
  decoder flattens source alpha, and `QWI_LIMIT_COLOUR_UNMANAGED` for every
  source (codec sample values, no ICC/gamma).  Since the m63 Image/TIFF
  handover TIFF RGBA ExtraSamples=2 (unassociated/straight alpha) is preserved
  exactly (alpha STRAIGHT, no alpha limitation, REQUIRE_ALPHA_EXACT succeeds);
  TIFF ExtraSamples=1 (associated alpha) is still flattened and reported
  `QWI_ALPHA_ASSOCIATED` + `QWI_LIMIT_ALPHA_NOT_PRESERVED`; GIF transparency is
  preserved after the M6-1 GIF straight-alpha fix.
  `QWI_THUMB_OPTION_REQUIRE_ALPHA_EXACT` makes a flattening request fail with
  `QWI_E_UNSUPPORTED` (`alpha.unsupported`) instead of returning flattened
  pixels; without it, flattened output is returned but the limitation flag is
  always set. Full exact-alpha claims rely on APNG, lossless animated WebP, GIF
  with transparency, PNG and now straight-alpha TIFF pages.
* **Read accounting.** `QwiSourceInfo.requested_bytes` / `read_bytes` are
  handle-local counters from the SDK reader wrapper. A copied source counts
  the initial copy; borrowed bytes count no copy; readat sources count actual
  reader calls. In this revision Image's `info_from` materialises the whole
  declared range, so a positional source reports `requested_bytes ==
  read_bytes == total_bytes` after open (never more); later frame_info /
  thumbnail calls read again and increase the counters. A short read before
  `total_size` is `QWI_E_CORRUPT` with category `io` and detail
  `source.short_read`; a short read at EOF ends as `probe.corrupt`. The reader
  is never asked past `total_size`.
* **Sharing.** `qwi_source_share` shares copied-byte sources into another
  context (immutable content refcounted, already-parsed facts reused, its own
  zero counters); borrowed-byte and readat sources are not shareable
  (`source.not_shareable`). Releases are idempotent; buffers remain valid
  after source release until `qwi_buffer_release()` / context release.
* **Not in M6-1:** viewport/scale/tiling (`qwi_view_*`), async jobs/cancel
  generations (`qwi_executor_*`, `qwi_job_*`), cache/budget accounting
  (`qwi_cache_*`, `qwi_context_set_budget`), timeline/pages playback
  (`qwi_timeline_*`). `QWI_OP_REGION_NATIVE` is never set; no native region
  decoder exists at baseline. M6-2 adds the view/estimate/budget slice below;
  M6-3..M6-4 are separate stages.


## M6-2 view additions (QwiView, estimate, context budget)

Appended to ABI 1: 5 symbols (60 exports), 5 capability ids above and five new
structures (`QwiViewOptions` 36, `QwiViewRequest` 72, `QwiViewResult` 72,
`QwiViewCost` 88, `QwiBudget` 64). No existing struct/symbol changed; the
M6-1 `QwiBrowseAbiCheck`/`QwiBrowseLayout` gate is unchanged. Full contract:
[API.md §12](API.md#12-m6-2-view-additions-qwiview-cost-estimate-context-budget)
and the comments in `qwi_browse.h`.

* **Path truthfulness (POST_CROP only).** Every view is a full-frame decode of
  the selected frame, then the SDK's nearest mapping/crop. `QWI_VIEW_FLAG_POST_CROP`
  is always set; `QWI_VIEW_FLAG_NATIVE_REGION` and `QWI_VIEW_FLAG_FROM_CACHE`
  are never set in M6-2. No native region/row decoder is claimed. The M6-2
  full-frame decode uses Image's browse decode at the exact frame dims; A's
  M6-2 region entry is `FULL_DECODE_THEN_CROP` only as well.
* **Geometry.** Display dims `(dw,dh)` after the orientation policy;
  `sw = max(1, floor((dw*num + floor(den/2))/den))`, `sh` likewise;
  `sx = floor(origin_x_q32/2^32) + vx`, `sy` likewise (arithmetic floor for
  negatives); inside `0<=sx<sw && 0<=sy<sh`:
  `dx = min(dw-1, floor(((2*sx+1)*dw)/(2*sw)))`,
  `dy = min(dh-1, floor(((2*sy+1)*dh)/(2*sh)))` (canonical v2 rounded scaled
  destination, same as thumbnails and codec `sampling=2`); otherwise
  `(0,0,0,0)`. Output is tight top-down straight RGBA8. A tile equals the
  matching crop of the whole-viewport render byte-for-byte.
* **Request validation.** zero viewport -> `QWI_E_OUT_OF_RANGE`
  `view.viewport`; zero scale -> `QWI_E_OUT_OF_RANGE` `view.scale`; tile all
  four zero = whole viewport, otherwise non-empty and inside the viewport or
  `QWI_E_OUT_OF_RANGE` `view.tile`; frame >= frame_count -> `QWI_E_OUT_OF_RANGE`
  `frame.index`; invalid enum/request flags -> `QWI_E_INVALID_ARGUMENT`
  `argument.enum`; headers -> `QWI_E_ABI` `browse.struct_size` /
  `browse.version`; nonzero reserved -> `browse.reserved`. Failure clears the
  result and returns no buffer.
* **Orientation.** `QwiViewOptions.orientation` default APPLY (1) maps display
  pixels; STORED (0) maps the stored raster (a pending-rotation JPEG uses
  stored dims). `QWI_VIEW_FLAG_ORIENTATION_APPLIED` is set only when an EXIF
  transform actually ran: never for identity orientation, a decoder that
  already returns upright pixels, or STORED. This differs from the M6-1
  thumbnail's `orientation_applied` 0/1 value, which is 1 for any AUTO
  thumbnail whose source carries a tag (including identity 1). `SCALED` is set
  when `sw!=dw` or `sh!=dh`. Application order per frame.
* **Frames.** Frame indexes are the M6-1 addressable space: APNG cover is
  index 0 and 1.. are animation; GIF/WebP animation frames and TIFF pages
  6x4/3x5/8x2 keep their own dims (the per-frame thumbnails agree byte-for-byte
  with the view). Tiered pages are not composited; each page is its own frame.
* **Costs and estimate.** `decoded_bytes` = full-frame decode raster in
  A's codec out_format (stored dims x bytes/px; equals `QwImagePixelsStats.decoded_bytes`),
  `working_bytes` = `dw*dh*4` display RGBA8 staging, `output_bytes` =
  tile_w*tile_h*4, `cache_bytes` = 0. `qwi_view_estimate` reports the same
  geometry/flags the render would use without allocating pixels or decoding.
  A's stats can be smaller than the conservative estimate for content-dependent
  codec formats: optimized GIF frames that turn out opaque decode RGB24
  (288 B) while the source out_format implies RGBA32 (384 B estimate);
  `QwiViewResult.decoded_bytes` is the actual stat. The estimate of
  single-frame positional sources does not touch the reader.
* **Budgets.** `qwi_context_set_budget` replaces the effective caps; 0 restores
  the default/inherit value (source = `max_encoded_bytes`; decoded, working,
  output = `max_pixels*4`; cache = 0 no retention; live jobs = 0 default
  scheduling). A nonzero value above its hard ceiling is
  `QWI_E_OUT_OF_RANGE` `budget.<category>` and changes nothing. Pre-flight
  before any full-frame decode: source -> decoded -> working -> context
  `max_dimension`/`max_pixels` on the tile -> output; failure is `QWI_E_LIMIT`
  `budget.<category>` (or `limit.dimension`/`limit.pixels`), publishes
  nothing and leaves the same handle usable for a smaller request. A restored
  budget (zeros) lets the original request succeed again. `max_cache_bytes`
  and `max_live_jobs` are stored for M6-3; no cache/job exists in M6-2.
* **Lifetime.** A view holds a reference to the source's immutable content:
  releasing the source does not invalidate it. Views are context-owned like
  every handle; `qwi_context_release` frees them. `generation` on
  `QwiViewResult` bumps by 1 per `qwi_view_render` call on the view.
* **M6-2 limits, now lifted in M6-3.** No ICC/gamma or blending at view time
  (codec samples, RGBA8).  Since the m63 Image/TIFF handover TIFF
  ExtraSamples=2 straight-alpha pages are view-exact; ExtraSamples=1
  associated alpha is still flattened (check `QwiSourceInfo.alpha` /
  `limitations`, as a view result has no limitation field).  Async
  jobs/cancel/generations, cache objects, accounting and context shutdown are
  provided in M6-3 (next section).  Timeline is provided in M6-4 (later section).


## M6-3 async executor, jobs, prefetch, cache, accounting, shutdown

39 capability ids: the M6-2 table plus `executor`, `job.cancel`,
`job.generation`, `prefetch`, `cache`, `accounting`, `context.shutdown`
(appended in that order).  Nineteen new exports (79 total).  The M6-1
`QwiBrowseAbiCheck` gate is unchanged; M6-3 structures carry
`struct_size`/`version` and are validated per call.  The 40-byte
`QwiViewOptions` replaces the 36-byte M6-2 layout, which is still accepted as
legacy (cache NULL, revision 0).

* **Executor.** `qwi_executor_create(context, options, &ex)`.  Defaults:
  1 worker (1..64), queue_depth 32 (1..4096 queued), prefetch_enabled 0,
  max_live_jobs 0 -> min(nonzero context `budget.max_live_jobs`,
  worker_count + queue_depth) (1..4096).  Bad options ->
  `executor.options` / `argument.enum` / `browse.reserved`.  Submit validates
  the request exactly like estimate/render (same errors; budget pre-flight at
  submit, `QWI_E_LIMIT budget.live_jobs` at the queue/live cap) and on
  failure creates no job.  `qwi_executor_release` cancels pending + running
  work and returns when its workers stop; job handles stay valid until
  `qwi_job_release`.  `qwi_executor_drain(ex,timeout_ms)` returns OK or
  `QWI_E_TIMEOUT executor.timeout`.
* **Jobs.** States QUEUED 0 / RUNNING 1 / SUCCEEDED 2 / FAILED 3 /
  CANCELLED 4.  `qwi_job_wait` returns OK for any terminal state and
  `QWI_E_TIMEOUT job.timeout` when still queued/running (0 immediate,
  `QWI_WAIT_INFINITE`); `qwi_job_poll` never waits.  `qwi_job_result` before
  terminal -> `QWI_E_STATE job.not_ready`; cancelled -> `QWI_E_CANCELLED
  job.cancelled`; failed -> the original error; succeeded but a newer current
  submit/render on the same view bumped the generation -> `QWI_E_STALE
  job.stale` with NULL buffer.  Success + current returns a fresh NEW
  `QwiBuffer` on every call (job's own copy until release).  `qwi_job_cancel`
  is safe from any thread: queued -> CANCELLED immediately; running -> stops
  at the next decode cancel poll; terminal unchanged; cancel latency does not
  depend on queue length.  `qwi_job_release` is idempotent; after release
  calls return `QWI_E_CLOSED closed.handle`.
* **Generation/prefetch.** A current submit bumps the view's shared uint64
  generation (same counter as `qwi_view_render`, which also bumps it on a
  rejected request) and eagerly cancels queued prefetch for that view.  A
  prefetch submit does not bump and carries the current generation.  Prefetch
  is off by default; without it `QWI_VIEW_REQUEST_PREFETCH` -> `QWI_E_UNSUPPORTED
  view.prefetch_disabled`; render/estimate reject the bit with `argument.enum`.
  `qwi_executor_set_prefetch(ex,0)` cancels queued prefetch.
* **Cache.** Rendered output tiles only (no decoded-raster cache).  Key:
  source content_tag + total_bytes, view revision, frame, orientation,
  colour_policy, output kind (1 = RGBA8 view tile), scale num/den, viewport
  w/h, resolved tile x/y/w/h, origin_x/y_q32.  Only sources with
  `QWI_SOURCE_FLAG_CONTENT_TAG_KNOWN` (byte sources) are cached; reader
  handles are not (accepted limitation).  LRU with max_bytes (0 = disabled),
  max_entries (0 = no cap), max_entry_bytes (0 = no cap); context
  `budget.max_cache_bytes` (when nonzero) is a further cap.  Hit: new
  `QwiBuffer` copy, `QWI_VIEW_FLAG_FROM_CACHE`, decoded_bytes 0,
  working_bytes 0, cache_bytes = entry bytes; generation still bumps for a
  sync render.  Miss: decode; admitted -> cache_bytes = entry bytes else 0.
  Jobs are cache-aware too: a hit returns FROM_CACHE; prefetch warms the
  cache for later current jobs/renders; results still pass the generation
  check.  `qwi_view_estimate` never consults the cache.  `qwi_cache_stats`
  reports hits, misses, evictions, entries, bytes, peak_bytes, stores,
  rejected_too_large, invalidations and the three caps.  `qwi_cache_clear`
  empties entries/bytes but keeps cumulative counters and peak.
  `qwi_cache_set_budget(cache,max_bytes)` changes the cap.  Invalidation:
  `qwi_cache_invalidate_source(cache, content_tag)`;
  `qwi_cache_invalidate_generation(cache, revision)` removes entries whose
  view revision equals the argument (not the view generation counter).
  Releasing a cache detaches it from live views.
* **Accounting.** `qwi_context_accounting`: live+peak bytes for source
  (immutable copied source), decoded (codec raster during render), working
  (display RGBA8 staging), cache (retained entries), output (all live
  QwiBuffer pixel bytes), job_metadata (job bookkeeping while a handle
  exists); cache_hits/cache_misses/cache_evictions/decode_calls/copy_calls;
  peaks are high-water marks since context creation.  `flags` always has
  `QWI_ACCOUNTING_FLAG_SCRATCH_UNKNOWN`; `scratch_peak_bytes` = UINT64_MAX
  (codec scratch is not observable).
* **Shutdown.** `qwi_context_shutdown(ctx,timeout_ms)` marks the context shut
  down, cancels queued+running jobs of every executor and waits up to the
  timeout (OK / `QWI_E_TIMEOUT context.timeout`), repeatable and idempotent.
  Afterwards source open (bytes and readat), view create, executor/cache
  create, submit and sync render return `QWI_E_CLOSED context.closed`.
  Queries, stats, poll/wait/result/cancel/release still work; buffers
  returned before shutdown stay valid until released.  `qwi_context_release`
  shuts down and frees.
* **Error tokens added:** `context.closed`, `closed.handle`,
  `view.prefetch_disabled`, `executor.options`, `budget.live_jobs`,
  `job.not_ready`, `job.cancelled`, `job.stale`, `job.timeout`,
  `executor.timeout`, `context.timeout`; also `argument.context` when a view
  names a cache from another context.
* **Not claimed in M6-3:** decoded-raster caching, reader-backed source
  caching, prefetch admission beyond the cache/queue limits, cancellation of
  the reader materialisation inside Image, scratch-byte accounting.


## M6-4 timeline (host-clocked animation)

40 capability ids: the M6-3 table plus `timeline` (appended).  Six new exports
(85 total): `qwi_timeline_create`, `qwi_timeline_release`, `qwi_timeline_info`,
`qwi_timeline_frame`, `qwi_timeline_at`, `qwi_timeline_seek_index`.

* **Scope.** A `QwiTimeline` is a context-owned, read-only timing plan over an
  animated source (APNG, GIF, animated WebP).  `qwi_timeline_create(source,&tl)`
  reads the engine's parsed facts (QwiFrameInfo delay_ms / loops / has_loop)
  and never decodes pixels.  Static PNG/JPEG, multi-page TIFF, cover-only and
  other non-animated sources -> `QWI_E_UNSUPPORTED` `timeline.not_animated`
  (no handle).  No timers/threads: the host passes elapsed time to
  `qwi_timeline_at()`.  Create is new work: after `qwi_context_shutdown` ->
  `QWI_E_CLOSED` `context.closed`; the queries stay usable after shutdown.
  A timeline holds a source reference, so the source may be released first.
  `qwi_timeline_release` is a no-op for NULL / already released.
* **Frame indexes.** Timeline frame indexes count animation frames only (cover
  excluded).  `QwiTimelineFrame.view_frame_index` is the index to pass to
  `QwiViewRequest.frame`/`qwi_source_frame_info`: animation index + 1 for an
  APNG with a separate cover (cover is view frame 0), equal otherwise.
* **Timing.** `QwiTimelineInfo` = frame_count, has_loop, loops,
  total_duration_ms (sum of delays = one iteration).  has_loop=1 loops=0 =
  infinite (wrap any uint64 time); has_loop=1 loops=N = iterations 0..N-1,
  time >= N*total -> `QWI_E_OUT_OF_RANGE` `timeline.time` (N*total overflow-
  checked; a limit above UINT64_MAX is effectively unbounded); has_loop=0 =
  one play, time >= total -> same error.  Boundaries start the next frame /
  next iteration.  All-zero delays: only time 0 valid (frame 0, iteration 0),
  any greater time -> timeline.time.
* **Position fields (accepted clarification c2710cf).** `frame_index`,
  `frame_delay_ms`, `iteration`, `local_ms` = time since the ITERATION's
  start (0 .. total-1), `frame_start_ms` = frame offset in one iteration,
  `iteration_start_ms` = absolute iteration start, `frame_local_ms` =
  local_ms - frame_start_ms (0 .. delay-1).  Frozen corpus checks: APNG
  blend/dispose delays 100/200/300/100/50 total 750 loops 3 has_loop 1
  (t=2249 -> frame 4, iteration 2, local_ms 749, frame_start 700,
  frame_local 49, iteration_start 1500; 2250 OOR); cover APNG 200/300 total
  500 loops 1 (cover excluded, 2 frames; 500 OOR); GIF dispose2 80/160/240/100
  total 580 loops 3 (579 -> frame 3, iteration 0, local 579; 580 ->
  frame 0, iteration 1; 1740 OOR); GIF optimized 60/120/180/90 total 450
  loops 0 has_loop 1 infinite (t=10000 -> frame 1, iteration 22, local_ms 100,
  frame_start 60, frame_local 40, iteration_start 9900); WebP
  70/140/210/280 total 700 loops 2 (700 -> frame 0, iteration 1; 1400 OOR).
* **Seek.** `qwi_timeline_seek_index(tl,index,&pos)` -> start of animation
  frame index in iteration 0: iteration 0, local_ms = frame_start_ms =
  starts[index], frame_local_ms 0, iteration_start_ms 0; index out of range
  -> `frame.index`.  `qwi_timeline_frame(tl,index,&frame)` gives
  delay_ms/start_ms/view_frame_index (OOB -> frame.index).
* **Reference readback (m64 tests).** Composed frames rendered through
  `qwi_view_render` with `QwiViewRequest.frame = view_frame_index` equal the
  reference RGBA dumps for all APNG blend/dispose frames (5), cover +
  cover animation frames (cover excluded from timeline, mapping +1 included),
  GIF dispose2 and optimized (4+4), WebP (4), and TIFF pages 0..2 via view
  (no timeline, `timeline.not_animated`).
* **Not claimed:** timers, playback threads, audio, editing timelines,
  reverse seeking beyond frame starts, frame-index == time for static sources.

## M7 additions (ABI major still 1; 45 capability ids, 111 exports)

M7 appends three symbols in the first milestone and three more file/reader
symbols; the capability table appends `probe.locatable.file`, `reader.stats`,
`view.path`, `view.cache.default` and `memory.budget` (45 ids).  The existing
ids `view`, `cache` and `accounting` now describe the M7 behaviour below.

| id | supported |
|---|---|
| `probe.locatable.file` | `qwi_source_open_path` / alias `qwi_source_open_file`: native-owned UTF-8 file handle (Windows CreateFileW + OVERLAPPED ReadFile; Linux open + pread, 64-bit offsets), thread-safe positional reads on any executor thread, handle closed with the source/context |
| `reader.stats` | `qwi_source_reader_stats` (`QwiReaderStats`, 104 B): calls, requested/read bytes, max request, min/max offset range, short reads; optional reset; includes open/plan/read traffic |
| `view.path` | `qwi_view_path`: path (1/2/3), fallback reason, native_region, working/output bytes and scan rows without allocating pixels or reading the source; plan and render agree |
| `view.cache.default` | reader-backed view with cache == NULL: internal cache bounded by min(32 MiB, total/4), lazy, charged to CACHE/total; disable with `QWI_VIEW_OPTION_NO_DEFAULT_CACHE` or an explicit max_bytes=0 cache |
| `memory.budget` | `qwi_context_set_memory_budget` / `qwi_context_memory_usage`: default 256 MiB unified session total; reserve-before-allocation for source/decoded/working/output/cache/job/in-flight; bytes + peaks + scratch status; explicit 128 MiB verified |

Changed semantics (reported truthfully, never hidden):

* `view`: reader-backed sources use a persistent per-view Image stream
  session (bounded checkpoint index, per-view serialisation) when the installed
  Image provides the plan/session surface; plan chooses native (path 2 or 3) or
  fallback.  Native paths set `QWI_VIEW_FLAG_NATIVE_REGION`; full-decode
  fallbacks set `QWI_VIEW_FLAG_POST_CROP`.  Animated/multi-frame PNG layouts,
  orientation-required requests and unsupported formats are reported as
  fallbacks (never a silent native claim); static Adam7 interlaced PNG uses the
  native sequential stream without a whole-frame raster; a fallback is admitted only when
  its whole requirement fits the session total (S-PNG324-class streams never
  fall back).  At 1:1 inside the source a source window is used for
  random-access codecs (BMP/TIFF); scaled requests use a rational origin.
* `cache`: reader sources are cached under their per-open identity + total
  size + revision (a reopened/replaced path is a fresh identity).  Reader
  views default to the internal cache above.  Scaled-window entries
  (whole-viewport renders; whole scaled image when it fits, otherwise the
  clipped viewport plus pan margin up to 1920x1080 -> 3840x2160 at a 32 MiB
  cap) serve later viewports/tiles at the same scale as pure crops
  (`FROM_CACHE`, 0 decode, 0 reader traffic).  Tile requests inside a larger
  viewport never build a window.  Zero cache budget, LRU eviction and pressure
  reclaim remain; a cancelled or superseded request never writes the cache.
* `accounting`: category `working` now includes persistent stream
  session/index bytes while a reader view is alive; `scratch_peak_bytes` is
  exact for streaming paths (flag clear once only exact streaming decodes ran)
  and `QWI_ACCOUNTING_FLAG_SCRATCH_UNKNOWN` is set from context creation until
  the first exact stream decode and permanently after any full-frame fallback
  (its scratch is not observable).  `QwiMemoryUsage` (192 B, legacy 72 B
  accepted) adds per-category live/peak, `scratch_peak_bytes` and flags.

Limits not claimed: colour management/ICC/gamma (codec RGBA8 only; ICC/gamma
sources flagged `QWI_LIMIT_COLOUR_UNMANAGED`); >8-bit exact output (flagged
`QWI_LIMIT_BIT_DEPTH_REDUCED`); a single output raster above 20,000,000
pixels (ABI hard ceiling — split into viewports/tiles); progressive JPEG until
its codec package reports a stream plan (currently fallback); static Adam7
interlaced PNG streams natively, while animated PNG and other non-streaming
layouts may still be refused when the full-decode fallback does not fit the
session budget.

### M7.1 POSIX read-ahead (Linux)

`qwi_source_open_path/open_file` sources on POSIX may prefetch a **sequential PNG
stream** (native path 3, `png` only) with an 8 MiB ring + 1 MiB chunk buffer:
9 MiB admitted to `working` before the thread starts and released when the
decode returns.  Not used for BMP/TIFF/BigTIFF random blocks, JPEG,
interlaced/fallback, thumbnails, caller-reader sources or Windows.  On tight
budgets the ring admission fails and the decode continues synchronously (never
refused because of the ring).  While active, `QwiReaderStats` counts real file
I/O (background + synchronous preads; ring hits not double-counted), so
`bytes_read` may exceed the decoder's logical requests by at most the 8 MiB
ring; outside the window counters keep the callback-call meaning.  No
background read survives a decode return/cancel/cache hit/render return.
