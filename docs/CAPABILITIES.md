# Capabilities (native ABI 1, including unreleased preview support)

This table is authoritative for what the product actually supports. The
static table returned by `qwi_capabilities()` lists exactly the implemented and
tested features below; absence means "not supported in ABI 1", not "unknown".
Every "supported" row is exercised by the C test suite and/or the real-library
Dart tests (see [VERIFICATION.md](VERIFICATION.md)).  M3 additions keep the
same ABI major 1 and append symbols, one status (`QWI_E_FIDELITY = 13`), one
buffer format (`QWI_BUFFER_JPEG = 5`) and two structures; no existing
signature, numeric value or structure layout changed.

## Published capabilities (22 ids, in table order)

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
* Product/native release `0.2.0` with ABI major `1` (appended symbols/status/
  buffer format/structures only); Dart package `quirewise_image` `0.2.0`.
