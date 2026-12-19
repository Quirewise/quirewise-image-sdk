# Capabilities (native ABI 1, product 0.1.0, M2 candidate)

This table is authoritative for what the product actually supports. The
static table returned by `qwi_capabilities()` lists exactly the implemented and
tested features below; absence means "not supported in ABI 1", not "unknown".
Every "supported" row is exercised by the C test suite and/or the real-library
Dart tests (see [VERIFICATION.md](VERIFICATION.md)).

## Published capabilities

| Capability id | Behaviour | Evidence |
|---|---|---|
| `open.rgba8` | `qwi_from_rgba`: tight, top-down, straight RGBA8 (`width*height*4` bytes, no row padding); dimensions positive, within limits; alpha copied verbatim, never premultiplied | `qwi_edit_test`, `qwi_lifecycle_test`, `qwi_png_test` (grayscale alpha), Dart `contract_test`, `png_test` |
| `open.png.static8` | One static 8-bit PNG, colour types 0 (grey), 2 (RGB), 3 (indexed, incl. `tRNS`), 4 (grey+alpha), 6 (RGBA); expanded to straight RGBA8 with A=255 where the source has no alpha; alpha from `tRNS`/RGBA preserved exactly | `qwi_png_test`, Dart `png_test` |
| `open.ir.text` | QWIR 0.1 text using the `org.quirewise.image` v1 dialect (module `image`); semantic validation as described in [QWIR.md](QWIR.md) | `qwi_ir_test`, Dart `ir_test` |
| `open.ir.binary` | QWB binary using the same dialect; unknown required capabilities/chunks and unknown dialects are rejected | `qwi_ir_test`, Dart `ir_test` |
| `snapshot.immutable` | `qwi_snapshot()` captures the current state; edits, undo and project release never change it; it stays readable until its own release or context release | all edit/IR tests, Dart `contract_test`, `errors_limits_test` |
| `edit.duplicate` | Clone the selected instance bound to the same resource object at integer `(x, y)`; new order = current maximum + 1; new unique id; canvas grows right/down when needed (never shrinks); negative offsets rejected | `qwi_edit_test`, `qwi_ir_test`, Dart `contract_test`, `ir_test` |
| `edit.grayscale` | `Y = (77R + 150G + 29B + 128) >> 8`, `R=G=B=Y`, `A` unchanged; new resource, only the selected instance rebound; other bindings/sharing untouched | `qwi_edit_test`, `qwi_png_test`, Dart `contract_test`, `png_test` |
| `edit.undo` | Restore the previous state including bindings and sharing; history bounded by `max_undo_depth` (oldest dropped); empty history → `QWI_E_STATE`; no redo in ABI 1 | `qwi_edit_test`, `qwi_lifecycle_test`, Dart `contract_test`, `errors_limits_test` |
| `render.rgba8` | Tight, top-down, straight RGBA8; placements copied in ascending order, later overwrites earlier byte-for-byte (no blending, filtering, scaling or premultiplication); uncovered pixels `(0,0,0,0)` | all edit/IR/PNG tests |
| `encode.png` | Static 8-bit colour-type-6 (RGBA) PNG via Image's pixels API; lossless for the rendered RGBA8 bytes; no animation chunks | `qwi_png_test`, Dart `png_test`, `contract_test` |
| `save.ir.text` | Self-contained QWIR text: one `Canvas`, one `Rgba8Image` per distinct resource object (payload embedded once as a block), one `Placement` per instance; ids, sharing, coordinates, order and pixel bytes preserved; save→open→save byte-identical | `qwi_ir_test`, Dart `ir_test`, `contract_test` |
| `save.ir.binary` | Self-contained QWB binary with the same semantics and determinism | `qwi_ir_test`, Dart `ir_test`, `contract_test` |

## Recognised but unsupported (explicit failures)

| Input / request | Result | Detail token |
|---|---|---|
| Non-PNG bytes to `qwi_open_bytes` | `QWI_E_UNSUPPORTED` (category `unsupported`) | `png.signature` |
| APNG / any PNG with an `acTL` chunk, or a PNG exposing != 1 frame | `QWI_E_UNSUPPORTED`; never decoded as its first frame | `png.animated` / `png.multi_frame` |
| PNG bit depth != 8 (including 16-bit and 1/2/4-bit) | `QWI_E_UNSUPPORTED`; never reduced to 8 bits | `png.bit_depth` |
| PNG colour type outside {0, 2, 3, 4, 6} at depth 8 | `QWI_E_UNSUPPORTED` | `png.color_type` |
| Truncated / structurally corrupt / CRC-invalid PNG | `QWI_E_CORRUPT`; no project handle published | `png.truncated` / `png.header` / `png.decode` |
| JPEG output (`qwi_encode(..., QWI_OUTPUT_JPEG)`) | `QWI_E_UNSUPPORTED`; never drops alpha or substitutes PNG | `encode.jpeg.unsupported` |
| Unknown output/encoding/operation enum values | `QWI_E_INVALID_ARGUMENT` | `argument.enum` |
| Unknown dialect types in QWIR/QWB (e.g. foreign PDF types) | `QWI_E_UNSUPPORTED`, category `missing_dialect`; no partial import | `ir.unknown_type` |
| Malformed QWIR/QWB, missing required properties, wrong value kinds | `QWI_E_CORRUPT` | `ir.corrupt` / `ir.validate` |
| Canvas count != 1 | `QWI_E_CORRUPT` | `ir.canvas.count` |
| `rgba` bytes != `width*height*4` | `QWI_E_CORRUPT` | `ir.rgba.length` |
| Non-integer or non-positive pixel dimensions / coordinates | `QWI_E_CORRUPT` (IR input) or `QWI_E_OUT_OF_RANGE` (`from_rgba`); never rounded | `ir.*.property`, `geometry.dimension` |
| Placement outside the Canvas | `QWI_E_CORRUPT` (IR input); edits cannot produce out-of-bounds placements | `ir.placement.out_of_bounds` |
| Duplicate paint `order` in IR input | `QWI_E_CORRUPT` | `ir.order.duplicate` |
| Duplicate object symbol / symbol > 255 bytes | `QWI_E_CORRUPT` | `ir.symbol.duplicate` / `ir.symbol.too_long` |
| Unknown instance id | `QWI_E_NOT_FOUND` | `instance.not_found` |
| Negative duplicate position | `QWI_E_OUT_OF_RANGE`; never clamped | `geometry.negative` |
| Undo with empty history | `QWI_E_STATE` | `undo.empty` |
| Used/released/wrong-kind handle | `QWI_E_CLOSED` | `closed.handle` |

## Out of scope in ABI 1 (not implemented, not advertised)

* JPEG encode; any lossy encode; explicit transparency compositing/blending.
* Animated PNG/WebP/other multi-frame containers; GIF/TIFF/WebP/JPEG/HEIF
  decoding; any format other than static 8-bit PNG in `qwi_open_bytes`.
* Scaling, rotation, cropping, resampling, affine transforms, colour
  management (ICC), dithering, filters.
* Multiple canvases or multiple pages per project; operations/relations beyond
  the `org.quirewise.image` v1 types (`Canvas`, `Rgba8Image`, `Placement`).
* Redo; persistent undo history across save/reopen (a reopened project starts
  with empty undo history); branching history.
* Asynchronous cancellation (`QWI_ERROR_CANCELLED` is reserved, never
  produced); caller-supplied allocators; a worker-isolate execution policy
  (Dart calls execute on the calling isolate inside `Future`-returning methods).
* Streaming / incremental open or save; region rendering; parallel codecs.
* 32-bit hosts: the Dart binding's structure-layout gate targets 64-bit
  targets only. The C API itself is portable C11, but only x86_64 Linux was
  built and tested (see [VERIFICATION.md](VERIFICATION.md#unverified)).

## Limits

Zero in `QwiContextOptions` (or `QuirewiseImageLimits`) selects the default.
Nonzero values may only tighten a limit; a value above the hard ceiling is
rejected by context creation.

| Limit | Option field | Default | Hard ceiling | Applies to |
|---|---|---|---|---|
| Per-axis pixels | `max_dimension` | 8192 | 32768 | Canvas and Rgba8Image width/height, PNG IHDR dimensions, duplicate extent, `from_rgba` |
| Pixels | `max_pixels` | 16,777,216 (4096²) | 20,000,000 | Canvas and each resource (`width*height`), PNG dimensions, `from_rgba`, duplicate extent |
| Instances | `max_instances` | 64 | 4096 | Placement count and (separately) resource-object count in a project |
| Encoded bytes | `max_encoded_bytes` | 134,217,728 (128 MiB) | 536,870,912 (512 MiB) | PNG input, QWIR/QWB input, PNG output, QWIR text output, QWB output |
| Undo depth | `max_undo_depth` | 32 | 256 | Retained previous states; oldest discarded when full |

Notes:

* The limits bound the SDK's own allocations and accepted data. Image's
  internal codec buffers follow Image's own ceilings and are not separately
  metered here; Image's decode ceilings (20,000,000 pixels, 80,000,000 bytes)
  are at or above the SDK defaults.
* QWIR text is hex-encoded, so its encoded size is roughly twice the raw RGBA
  payload plus formatting; a maximal default-limits image may need a larger
  `max_encoded_bytes` to save as text. Binary QWB is about the payload size
  plus graph overhead.
* `Encode` and `saveIr` check the produced size against `max_encoded_bytes`
  and return `QWI_E_LIMIT` (`limit.encoded_bytes`) without publishing a buffer.

## Determinism and byte-level guarantees

* Straight alpha: `from_rgba -> render` and `open_bytes(RGBA PNG) -> render`
  preserve every RGBA byte (including RGB under A=0 and A=64/128/255 samples).
* Rows are tight: `render` size is exactly `width*height*4`; no padding.
* PNG encode is lossless for the rendered pixels; the PNG is static 8-bit
  RGBA (colour type 6), no `acTL`.
* Save→open→save is byte-identical for both QWIR text and QWB binary.
* Rasterization is a byte copy: later placements replace every covered pixel
  (including alpha), no blending; overlaps are allowed by the model and the
  result is defined by paint order.

## Version of the format/dialect

* Dialect namespace `org.quirewise.image`, version `1`, host module `image`.
* QWIR text prototype `0.1` and QWB binary prototype `0.1` are produced by
  the linked Quirewise IR 0.1.0. They are prototype wire formats, not frozen
  standards; `qwi_open_ir` accepts what the linked IR decodes and this SDK's
  semantic validation accepts.
