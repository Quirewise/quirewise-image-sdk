# Native C API reference — Quirewise Image SDK ABI 1

Public headers: `#include <quirewise/image_sdk/qwi.h>` (which includes
`qwi_browse.h`; including either works).
All public symbols use the `qwi_` prefix; ABI major is `1`; library identity is
`"quirewise_image_sdk"`. The header is self-contained C11 (only `<stddef.h>`
and `<stdint.h>`) and is also valid C++17 (`extern "C"`, `alignof`-based layout
macro). The authoritative detailed comments live in the header; this page is
the reference index with semantics, error mapping and layout.

See [CAPABILITIES.md](CAPABILITIES.md) for what is supported, [ABI.md](ABI.md)
for the loading protocol and export list, and [QWIR.md](QWIR.md) for project
semantics.

## Contents

1. [Loading, identity, ABI and capabilities](#1-loading-identity-abi-and-capabilities)
2. [Statuses, categories and structured errors](#2-statuses-categories-and-structured-errors)
3. [Context and limits](#3-context-and-limits)
4. [Content entry points](#4-content-entry-points)
5. [Snapshots, instance listing and editing](#5-snapshots-instance-listing-and-editing)
6. [Outputs and buffers](#6-outputs-and-buffers)
7. [Ownership, handle lifetime and thread model](#7-ownership-handle-lifetime-and-thread-model)
8. [Structure layout (64-bit)](#8-structure-layout-64-bit)
9. [Error detail tokens](#9-error-detail-tokens)
10. [M3 additions: transforms, JPEG and diagnostics](#10-m3-additions-transforms-jpeg-and-diagnostics)
11. [M6-1 browse additions: source, probe, frames, thumbnails](#11-m6-1-browse-additions-source-probe-frames-thumbnails)
12. [M6-2 view additions: QwiView, cost estimate, context budget](#12-m6-2-view-additions-qwiview-cost-estimate-context-budget)

## 1. Loading, identity, ABI and capabilities

```c
unsigned int qwi_abi_version(void);        /* returns 1 */
const char  *qwi_abi_library_id(void);     /* returns "quirewise_image_sdk" */
const char  *qwi_version_string(void);     /* e.g. "0.5.0" */
QwiStatus qwi_abi_check(const QwiAbiCheck *expected, QwiAbiInfo *out_info);
const QwiCapability *qwi_capabilities(void);
```

**Loading protocol (bindings and dynamic users).** Resolve and call, in order:
`qwi_abi_version()` (must return `QWI_ABI_VERSION` = 1), `qwi_abi_library_id()`
(must equal `"quirewise_image_sdk"`), then resolve the required symbols and call
`qwi_abi_check()` with caller-computed structure sizes/alignments. Only after
that should structure-taking entry points be resolved/called. A missing
identity symbol, wrong ABI major, wrong identity, missing required symbol or
layout mismatch is an explicit failure; there is no probing of other
libraries/ABIs and no fallback. The Dart binding implements exactly this.

### `QwiAbiCheck`, `QwiAbiInfo`, `QwiPublicLayout`

`QwiAbiCheck` is caller-filled. Initialise with `QWI_ABI_CHECK_INIT` (fills
`struct_size`, `abi_version`, `library_id`, `version_major`, `reserved = 0`
and all `layout` pairs from the caller's own headers); optionally set
`version_major` to require a release major (`0` = any release major; the ABI
major is always checked). `QwiPublicLayout` carries `*_size` and `*_align` for
`QwiContextOptions`, `QwiAbiInfo`, `QwiAbiCheck`, `QwiErrorInfo`,
`QwiInstanceInfo`, `QwiBufferInfo`, `QwiCapability`.

`qwi_abi_check()` clears `*out_info` (if non-NULL) at entry and fills it only
on success. Failure mapping:

| Condition | Status | Category | Detail |
|---|---|---|---|
| `expected == NULL` | `QWI_E_INVALID_ARGUMENT` | `invalid_argument` | `argument.null` |
| `expected->struct_size != sizeof(QwiAbiCheck)` (checked before reading further) | `QWI_E_ABI` | `incompatible_library` | `abi.layout` |
| `expected->abi_version != 1` | `QWI_E_ABI` | `incompatible_library` | `abi.version` |
| `expected->reserved != 0` | `QWI_E_INVALID_ARGUMENT` | `invalid_argument` | `abi.reserved` |
| `library_id` NULL or != `"quirewise_image_sdk"` | `QWI_E_LIBRARY` | `incompatible_library` | `abi.identity` |
| `version_major` nonzero and != library release major | `QWI_E_ABI` | `incompatible_library` | `abi.version` |
| Any layout size/alignment differs | `QWI_E_ABI` | `incompatible_library` | `abi.layout` (message names the field and values) |

On success `*out_info` contains `struct_size`, `abi_version` (1), release
version numbers, `library_id` and `version_string`. `out_info` is optional.

### `QwiCapability`

```c
typedef struct QwiCapability { const char *id; const char *summary; } QwiCapability;
const QwiCapability *qwi_capabilities(void);
```

A static, NULL-terminated array (sentinel `{NULL, NULL}`) of capabilities this
build implements and its tests exercise; do not free. The preview build (ABI 1)
publishes 22 ids:
`open.rgba8`, `open.png.static8`, `open.ir.text`, `open.ir.binary`,
`snapshot.immutable`, `edit.duplicate`, `edit.grayscale`, `edit.undo`,
`render.rgba8`, `encode.png`, `save.ir.text`, `save.ir.binary`, then (0.2.0):
`open.jpeg`, `encode.jpeg`, `edit.crop`, `edit.rotate`, `edit.scale`,
`diagnostics.source`, `diagnostics.encode`, followed by `render.region`,
`preview.indexed`, `preview.rows`, then (M6-1): `probe.info`, `probe.locatable`,
`thumbnail`, `orientation.apply`, `format.capabilities`. Query capabilities
before resolving the new symbols. See [Preview access](PREVIEW.md) and
[Capabilities](CAPABILITIES.md).

M6-1 adds a second layout gate, `qwi_browse_abi_check(const QwiBrowseAbiCheck *)`
(`QWI_BROWSE_ABI_CHECK_INIT`). After `qwi_abi_check()` succeeds, bindings that
use browse call it to compare `QwiSourceOptions`, `QwiSourceInfo`,
`QwiFrameInfo`, `QwiThumbnailOptions`, `QwiThumbnailInfo`, `QwiFormatCaps` and
`QwiBrowseAbiCheck` sizes/alignments plus `QWI_BROWSE_API_VERSION` and the base
ABI major. Ones that do not use browse need not resolve or call it.

## 2. Statuses, categories and structured errors

`QwiStatus` (returned by every fallible entry point; `QWI_OK == 0`, failures
positive, values frozen for ABI 1; new codes may be appended):

| Value | Name | Meaning |
|---|---|---|
| 0 | `QWI_OK` | success |
| 1 | `QWI_E_INVALID_ARGUMENT` | NULL/misused argument, unknown enum value, bad handle kind |
| 2 | `QWI_E_LIBRARY` | wrong library identity reported to `qwi_abi_check` |
| 3 | `QWI_E_ABI` | ABI/version/structure size or alignment mismatch |
| 4 | `QWI_E_CORRUPT` | malformed, truncated or semantically invalid input |
| 5 | `QWI_E_UNSUPPORTED` | valid but unsupported format/operation/dialect |
| 6 | `QWI_E_LIMIT` | configured dimension/pixel/length/count limit exceeded |
| 7 | `QWI_E_NOMEM` | allocation failure |
| 8 | `QWI_E_CLOSED` | handle already released or wrong handle kind |
| 9 | `QWI_E_INTERNAL` | unexpected internal state / invariant failure |
| 10 | `QWI_E_STATE` | operation not valid in the current state (`undo.empty`) |
| 11 | `QWI_E_NOT_FOUND` | unknown instance id |
| 12 | `QWI_E_OUT_OF_RANGE` | numeric argument outside its valid domain |
| 13 | `QWI_E_FIDELITY` | appended in 0.2.0: a lossy/limiting target cannot preserve the data (JPEG export of non-opaque pixels); nothing written |
| 14 | `QWI_E_CANCELLED` | Preview cancelled without an output buffer |
| 15 | `QWI_E_STALE` | appended in M6-1: a browse job result was superseded before delivery (produced by the M6-3 job API) |
| 16 | `QWI_E_TIMEOUT` | appended in M6-1: a browse wait/shutdown timed out (produced by the M6-3 job API) |

`QwiErrorCategory` is a coarse stable family. Values 1–11 match the Dart
binding's `ImageFailure` names; 12–15 cover additional C situations:
`none=0`, `incompatible_library=1`, `malformed=2`, `unsupported=3`,
`out_of_range=4`, `too_large=5`, `cancelled=6`, `closed=7`,
`missing_dialect=8`, `fidelity_loss=9` (produced since 0.2.0 for
`QWI_E_FIDELITY`; reserved in M2), `io=10` (short positional read), `internal=11`, `invalid_argument=12`,
`memory=13`, `state=14`, `not_found=15`.

Stable names: `qwi_status_name(QwiStatus)` → `ok`, `invalid_argument`,
`library`, `abi`, `corrupt`, `unsupported`, `limit`, `nomem`, `closed`,
`internal`, `state`, `not_found`, `out_of_range`, `fidelity`, `cancelled`,
`stale`, `timeout` (else `unknown`);
`qwi_error_category_name(QwiErrorCategory)` → `none`, `incompatible_library`,
`malformed`, `unsupported`, `out_of_range`, `too_large`, `cancelled`, `closed`,
`missing_dialect`, `fidelity_loss`, `io`, `internal`, `invalid_argument`,
`memory`, `state`, `not_found` (else `unknown`).

### Thread-local last error

```c
QwiStatus qwi_error_get(QwiErrorInfo *out_info);   /* copies record; returns status */
const char *qwi_error_operation(void);
const char *qwi_error_message(void);
QwiErrorCategory qwi_error_category(void);
```

On failure the library records, for the calling thread: `status`,
`category`, `operation` (native entry point name, e.g. `"qwi_open_bytes"`),
`message` (human-readable English) and `detail` (stable machine token,
e.g. `"png.bit_depth"`). `qwi_error_get()` copies the record (and returns its
status); the three getters read it. Strings are owned by the library, valid
until the next operational `qwi_*` call (or release) on the same thread, and
must not be freed. When the last operational call succeeded, the record is
cleared: `status == QWI_OK`, `category == QWI_ERROR_NONE`, and
operation/message/detail are empty strings (never NULL).

Entry-point reset rules: every status-returning entry point except the pure
query/name getters (`qwi_abi_version`, `qwi_abi_library_id`,
`qwi_version_string`, `qwi_capabilities`, `qwi_status_name`,
`qwi_error_category_name`) and the `qwi_error_*` readers resets the record at
entry; the void `*_release` functions also clear it. Pure getters and error
readers never modify the record.

`QwiErrorInfo` fields: `struct_size` (set by the library), `status`,
`category`, `reserved` (0), `operation`, `message`, `detail`.

## 3. Context and limits

```c
typedef struct QwiContextOptions {
    uint32_t struct_size;       /* sizeof(QwiContextOptions) */
    uint32_t abi_version;       /* QWI_ABI_VERSION */
    uint32_t max_dimension;     /* 0 -> 8192  (hard 32768) */
    uint32_t max_instances;     /* 0 -> 64    (hard 4096) */
    uint32_t reserved;          /* 0 */
    uint64_t max_pixels;        /* 0 -> 16,777,216 (hard 20,000,000) */
    uint64_t max_encoded_bytes; /* 0 -> 134,217,728 (hard 536,870,912) */
    uint64_t max_undo_depth;    /* 0 -> 32 (hard 256) */
} QwiContextOptions;
#define QWI_CONTEXT_OPTIONS_INIT { sizeof..., QWI_ABI_VERSION, 0, 0, 0, 0, 0, 0 }

QwiStatus qwi_context_create(const QwiContextOptions *options, QwiContext **out_context);
void      qwi_context_release(QwiContext *context);
```

`options` may be NULL for all defaults. Struct size/ABI major mismatch →
`QWI_E_ABI` (`options.struct_size` / `options.abi_version`, category
`incompatible_library`); nonzero `reserved` → `QWI_E_INVALID_ARGUMENT`
(`options.reserved`); a limit above its hard ceiling → `QWI_E_OUT_OF_RANGE`
(`options.<field>`, category `out_of_range`). `*out_context` is NULL on
failure. There is no caller-supplied allocator in ABI 1 (C heap).

`qwi_context_release()` frees every project, snapshot and buffer still attached
to the context. Releasing NULL is a no-op; releasing the same non-NULL context
twice is not supported and using handles after context release is undefined.
Limits and their meaning are tabulated in [CAPABILITIES.md](CAPABILITIES.md#limits).

## 4. Content entry points

```c
QwiStatus qwi_from_rgba(QwiContext *context, uint32_t width, uint32_t height,
                        const uint8_t *rgba, size_t size, QwiProject **out_project);
QwiStatus qwi_open_bytes(QwiContext *context, const uint8_t *data, size_t size,
                         QwiProject **out_project);
QwiStatus qwi_open_ir(QwiContext *context, const uint8_t *data, size_t size,
                      QwiIrEncoding encoding, QwiProject **out_project);
void      qwi_project_release(QwiProject *project);
```

All three create a project (out parameter cleared to NULL on failure) and copy
all retained input; the caller may free/overwrite input buffers after return.
`*out_project` is required non-NULL.

### `qwi_from_rgba`

Input: tight, top-down, straight RGBA8; `size` must equal `width * height * 4`
exactly (no row padding). Creates a canvas of `width x height` containing one
instance `"first"` at (0,0), order 0, bound to resource `"source"`.

Failures: NULL output/context/rgba → `QWI_E_INVALID_ARGUMENT` (`argument.null`);
width or height 0 → `QWI_E_OUT_OF_RANGE` (`geometry.dimension`); size mismatch
→ `QWI_E_OUT_OF_RANGE` (`argument.size`); dimensions/pixel count above limits →
`QWI_E_LIMIT` (`limit.dimension` / `limit.pixels`). Allocation failure →
`QWI_E_NOMEM`; no project published.

### `qwi_open_bytes` (static PNG only)

Accepts one static 8-bit PNG. Supported colour types at bit depth 8: 0 (grey),
2 (RGB), 3 (indexed, palette entries 8-bit; `tRNS` honoured), 4 (grey+alpha),
6 (RGBA). Output is always straight RGBA8 (A=255 where the source has no
alpha; decoder alpha preserved exactly; RGB under A=0 is not premultiplied).
The project is the same one-instance shape as `qwi_from_rgba`, with the canvas
equal to the PNG dimensions.

The PNG header is inspected before decoding. Rejections: input that is neither
PNG nor JPEG → `QWI_E_UNSUPPORTED` (`png.signature`, token kept from M2);
APNG `acTL` → `QWI_E_UNSUPPORTED`
(`png.animated`); frame count != 1 → `QWI_E_UNSUPPORTED` (`png.multi_frame`);
bit depth != 8 → `QWI_E_UNSUPPORTED` (`png.bit_depth`); unsupported colour type
→ `QWI_E_UNSUPPORTED` (`png.color_type`); zero dimensions / bad IHDR / invalid
compression/filter/interlace method → `QWI_E_CORRUPT` (`png.header`); truncated
chunks → `QWI_E_CORRUPT` (`png.truncated`); decoder format/decode failure →
`QWI_E_CORRUPT` (`png.decode`). Size above `max_encoded_bytes` →
`QWI_E_LIMIT` (`input.too_large`); IHDR dimensions above `max_dimension` or
pixels above `max_pixels` → `QWI_E_LIMIT` (`limit.dimension` / `limit.pixels`)
before decoding. Empty input → `QWI_E_CORRUPT` (`input.empty`).

### `qwi_open_bytes` on JPEG (M3)

Input whose first two bytes are `FF D8` (JPEG SOI) is decoded as JPEG through
Image's public pixels API (no extension/filename heuristics). The SDK first
walks the marker stream itself up to SOS:

* 8-bit sample precision only; SOF precision != 8 → `QWI_E_UNSUPPORTED`
  (`jpeg.precision`).
* SOF frame width/height are extracted and checked against `max_dimension` /
  `max_pixels` before any decoder allocation → `QWI_E_LIMIT`
  (`limit.dimension` / `limit.pixels`).
* APP1 EXIF segments (`Exif\0\0`) are read for the IFD0 Orientation tag
  (0x0112, SHORT): raw value 1..8 is reported by snapshot diagnostics; the
  pixels are **never rotated** and the tag is never applied. Any APP1..APP15
  or COM segment is flagged as discarded metadata; APP0 JFIF alone is not.
* Truncated/short segments, missing SOF/SOS, zero frame dims, or a malformed
  marker stream → `QWI_E_CORRUPT` (`jpeg.header`).

Then Image decodes the pixels. RGB24 → RGBA8 with A=255; GRAY8 → RGB grey with
A=255 (JPEG has no alpha; decoded pixels are always opaque). Expected decoder
format is RGB24 or GRAY8 at the SOF dimensions; anything else is
`QWI_E_INTERNAL` (`internal.invariant`). Decoder failures: format/decode/
truncated entropy/scan-header errors → `QWI_E_CORRUPT` (`jpeg.decode`);
unsupported variants → `QWI_E_UNSUPPORTED` (`jpeg.unsupported`); decoder
resource limits → `QWI_E_LIMIT` (`jpeg.limit`); out of memory → `QWI_E_NOMEM`.
The new project is the standard one-instance shape (`first` → `source` at
0,0, canvas = JPEG dimensions) with provenance `QWI_SOURCE_JPEG`, the raw
orientation value and the metadata-discarded flag. Progressive JPEG is
accepted when the linked Image decoder decodes it. Empty/non-PNG/non-JPEG
input is unchanged from M2 (`input.empty`, `png.signature`).

### `qwi_open_ir` (QWIR text / QWB binary)

```c
typedef enum QwiIrEncoding { QWI_IR_TEXT = 1, QWI_IR_BINARY = 2 } QwiIrEncoding;
```

Opens a self-contained project using the `org.quirewise.image` v1 dialect
(module `image`). The input must contain exactly one `Canvas`, one
`Rgba8Image` per distinct resource, and one `Placement` per instance. Instance
ids are the Placement symbols (or deterministically generated when anonymous);
resource ids are the Rgba8Image symbols; ids/sharing/bindings are preserved by
saving. Opening starts with an empty undo history. No path, include, file,
native code or external reference is resolved from the document. See
[QWIR.md](QWIR.md) for all semantic rules.

Failures: NULL output/context/data → `QWI_E_INVALID_ARGUMENT` (`argument.null`);
unknown encoding enum → `QWI_E_INVALID_ARGUMENT` (`argument.enum`); empty input
→ `QWI_E_CORRUPT` (`input.empty`); input above `max_encoded_bytes` →
`QWI_E_LIMIT` (`input.too_large`); foreign/unregistered types or objects
outside the dialect → `QWI_E_UNSUPPORTED` with category `missing_dialect`
(`ir.unknown_type` / `ir.object.unknown`); unsupported QWIR header version or
required capability → `QWI_E_UNSUPPORTED` (`ir.version`); malformed syntax,
irrelevant required properties, wrong value kinds, semantic rule violations
(see [QWIR.md](QWIR.md)) → `QWI_E_CORRUPT` with a specific detail
(`ir.corrupt`, `ir.validate`, `ir.canvas.count`, `ir.canvas.property`,
`ir.resource.property`, `ir.rgba.length`, `ir.placement.property`,
`ir.placement.reference`, `ir.placement.out_of_bounds`, `ir.order.duplicate`,
`ir.symbol.duplicate`, `ir.symbol.too_long`); configured limits exceeded →
`QWI_E_LIMIT` (`limit.dimension`, `limit.pixels`, `limit.instance_count`).
A multi-frame or unknown-format input never yields a partially populated
project; `*out_project` is NULL on every failure.

## 5. Snapshots, instance listing and editing

```c
typedef enum QwiOperation { QWI_OPERATION_GRAYSCALE = 1 } QwiOperation;

QwiStatus qwi_snapshot(QwiProject *project, QwiSnapshot **out_snapshot);
void      qwi_snapshot_release(QwiSnapshot *snapshot);

typedef struct QwiInstanceInfo {
    uint32_t struct_size;      /* set by library */
    uint32_t reserved;         /* 0 */
    char     id[QWI_ID_MAX];       /* QWI_ID_MAX = 256, NUL-terminated */
    char     resource[QWI_ID_MAX];
    int64_t  x, y;             /* canvas pixel offset of the image top-left */
    int64_t  order;            /* ascending unique paint order */
} QwiInstanceInfo;

QwiStatus qwi_list_instances(const QwiSnapshot *snapshot, QwiInstanceInfo *out_instances,
                             size_t capacity, size_t *out_count);
QwiStatus qwi_duplicate(QwiProject *project, const char *instance_id, int64_t x, int64_t y,
                        QwiInstanceInfo *out_instance);
QwiStatus qwi_apply(QwiProject *project, const char *instance_id, QwiOperation operation);
QwiStatus qwi_undo(QwiProject *project);
```

* `qwi_snapshot`: captures the current state as an immutable snapshot that
  stays readable after later edits, undo and project release, until
  `qwi_snapshot_release` or `qwi_context_release`. Released project →
  `QWI_E_CLOSED`.
* `qwi_list_instances`: returns instances in ascending paint `order`. `out_count`
  is required; call with `out_instances == NULL, capacity == 0` to query the
  count. `capacity < count` → `QWI_E_LIMIT` with `*out_count = required` and no
  writes (`argument.capacity`). `out_instances == NULL` with nonzero capacity →
  `QWI_E_INVALID_ARGUMENT` (`argument.null`). Each filled entry has
  `struct_size` set; extra capacity is untouched. Released snapshot →
  `QWI_E_CLOSED` with `*out_count = 0`.
* `qwi_duplicate`: clones the instance bound to the **same resource object**
  at `(x, y)`, with `order = current max order + 1` and a unique id
  (`"second"` when duplicating `"first"` and free, else `"<id>-copy"`, then
  numeric suffixes). Canvas grows to `max(old, x+width) x max(old, y+height)`
  and never shrinks. `out_instance` optional (zeroed on failure). Negative
  `x`/`y` → `QWI_E_OUT_OF_RANGE` (`geometry.negative`); unknown id →
  `QWI_E_NOT_FOUND` (`instance.not_found`); extent above `max_dimension` /
  `max_pixels` → `QWI_E_LIMIT`; instance count above `max_instances` →
  `QWI_E_LIMIT` (`limit.instance_count`). A successful edit publishes a new
  state and records the previous state for undo; a failure leaves the project
  unchanged.
* `qwi_apply(QWI_OPERATION_GRAYSCALE)`: creates a new resource with, per pixel,
  `Y = (77*R + 150*G + 29*B + 128) >> 8`, `R=G=B=Y`, `A` unchanged; rebinds
  **only** the selected instance; all other instances keep their bindings and
  sharing. New id derived as `"<instance>-gray"` then numeric suffixes. Unknown
  operation → `QWI_E_INVALID_ARGUMENT` (`argument.enum`); unknown instance →
  `QWI_E_NOT_FOUND`; allocation failure → `QWI_E_NOMEM` with project
  unchanged. No colour management (ICC) is performed or claimed.
* `qwi_undo`: restores the immediately previous state including bindings and
  sharing and pops that history entry. Empty history → `QWI_E_STATE`
  (`undo.empty`), project unchanged. No redo in ABI 1. When the undo history
  is at `max_undo_depth`, the oldest entry is discarded by the next edit.
  Existing snapshots are never modified by any edit or undo.

## 6. Outputs and buffers

```c
typedef enum QwiBufferFormat {
    QWI_BUFFER_RGBA8 = 1, QWI_BUFFER_PNG = 2,
    QWI_BUFFER_IR_TEXT = 3, QWI_BUFFER_IR_BINARY = 4,
    QWI_BUFFER_JPEG = 5
} QwiBufferFormat;
typedef enum QwiOutputFormat { QWI_OUTPUT_PNG = 1, QWI_OUTPUT_JPEG = 2 } QwiOutputFormat;

typedef struct QwiBufferInfo {
    uint32_t struct_size; uint32_t format; uint32_t width; uint32_t height; uint64_t size;
} QwiBufferInfo;

QwiStatus qwi_render(const QwiSnapshot *snapshot, QwiBuffer **out_buffer);
QwiStatus qwi_encode(const QwiSnapshot *snapshot, QwiOutputFormat target, QwiBuffer **out_buffer);
QwiStatus qwi_save_ir(const QwiSnapshot *snapshot, QwiIrEncoding encoding, QwiBuffer **out_buffer);

const uint8_t *qwi_buffer_data(const QwiBuffer *buffer, size_t *out_size);
QwiStatus      qwi_buffer_info(const QwiBuffer *buffer, QwiBufferInfo *out_info);
void           qwi_buffer_release(QwiBuffer *buffer);
```

* `qwi_render`: tight top-down straight RGBA8 (`width*height*4` bytes, no
  padding); format `QWI_BUFFER_RGBA8`; `info.width/height` = canvas size.
  Placements are copied in ascending order; a later placement overwrites every
  covered pixel byte-for-byte (including alpha) with no blending; uncovered
  pixels are `(0,0,0,0)`. Output buffer ownership passes to the caller. On
  failure `*out_buffer` is NULL.
* `qwi_encode`: `QWI_OUTPUT_PNG` produces a static 8-bit RGBA PNG (colour type
  6, straight alpha, lossless, no `acTL`; only IHDR/IDAT/IEND chunks) via
  Image's pixels API. Format `QWI_BUFFER_PNG`; `info.width/height` = canvas
  size. `QWI_OUTPUT_JPEG` (M3): lossy JPEG encoded from RGB24 via Image's
  encoder at its built-in quality/subsampling (no quality control in ABI 1).
  The rendered canvas must be fully opaque: if any pixel has alpha != 255 the
  call fails with `QWI_E_FIDELITY` (`fidelity_loss`, detail
  `encode.jpeg.alpha_not_opaque`; the message names the first offending pixel
  and its alpha) and `*out_buffer` stays NULL — alpha is never dropped,
  flattened, premultiplied, and PNG is never substituted. On success format is
  `QWI_BUFFER_JPEG`, `info.width/height` = canvas size, bytes start `FF D8`
  and end `FF D9`; the encoder is deterministic for a snapshot, writes no
  EXIF/ICC/XMP/COM metadata and no orientation (only JFIF APP0 plus coding
  segments), and decoding is lossy. Unknown target → `QWI_E_INVALID_ARGUMENT`
  (`argument.enum`). Exceeding `max_encoded_bytes` or encoder limits →
  `QWI_E_LIMIT` (`limit.encoded_bytes`); an encoder without JPEG support →
  `QWI_E_UNSUPPORTED` (`encode.unsupported`). Format `QWI_BUFFER_IR_*` for
  save.
* `qwi_save_ir`: self-contained QWIR text (`QWI_IR_TEXT`, UTF-8, not
  NUL-terminated, size exact) or QWB binary (`QWI_IR_BINARY`), using module
  `image` and the `org.quirewise.image` v1 types: one `Canvas`, one
  `Rgba8Image` per distinct resource object (its bytes embedded once as a
  block), one `Placement` per instance referencing the same resource object it
  shared before saving. Ids, coordinates, order and pixels are preserved, so
  reopening keeps sharing and distinct bindings and allows further edits.
  Save→open→save is byte-identical for both encodings. Output larger than
  `max_encoded_bytes` → `QWI_E_LIMIT` (`limit.encoded_bytes`); other failures →
  `QWI_E_INTERNAL` (`ir.encode`) / `QWI_E_CORRUPT` (`ir.encode`).
* `qwi_buffer_data`: borrows the bytes (valid until the buffer is released);
  `*out_size` is optional. Released buffer → NULL + `QWI_E_CLOSED`; NULL buffer
  → NULL + `QWI_E_INVALID_ARGUMENT`. Never free or modify the pointer.
* `qwi_buffer_info`: fills `struct_size`, `format`, `width`, `height`, `size`
  (`QWI_E_CLOSED` for released buffer with output zeroed; NULL argument →
  `QWI_E_INVALID_ARGUMENT`).
* `qwi_buffer_release`: the only supported way to release buffer bytes (the
  creating library frees them); NULL/already released is a no-op. Buffers must
  not be passed to `free`/`delete`.

## 7. Ownership, handle lifetime and thread model

* `QwiContext`, `QwiProject`, `QwiSnapshot`, `QwiBuffer` are opaque handles
  allocated by the library. Callers never dereference or allocate them.
* Contexts are single-threaded for operations: do not call entry points for
  the same context concurrently from several threads. The last-error record is
  thread-local (not per context).
* Project/snapshot/buffer handles are context-owned. They are never freed
  before context release, so the context keeps a small tombstone per handle:
  releasing NULL is a no-op, releasing twice is a no-op, and passing a released
  handle (or a handle of the wrong kind, e.g. a snapshot where a project is
  expected) fails with `QWI_E_CLOSED` (`closed.handle`) without touching freed
  memory. Detection is bounded by the number of handles the context has
  created, not by live data. Calling any entry point with a handle after its
  **context** was released is undefined and unsupported.
* Do not pass a handle to `qwi_project_release`/`qwi_snapshot_release`/
  `qwi_buffer_release` other than its own release function: a wrong-kind release
  is a harmless no-op and the handle remains live for its owner.
* A snapshot owns an independent reference to its immutable state; project
  release frees the project's state and undo stack but not live snapshots.
* Every fallible entry point clears output handles/pointers on failure
  (`*out = NULL`, counts 0); callers may pass zeroed outputs without cleanup.
  On `QWI_OK` ownership of a returned handle passes to the caller.
* On `QWI_E_NOMEM` (any path) all partially built objects are freed and no
  output is published. `qwi_context_release` frees every still-live handle it
  owns.

## 8. Structure layout (64-bit)

Sizes and alignments below are for the 64-bit ABI verified in this round
(LP64 Linux x86_64; LLP64 Windows x64 uses the same values because all
pointer-bearing fields are 8-byte aligned). The Dart binding checks its own
`sizeOf<T>()` values against these before calling `qwi_abi_check`; 32-bit hosts
are not supported by the Dart binding.

| Structure | Size | Align | Selected offsets |
|---|---|---|---|
| `QwiContextOptions` | 48 | 8 | struct_size 0, abi_version 4, max_dimension 8, max_instances 12, reserved 16, max_pixels 24, max_encoded_bytes 32, max_undo_depth 40 |
| `QwiAbiInfo` | 40 | 8 | struct_size 0, abi_version 4, version_major 8, version_minor 12, version_patch 16, reserved 20, library_id 24, version_string 32 |
| `QwiAbiCheck` | 80 | 8 | struct_size 0, abi_version 4, library_id 8, version_major 16, reserved 20, nested `layout` at 24 (56 bytes) |
| `QwiErrorInfo` | 40 | 8 | struct_size 0, status 4, category 8, reserved 12, operation 16, message 24, detail 32 |
| `QwiInstanceInfo` | 544 | 8 | struct_size 0, reserved 4, id 8 (256 bytes), resource 264 (256), x 520, y 528, order 536 |
| `QwiBufferInfo` | 24 | 8 | struct_size 0, format 4, width 8, height 12, size 16 |
| `QwiCapability` | 16 | 8 | id 0, summary 8 |
| `QwiSnapshotDiagnostics` (0.2.0) | 16 | 4 | struct_size 0, flags 4, source_format 8, exif_orientation 12 |
| `QwiEncodeDiagnostics` (0.2.0) | 16 | 4 | struct_size 0, format 4, flags 8, reserved 12 |
| `QwiSourceOptions` (M6-1) | 24 | 4 | struct_size 0, version 4, flags 8, reserved 12 (12 bytes) |
| `QwiSourceInfo` (M6-1) | 152 | 8 | struct_size 0, version 4, detect 8, sequence_kind 12, default_role 16, alpha 20, colour_policy 24, stored w/h 28/32, display w/h 36/40, orientation 44, bit_depth 48, channels 52, frame_count 56, animation_frame_count 60, page_count 64, layer_count 68, has_cover 72, has_embedded_thumbnail 76, flags 80, operations 84, limitations 88, reserved[2] 92, total_bytes 104, content_tag 112, requested_bytes 120, read_bytes 128, format[16] 136 |
| `QwiFrameInfo` (M6-1) | 60 | 4 | struct_size 0, version 4, index 8, kind 12, x 16, y 20, width 24, height 28, display_width 32, display_height 36, delay_ms 40, loops 44, has_loop 48, reserved[2] 52 |
| `QwiThumbnailOptions` (M6-1) | 44 | 4 | struct_size 0, version 4, box_width 8, box_height 12, frame 16, orientation 20, interpolation 24, colour_policy 28, flags 32, reserved[2] 36 |
| `QwiThumbnailInfo` (M6-1) | 64 | 8 | struct_size 0, version 4, width 8, height 12, frame 16, source 20, orientation_applied 24, interpolation 28, colour_policy 32, limitations 36, reserved[2] 40, decoded_bytes 48, output_bytes 56 |
| `QwiFormatCaps` (M6-1) | 48 | 4 | struct_size 0, version 4, flags 8, operations 12, limitations 16, colour_policy 20, reserved[2] 24, format[16] 32 |
| `QwiBrowseAbiCheck` (M6-1) | 72 | 4 | struct_size 0, version 4, base_abi_version 8, reserved 12, layout 16 (56 bytes) |
| `QwiBrowseLayout` (M6-1) | 56 | 4 | 14 uint32 pairs: source_options, source_info, frame_info, thumbnail_options, thumbnail_info, format_caps, browse_abi_check (size, align) |
| `QwiViewOptions` (M6-2, 40 bytes since M6-3) | 40 | 4 | struct_size 0, version 4, orientation 8, colour_policy 12, flags 16, reserved0 20, cache 24, revision 32 |
| `QwiExecutorOptions` (M6-3) | 32 | 4 | struct_size 0, version 4, worker_count 8, queue_depth 12, prefetch_enabled 16, max_live_jobs 20, reserved 24 |
| `QwiCacheOptions` (M6-3) | 40 | 4 | struct_size 0, version 4, max_bytes 8, max_entries 16, max_entry_bytes 24, reserved 32 |
| `QwiCacheStats` (M6-3) | 120 | 8 | struct_size 0, version 4, hits 8, misses 16, evictions 24, entries 32, bytes 40, peak_bytes 48, stores 56, rejected_too_large 64, invalidations 72, max_bytes 80, max_entries 88, max_entry_bytes 96, reserved[2] 104 |
| `QwiAccounting` (M6-3) | 192 | 8 | struct_size 0, version 4, flags 8, reserved0 12, six live/peak pairs 16..111, cache_hits 112, cache_misses 120, cache_evictions 128, decode_calls 136, copy_calls 144, scratch_peak_bytes 152, reserved[4] 160 |
| `QwiTimelineInfo` (M6-4) | 48 | 8 | struct_size 0, version 4, frame_count 8, has_loop 12, loops 16, reserved0 20, total_duration_ms 24, reserved[2] 32 |
| `QwiTimelineFrame` (M6-4) | 48 | 8 | struct_size 0, version 4, frame_index 8, delay_ms 12, view_frame_index 16, reserved0 20, start_ms 24, reserved[2] 32 |
| `QwiTimelinePosition` (M6-4) | 64 | 8 | struct_size 0, version 4, frame_index 8, frame_delay_ms 12, iteration 16, local_ms 24, frame_start_ms 32, iteration_start_ms 40, frame_local_ms 48, reserved0 56 |
| `QwiViewRequest` (M6-2) | 72 | 8 | struct_size 0, version 4, viewport_width 8, viewport_height 12, tile_x 16, tile_y 20, tile_width 24, tile_height 28, scale_num 32, scale_den 36, origin_x_q32 40, origin_y_q32 48, frame 56, flags 60, reserved[2] 64 |
| `QwiViewResult` (M6-2) | 72 | 8 | struct_size 0, version 4, width 8, height 12, frame 16, flags 20, reserved[2] 24, generation 32, decoded_bytes 40, working_bytes 48, output_bytes 56, cache_bytes 64 |
| `QwiViewCost` (M6-2) | 88 | 8 | struct_size 0, version 4, frame 8, flags 12, decoded_width 16, decoded_height 20, display_width 24, display_height 28, scaled_width 32, scaled_height 36, output_width 40, output_height 44, reserved[2] 48, decoded_bytes 56, working_bytes 64, output_bytes 72, cache_bytes 80 |
| `QwiBudget` (M6-2) | 64 | 8 | struct_size 0, version 4, max_source_bytes 8, max_decoded_bytes 16, max_working_bytes 24, max_output_bytes 32, max_cache_bytes 40, max_live_jobs 48, reserved[2] 56 |

Enums are C `int` (32-bit); pass/return them as `int32_t` in bindings. The
Dart binding flattens `QwiAbiCheck.layout` into 14 consecutive `Uint32` fields
(offset 24), which is layout-identical to the nested C struct.

## 9. Error detail tokens

Stable machine tokens used by ABI 1 (`detail` in `QwiErrorInfo`):

* ABI/options: `abi.version`, `abi.identity`, `abi.layout`, `abi.reserved`,
  `options.struct_size`, `options.abi_version`, `options.reserved`,
  `options.max_dimension`, `options.max_instances`, `options.max_pixels`,
  `options.max_encoded_bytes`, `options.max_undo_depth`.
* Arguments/handles: `argument.null`, `argument.enum`, `argument.size`,
  `argument.capacity`, `closed.handle`, `instance.not_found`,
  `geometry.negative`, `geometry.dimension`, `geometry.overflow`.
* Limits/state: `limit.dimension`, `limit.pixels`, `limit.instance_count`,
  `limit.encoded_bytes`, `undo.empty`, `input.empty`, `input.too_large`.
* PNG: `png.signature`, `png.truncated`, `png.header`, `png.bit_depth`,
  `png.color_type`, `png.animated`, `png.multi_frame`, `png.decode`,
  `png.limit`, `png.unsupported`.
* IR: `ir.version`, `ir.unknown_type`, `ir.object.unknown`, `ir.corrupt`,
  `ir.validate`, `ir.limit`, `ir.canvas.count`, `ir.canvas.property`,
  `ir.resource.property`, `ir.rgba.length`, `ir.placement.property`,
  `ir.placement.reference`, `ir.placement.out_of_bounds`, `ir.order.duplicate`,
  `ir.symbol.duplicate`, `ir.symbol.too_long`, `ir.encode`.
* M3 JPEG: `jpeg.precision`, `jpeg.header`, `jpeg.decode`, `jpeg.limit`,
  `jpeg.unsupported`, `encode.jpeg.alpha_not_opaque`.
* M3 transforms: `crop.region`, `crop.out_of_bounds`, `rotate.quarters`,
  `scale.ratio`, `limit.dimension`, `limit.pixels` (shared with M2).
* M6-1 browse: `browse.struct_size`, `browse.version`, `browse.reserved`,
  `browse.layout`, `browse.base_abi`, `probe.unknown_format`,
  `probe.known_unsupported`, `probe.corrupt`, `alpha.unsupported`,
  `thumbnail.box`, `frame.index`, `source.short_read`, `source.not_shareable`,
  `format.unknown`.
* M6-2 view: `view.viewport`, `view.tile`, `view.scale`, `budget.source`,
  `budget.decoded`, `budget.working`, `budget.output`, `budget.cache`,
  `budget.live_jobs`. The `budget.*` tokens are also used by
  `qwi_context_set_budget` for a nonzero value above its hard ceiling (there
  with status `QWI_E_OUT_OF_RANGE`).
* Encode/internal: `encode.unsupported`, `encode.png`, `encode.jpeg` (only as
  a message prefix; detail tokens above), `memory.allocation`,
  `internal.state`, `internal.invariant`. (`encode.jpeg.unsupported` is no
  longer produced in 0.2.0: JPEG encode is implemented with the opaque-only
  rule.)

Bindings should branch on `QwiStatus` (or `QwiErrorCategory`) and use `detail`
and `message` for diagnostics. Messages are English and may add specifics; the
tokens above are the stable part.

## 10. M3 additions: transforms, JPEG and diagnostics

All M3 additions keep ABI major 1: the five symbols below are appended to the
export list (34 total), `QWI_E_FIDELITY = 13` and `QWI_BUFFER_JPEG = 5` are
appended, and the two diagnostics structures are new. No existing signature,
structure size/field or numeric value changes. Declarations and full
semantics are in the header (`native/include/quirewise/image_sdk/qwi.h`); this
section is the reference summary. Capability/rejection matrix:
[CAPABILITIES.md](CAPABILITIES.md).

### 10.1 Canvas transforms

```c
QwiStatus qwi_crop(QwiProject *project, int64_t x, int64_t y, uint32_t width, uint32_t height);
QwiStatus qwi_rotate(QwiProject *project, uint32_t quarter_turns);
QwiStatus qwi_rotate_angle(QwiProject *project, const QwiRotateAngleParams *params);
QwiStatus qwi_scale(QwiProject *project, uint32_t numerator, uint32_t denominator);
```

Each transform operates on the project's whole current state (canvas + all
placements/resources), is atomic, and on success publishes a new immutable
state and records the previous state in the undo history (shared with
duplicate/grayscale; bounded by `max_undo_depth`). On failure the project,
history and all snapshots are unchanged, nothing is published. Every table
below describes the new state given the old canvas `W×H` and an old placement
`(px,py)` bound to resource `w×h`. Orders and instance ids are always kept.

| Transform | Validation | New canvas | Placement / resource semantics |
|---|---|---|---|
| `qwi_crop(x,y,w,h)` | negative origin or `w==0`/`h==0` → `QWI_E_OUT_OF_RANGE` (`crop.region`); `x+w > W` or `y+h > H` (or coordinates outside int64) → `QWI_E_OUT_OF_RANGE` (`crop.out_of_bounds`); never clamped | `w×h`; origin = old `(x,y)` | Rect intersection `[ix0,ix1)×[iy0,iy1)` in old canvas coords. Empty → placement dropped. Whole resource inside → same resource object, new origin `(ix0-x, iy0-y)`. Partial → new resource with the sub-rectangle `[ix0-px, ix1-px)×[iy0-py, iy1-py)` of the old resource; origin `(ix0-x, iy0-y)`. Placements sharing one old resource with the same sub-rectangle share one new resource. Derived resource id `<old>-crop-<left>-<top>-<width>-<height>` (truncated to fit 255 bytes, then made unique against all new-state ids). Uncovered pixels transparent black; zero instances is valid and IR-round-trips. |
| `qwi_rotate(q)` | `q` not in {1,2,3} → `QWI_E_OUT_OF_RANGE` (`rotate.quarters`) | `q==2` → `W×H`; `q∈{1,3}` → `H×W` | Clockwise `q×90°`. Resource `w×h` → `(q==2 ? w×h : h×w)`, same resource id. New origin: q=1 `(H-py-h, px)`; q=2 `(W-px-w, H-py-h)`; q=3 `(py, W-px-w)`. Pixel mapping for new local `(nx,ny)` from old local `(lx,ly)`: q=1 `(lx=h-1-nx, ly=ny)`; q=2 `(lx=w-1-nx, ly=h-1-ny)`; q=3 `(lx=w-1-ny, ly=nx)` — every R,G,B,A byte moves exactly. Sharing/distinct bindings by old resource identity are preserved (one rotated resource per old object, same id). |
| `qwi_rotate_angle(params)` | non-finite angle → `QWI_E_OUT_OF_RANGE` (`rotate.angle`); bad sample_mode → `QWI_E_INVALID_ARGUMENT` (`argument.enum`); bad params → `argument.null`/`argument.invalid` | exact multiples of 90 (within 1e-9) route to `qwi_rotate(1/2/3)`; 0 mod 360 is a no-op with no revision; other angles use the symmetric box `max(W,ceil(W\|cos\|+H\|sin\|)) × max(H,ceil(H\|sin\|+W\|cos\|))` | Resampling via Image/ImgProc (`NEAREST`/`BILINEAR`/`AREA`), RGBA straight alpha, transparent corners, one rotated resource per old resource with the same id and sharing. Placement centres rotate about the canvas centre; new origin is `llround(new_centre - new_size/2)`. One undoable revision on success; limits/pixel failures leave the project unchanged. |
| `qwi_scale(num,den)` | `num==0` or `den==0` → `QWI_E_OUT_OF_RANGE` (`scale.ratio`); derived dims above `max_dimension` → `QWI_E_LIMIT` (`limit.dimension`); derived canvas pixels above `max_pixels` → `QWI_E_LIMIT` (`limit.pixels`); checked on 64-bit values before any allocation | `W'=scaled(W)`, `H'=scaled(H)` with `scaled(v)=max(1, floor((v*num + floor(den/2))/den))` | Resource `w'×h' = scaled(w)×scaled(h)`, same resource id. Sampling: destination index `d` reads source `min(v-1, floor(((2d+1)*den)/(2*num)))` on each axis (nearest neighbour at the destination pixel centre; integer 2× replicates each pixel as 2×2; 1/2 of 4 samples indices 1,3; 1/4 of 16 samples 2,6,10,14). Placement origin `(px' = floor((px*num+den/2)/den), py' likewise)`; if `px'+w' > W'` clamp to `W'-w'`, same downward (safe because `w'≤W'`, `h'≤H'`). One scaled resource per old resource object, sharing preserved. |

Composition: transforms can be mixed with duplicate/grayscale in any order;
`qwi_undo` unwinds one successful edit per call. Save/reopen in either IR
encoding preserves instances, resources, positions, orders and pixels after
any transform sequence. Cropping to a canvas that exposes uncovered pixels or
has zero instances still succeeds (opaque diagnostics false; PNG works; JPEG
export fails with `encode.jpeg.alpha_not_opaque`).

### 10.2 Diagnostics

```c
typedef enum QwiSourceFormat {
    QWI_SOURCE_RGBA8 = 1, QWI_SOURCE_PNG = 2, QWI_SOURCE_JPEG = 3,
    QWI_SOURCE_IR_TEXT = 4, QWI_SOURCE_IR_BINARY = 5
} QwiSourceFormat;

#define QWI_SNAPSHOT_INFO_LOSSY_SOURCE      (1u << 0)
#define QWI_SNAPSHOT_INFO_EXIF_ORIENTATION  (1u << 1)
#define QWI_SNAPSHOT_INFO_METADATA_DISCARDED (1u << 2)
#define QWI_SNAPSHOT_INFO_OPAQUE            (1u << 3)
typedef struct QwiSnapshotDiagnostics {
    uint32_t struct_size; uint32_t flags; uint32_t source_format; uint32_t exif_orientation;
} QwiSnapshotDiagnostics;
QwiStatus qwi_snapshot_diagnostics(const QwiSnapshot *snapshot, QwiSnapshotDiagnostics *out_info);

#define QWI_ENCODE_INFO_LOSSY             (1u << 0)
#define QWI_ENCODE_INFO_REQUIRES_OPAQUE   (1u << 1)
#define QWI_ENCODE_INFO_METADATA_FREE     (1u << 2)
#define QWI_ENCODE_INFO_ORIENTATION_IGNORED (1u << 3)
typedef struct QwiEncodeDiagnostics {
    uint32_t struct_size; uint32_t format; uint32_t flags; uint32_t reserved;
} QwiEncodeDiagnostics;
QwiStatus qwi_encode_diagnostics(QwiOutputFormat target, QwiEncodeDiagnostics *out_info);
```

`qwi_snapshot_diagnostics` zeroes `*out_info`, fills `struct_size = 16`,
`source_format` (how the state was opened/created), `exif_orientation` (raw
EXIF Orientation tag 0..8; 0 absent/unreadable) and `flags`:
`LOSSY_SOURCE` when provenance is JPEG; `EXIF_ORIENTATION` when the raw tag is
2..8 (it is never applied); `METADATA_DISCARDED` when a JPEG input carried
APP1..APP15 or COM segments; `OPAQUE` when every pixel of the **current**
rendered canvas has alpha 255 (uncovered canvas pixels count as alpha 0, so a
gapped or zero-instance canvas is not opaque, even if the source was opaque).
Provenance travels with the state through edits/undo/transforms; it is not
serialised into QWIR/QWB, so reopening reports `IR_TEXT`/`IR_BINARY` and a
lossy source flag is not retained across IR. Errors: NULL snapshot/out_info →
`QWI_E_INVALID_ARGUMENT` (`argument.null`); released snapshot →
`QWI_E_CLOSED`; OOM allocating the opacity-check buffer → `QWI_E_NOMEM`.
Repeated calls on an immutable snapshot agree. Never modifies the snapshot.

`qwi_encode_diagnostics` is stateless. `target` PNG → `format=PNG`,
`flags = METADATA_FREE | ORIENTATION_IGNORED`; JPEG → `format=JPEG`,
`flags = LOSSY | REQUIRES_OPAQUE | METADATA_FREE | ORIENTATION_IGNORED`;
unknown target → `QWI_E_INVALID_ARGUMENT` (`argument.enum`), `*out_info`
zeroed; NULL `out_info` → `QWI_E_INVALID_ARGUMENT` (`argument.null`).
`METADATA_FREE`: PNG writes only IHDR/IDAT/IEND; JPEG writes JFIF APP0 plus
frame/coding segments and no EXIF/ICC/XMP/COM. `ORIENTATION_IGNORED`: EXIF
orientation is neither applied to pixels nor written to output.
`REQUIRES_OPAQUE`: the encode precondition is exactly the snapshot's `OPAQUE`
flag; a false value leads to `QWI_E_FIDELITY` (`encode.jpeg.alpha_not_opaque`)
from `qwi_encode(QWI_OUTPUT_JPEG)`.

### 10.3 Error semantics summary for M3

| Call / condition | Status | Category | Detail |
|---|---|---|---|
| `qwi_encode(JPEG)` on canvas with any alpha != 255 | `QWI_E_FIDELITY` | `fidelity_loss` | `encode.jpeg.alpha_not_opaque` |
| JPEG SOF precision != 8 | `QWI_E_UNSUPPORTED` | `unsupported` | `jpeg.precision` |
| JPEG truncated/invalid marker stream/missing SOF/SOS/zero dims | `QWI_E_CORRUPT` | `malformed` | `jpeg.header` |
| JPEG decoder rejects data (incl. truncated scan/EOI) | `QWI_E_CORRUPT` | `malformed` | `jpeg.decode` |
| JPEG decoder reports unsupported variant | `QWI_E_UNSUPPORTED` | `unsupported` | `jpeg.unsupported` |
| JPEG decoder resource limit | `QWI_E_LIMIT` | `too_large` | `jpeg.limit` |
| JPEG SOF dims/pixels above context limits | `QWI_E_LIMIT` | `too_large` | `limit.dimension` / `limit.pixels` |
| `qwi_crop` negative origin or zero size | `QWI_E_OUT_OF_RANGE` | `out_of_range` | `crop.region` |
| `qwi_crop` rectangle outside canvas | `QWI_E_OUT_OF_RANGE` | `out_of_range` | `crop.out_of_bounds` |
| `qwi_rotate` q not 1/2/3 (including 0) | `QWI_E_OUT_OF_RANGE` | `out_of_range` | `rotate.quarters` |
| `qwi_rotate_angle` non-finite angle | `QWI_E_OUT_OF_RANGE` | `out_of_range` | `rotate.angle` |
| `qwi_scale` zero numerator/denominator | `QWI_E_OUT_OF_RANGE` | `out_of_range` | `scale.ratio` |
| `qwi_scale` derived dims/pixels above limits | `QWI_E_LIMIT` | `too_large` | `limit.dimension` / `limit.pixels` |
| OOM in any transform / JPEG path | `QWI_E_NOMEM` | `memory` | `memory.allocation` |
| Released handle / wrong kind | `QWI_E_CLOSED` | `closed` | `closed.handle` |

All failures clear output handles/pointers, leave the project, undo history
and existing snapshots unchanged, and are readable through `qwi_error_get()`.

## 11. M6-1 browse additions: source, probe, frames, thumbnails

Appended to ABI major 1: 10 symbols (55 exports total), 5 capability ids
(27 total), statuses 15/16 (names, see §2) and new structures only. Existing
symbols, layouts, numeric values and the editing/preview semantics are
unchanged. Public declarations and the full contract comments are in
`quirewise/image_sdk/qwi_browse.h`, included at the end of `qwi.h`.
`QWI_BROWSE_API_VERSION` is `1`. Every new structure starts with
`struct_size` + `version` and has zero-required reserved fields; callers use
`QWI_SOURCE_OPTIONS_INIT`, `QWI_THUMBNAIL_OPTIONS_INIT`,
`QWI_SOURCE_INFO_INIT`, `QWI_FRAME_INFO_INIT`, `QWI_THUMBNAIL_INFO_INIT`,
`QWI_FORMAT_CAPS_INIT`, `QWI_BROWSE_ABI_CHECK_INIT`. Wrong size/version →
`QWI_E_ABI` (`browse.struct_size` / `browse.version` / `browse.layout`);
non-zero reserved → `QWI_E_INVALID_ARGUMENT` (`browse.reserved`).

### 11.1 `QwiSource`, probe and classification

```c
typedef enum QwiDetect { QWI_DETECT_UNKNOWN = 0, QWI_DETECT_SUPPORTED = 1,
    QWI_DETECT_KNOWN_UNSUPPORTED = 2, QWI_DETECT_CORRUPT = 3 } QwiDetect;
QwiStatus qwi_probe_bytes(const uint8_t *bytes, size_t size, QwiSourceInfo *out_info);
QwiStatus qwi_source_open_bytes(QwiContext *, const uint8_t *bytes, size_t size,
                                const QwiSourceOptions *, QwiSource **out_source);
QwiStatus qwi_source_open_readat(QwiContext *, uint64_t total_size, QwiReadAt, void *user,
                                 const QwiSourceOptions *, QwiSource **out_source);
void      qwi_source_release(QwiSource *source);
QwiStatus qwi_source_share(const QwiSource *, QwiContext *target, QwiSource **out_source);
```

`qwi_probe_bytes()` classifies content **without decoding pixels** and returns
`QWI_OK` for every valid call; the classification is `out_info->detect`
(`unknown` / `supported` / `known-unsupported` / `corrupt`). It is context-free
(no limits). Through the source it also reports parsed facts:

| `QwiSourceInfo` field | Meaning |
|---|---|
| `detect` | `QwiDetect` of the content (format detection by content, never by extension) |
| `format[16]` | canonical registry id from the Image probe (`png`, `apng`, `jpg`, `gif`, `webp`, `tiff`, `psd`, ...) |
| `sequence_kind` | `QWI_SEQUENCE_SINGLE/ANIMATION/PAGES/LAYERS` |
| `default_role` | only / animation frame 0 / cover outside animation / composite / page0 / layer |
| `stored_width/height` | pre-orientation pixel dimensions |
| `display_width/height` | post-orientation pixel dimensions (browse display coordinates) |
| `orientation` | raw EXIF/TIFF tag: 0 absent/unknown, 1..8 |
| `bit_depth`, `channels` | source sample precision and channel count (0 = unknown) |
| `alpha` | `QWI_ALPHA_NONE/STRAIGHT/ASSOCIATED/UNKNOWN/LOST`; LOST = source transparency flattened by the decoder |
| `frame_count` | number of addressable frame indexes (0 .. frame_count-1) |
| `animation_frame_count` | real animation frames only; a separate cover is never counted |
| `page_count`, `layer_count` | independent pages / layers (layers exclude the composite) |
| `has_cover`, `has_embedded_thumbnail` | 0/1 facts |
| `flags` | `QWI_SOURCE_FLAG_*`: animated, multi_page, layered, has_cover, has_embedded_thumbnail, orientation_applied (decoder returns upright pixels), orientation_will_apply (browse applies the raw tag), content_tag_known, reader_backed, borrowed_bytes |
| `operations` | `QWI_OP_*`: decode_full, decode_frame, timing, thumbnail, orientation, reduced_scale, embedded_thumb, region_native (never set at M6-1) |
| `limitations` | `QWI_LIMIT_*`: alpha_not_preserved, colour_unmanaged (always: codec samples, no ICC/gamma), bit_depth_reduced |
| `total_bytes` | logical encoded input size |
| `content_tag` | 64-bit non-cryptographic tag of all input bytes; valid only with `CONTENT_TAG_KNOWN` (byte sources); 0 for readat |
| `requested_bytes`, `read_bytes` | handle-local counters of what the input reader was asked for / supplied |
| `colour_policy` | `QWI_COLOUR_CODEC_RGBA8` (only value) |

`QWI_SOURCE_OPTIONS_INIT` gives a zero-flag `QwiSourceOptions`: `open_bytes`
copies the bytes. `QWI_SOURCE_OPEN_BORROW` borrows the caller's buffer (must
stay alive and unchanged until release) and is reported by
`QWI_SOURCE_FLAG_BORROWED_BYTES`. `options == NULL` selects the copy default.

`qwi_source_open_*` accepts only `QWI_DETECT_SUPPORTED` content. Failures:

| Condition | Status | Category | Detail |
|---|---|---|---|
| probe detect unknown | `QWI_E_UNSUPPORTED` | `unsupported` | `probe.unknown_format` |
| probe detect known-unsupported | `QWI_E_UNSUPPORTED` | `unsupported` | `probe.known_unsupported` |
| probe detect corrupt (truncated, zero dim, bad header) | `QWI_E_CORRUPT` | `malformed` | `probe.corrupt` |
| zero-length input | `QWI_E_CORRUPT` | `malformed` | `input.empty` |
| parsed dims/pixels above context limits (e.g. a header-valid 100000×100000 PNG) | `QWI_E_LIMIT` | `too_large` | `limit.dimension` / `limit.pixels` |
| short read before total_size | `QWI_E_CORRUPT` | `io` | `source.short_read` |
| share of borrowed/readat source | `QWI_E_UNSUPPORTED` | `unsupported` | `source.not_shareable` |
| unknown format id in `qwi_format_capabilities` | `QWI_E_NOT_FOUND` | `not_found` | `format.unknown` |

Dimension limits are checked from the parsed header **before** any pixel
decode/allocation. A short read that ends exactly at `total_size` is EOF and
ends as `QWI_E_CORRUPT`/`probe.corrupt`; a short read that ends earlier is an
I/O failure (`source.short_read`). The reader is never asked past
`total_size`.

`qwi_source_open_readat` uses the existing `QwiReadAt` signature:
`size_t (*)(void *user, uint64_t offset, uint8_t *dst, size_t size)` returning
the number of bytes supplied. The SDK reader wrapper clamps requests to
`total_size`, rejects offset/size beyond it without calling the callback and
counts `requested_bytes`/`read_bytes`. For copied byte sources the initial
copy counts as `total_bytes` requested/read; borrowed and readat sources count
only actual reader calls. In this revision Image's parse-only `info_from`
materialises the whole declared range through the reader, so opening a
positional source honestly reports `requested_bytes == read_bytes ==
total_bytes` (never more); every later `qwi_source_frame_info`/thumbnail on it
reads through the reader again and increases those handle-local counters.

`qwi_source_share()` works for copied byte sources: the new handle belongs to
the target context, shares the immutable bytes and already-parsed facts,
starts with its own zero counters, and keeps working after the original
context is released (immutable content is refcounted). Borrowed-byte and readat
sources cannot be shared (`source.not_shareable`).

### 11.2 Frame indexes and `qwi_source_frame_info`

```c
QwiStatus qwi_source_frame_info(const QwiSource *, uint32_t index, QwiFrameInfo *out_info);
```

`index` is the SDK's addressable frame index space `0 .. frame_count-1`:

| Source | Index mapping |
|---|---|
| static image | index 0 `QWI_FRAME_DEFAULT` |
| APNG whose default image is part of the animation (first fcTL before IDAT) | 0..n-1 `QWI_FRAME_ANIMATION`; `has_cover` 0; `animation_frame_count` n |
| APNG with a separate cover (first fcTL after IDAT) | index 0 `QWI_FRAME_COVER`, indexes 1..n `QWI_FRAME_ANIMATION`; `has_cover` 1; `animation_frame_count` n; cover is not in the animation indexes |
| GIF / animated WebP | 0..n-1 `QWI_FRAME_ANIMATION` |
| multi-page TIFF | 0..n-1 `QWI_FRAME_PAGE` (independent page dimensions) |
| PSD/PSB | index 0 `QWI_FRAME_COMPOSITE`, 1..n `QWI_FRAME_LAYER` |

`QwiFrameInfo`: `index` echo, `kind`, `x/y` and `width/height` of the frame's
raster bounding rectangle on the logical canvas (for APNG this is the fcTL
rectangle; for a full-page/static image x=y=0 and width/height are the page),
`display_width/height` of the composed canvas, `delay_ms` (animation delay in
ms, 0 otherwise), `loops` and `has_loop` (`has_loop=1, loops=0` = infinite;
`has_loop=0` = no loop metadata / not animated), `reserved[2] = 0`. It works
from parsed sequence metadata only and never decodes pixels. `index >=
frame_count` → `QWI_E_OUT_OF_RANGE` (`frame.index`). Released source →
`QWI_E_CLOSED` (`closed.handle`).

### 11.3 Thumbnails

```c
QwiStatus qwi_source_thumbnail(const QwiSource *, const QwiThumbnailOptions *,
                               QwiBuffer **out_buffer, QwiThumbnailInfo *out_info);
```

`QwiThumbnailOptions` (use `QWI_THUMBNAIL_OPTIONS_INIT`): `box_width`,
`box_height` (a zero side takes the other side's value — square box; both zero
→ `QWI_E_OUT_OF_RANGE` `thumbnail.box`), `frame` (default 0), `orientation`
(`QWI_ORIENTATION_APPLY` default / `QWI_ORIENTATION_STORED`), `interpolation`
(only `QWI_THUMB_NEAREST` is implemented and advertised), `colour_policy`
(only `QWI_COLOUR_CODEC_RGBA8`), `flags` with
`QWI_THUMB_OPTION_REQUIRE_ALPHA_EXACT`. Unsupported enum values →
`QWI_E_INVALID_ARGUMENT` (`argument.enum`); frame index out of range →
`QWI_E_OUT_OF_RANGE` (`frame.index`).

Fit on display-oriented dimensions (dw, dh) into box (bw, bh), never upscale:
if dw ≤ bw and dh ≤ bh the output is dw × dh; otherwise
f = min(bw/dw, bh/dh), out_w = max(1, floor(dw·f + 0.5)), out_h likewise.
NEAREST mapping for output x: `sx = min(dw-1, floor((2*dx+1)*dw / (2*out_w)))`
(same on y) on the display-oriented pixels. Output is a new
`QwiBuffer` (`QWI_BUFFER_RGBA8`, tight straight RGBA8), owned by the context like
every buffer; it survives source release until `qwi_buffer_release()` or
context release. `out_buffer` is required; `out_info` is optional. Outputs are
cleared on failure.

`QwiThumbnailInfo` reports `width/height`, `frame`, `source`
(`QWI_THUMB_FULL_DECODE_SAMPLED` / `REDUCED_DECODE` / `EMBEDDED` — only the
path that actually ran is ever reported; the baseline implementation always
runs FULL_DECODE_SAMPLED), `orientation_applied`, `interpolation`,
`colour_policy`, `limitations` and the accounted `decoded_bytes` /
`output_bytes`.

`QwiThumbnailInfo.orientation_applied` (M6-1) is a 0/1 copy of Image's raw
"applied orientation tag" for the thumbnail: with `QWI_ORIENTATION_APPLY` it is
1 whenever the source carries an orientation value 1..8 - including identity
1 and decoders that already return upright pixels (TIFF) - and 0 for
`QWI_ORIENTATION_STORED` or no tag. It means "orientation handling covered
this thumbnail", not "a geometric transform ran". `QwiViewResult.flags` and
`QwiViewCost.flags` are stricter (M6-2): `QWI_VIEW_FLAG_ORIENTATION_APPLIED` is
set only when a transform actually ran - never for identity orientation, an
already-upright decoder or STORED. For a source whose transparency is flattened, `limitations` carries
`QWI_LIMIT_ALPHA_NOT_PRESERVED`.  TIFF RGBA with ExtraSamples=2 (unassociated
/ straight alpha) is preserved exactly since the m63 Image/TIFF handover
(pages-3 decodes RGBA32 straight alpha); GIF transparency is preserved since
the M6-1 GIF straight-alpha fix.  TIFF ExtraSamples=1 (associated alpha) is
still flattened by the decoder, reported as `QWI_ALPHA_ASSOCIATED` with
`QWI_LIMIT_ALPHA_NOT_PRESERVED`.  With
`QWI_THUMB_OPTION_REQUIRE_ALPHA_EXACT` such a request fails with
`QWI_E_UNSUPPORTED` and detail `alpha.unsupported` instead of returning
flattened pixels. Without the option the flattened output is returned but the
limitation is always reported — never silently.

### 11.4 `qwi_format_capabilities`

`qwi_format_capabilities(const char *format, QwiFormatCaps *out)` fills a
static per-format record for canonical ids verified by this build (`png`,
`apng`, `jpg`, `gif`, `webp`, `tiff`; `jpeg`/`pjpg`/`tif` are accepted
spellings). Fields: `flags` (`QWI_SOURCE_FLAG_*` this family may carry),
`operations` (`QWI_OP_*`), `limitations` (`QWI_LIMIT_*` that may apply),
`colour_policy`, `format`. Per-input facts are always the authoritative ones
in `QwiSourceInfo`. Unknown id → `QWI_E_NOT_FOUND` (`format.unknown`).


## 12. M6-2 view additions: QwiView, cost estimate, context budget

Appended to ABI major 1: **5 symbols (60 exports total)**, **5 capability ids
(32 total)** and five new structures. No earlier symbol, enum value, structure
layout or semantic changed. The M6-1 `QwiBrowseAbiCheck`/`QwiBrowseLayout` gate
is unchanged; the view/budget structures are validated by their own
`struct_size`, `version` (both `QWI_BROWSE_API_VERSION` = 1) and reserved
fields on every call.

| symbol | purpose |
|---|---|
| `qwi_view_create(context, source, options, &view)` | create a read-only view over a source; `options` may be NULL = `QWI_VIEW_OPTIONS_INIT` (APPLY, CODEC_RGBA8) |
| `qwi_view_release(view)` | release a view (NULL / already released / wrong handle are safe no-ops) |
| `qwi_view_render(view, request, &buffer, result_or_NULL)` | render one viewport tile into a new `QwiBuffer` (`QWI_BUFFER_RGBA8`) |
| `qwi_view_estimate(view, request, &cost)` | report required bytes + path flags without allocating pixels or decoding |
| `qwi_context_set_budget(context, &budget)` | set/replace the context's effective budget caps |

### 12.1 `QwiViewOptions`

`orientation`: `QWI_ORIENTATION_APPLY` (1, default) works in display-orientation
pixels (dw,dh after EXIF); `QWI_ORIENTATION_STORED` (0) maps the stored raster
without EXIF rotation (for a pending-rotation JPEG: stored_width/height).
`colour_policy` must be `QWI_COLOUR_CODEC_RGBA8` (1). `flags` must be 0.
`reserved[4]` must be 0 (room for cache/revision in M6-3+). An invalid
orientation/colour or nonzero flags -> `QWI_E_INVALID_ARGUMENT`
(`argument.enum`); nonzero reserved -> `QWI_E_INVALID_ARGUMENT`
(`browse.reserved`); structure mismatch -> `QWI_E_ABI` (`browse.struct_size` /
`browse.version`). The view is context-owned; it holds a reference to the
source's immutable content, so releasing the source does not invalidate it.
Releasing the view's context releases its views.

### 12.2 `QwiViewRequest` and frozen geometry

Fields: `viewport_width`, `viewport_height` (both > 0; else
`QWI_E_OUT_OF_RANGE` `view.viewport`); `tile_x`, `tile_y`, `tile_width`,
`tile_height`; `scale_num`, `scale_den`; signed Q32.32 `origin_x_q32`,
`origin_y_q32`; `frame`; `flags` (must be 0 in M6-2 -> `argument.enum`);
`reserved[2]` (0; else `browse.reserved`).

* **Tile.** All four tile fields zero means the whole viewport. Otherwise the
  tile must be non-empty and inside the viewport (`tile_x + tile_width <=
  viewport_width`, same on y); a bad tile -> `QWI_E_OUT_OF_RANGE`
  (`view.tile`). Output pixel `(ox,oy)` corresponds to viewport pixel
  `(tile_x+ox, tile_y+oy)` and is byte-identical to that crop of the
  whole-viewport render.
* **Scale.** `scale_num`/`scale_den` are positive (either zero ->
  `QWI_E_OUT_OF_RANGE` `view.scale`). With display dims `(dw,dh)`:
  `sw = max(1, floor((dw*num + floor(den/2))/den))`, `sh` likewise; scaled
  dims are compared with `dw,dh` for the SCALED flag and may exceed 32 bits
  internally (checked 64-bit arithmetic).
* **Mapping.** `sx = floor(origin_x_q32 / 2^32) + vx` (floor for negative
  values; likewise sy). If `0 <= sx < sw` and `0 <= sy < sh`,
  `dx = min(dw-1, floor((2*sx+1)*dw / (2*sw)))` and
  `dy = min(dh-1, floor((2*sy+1)*dh / (2*sh)))`; otherwise the pixel is
  transparent black `(0,0,0,0)`. The denominator is the rounded scaled
  dimension (`sw`/`sh`), the canonical v2 mapping shared with thumbnails and
  codec `sampling=2`; for integer scaled dimensions it equals `den`/`num`.
  Extreme rationals and origins
  (`UINT32_MAX/1`, `1/UINT32_MAX`, `INT64_MIN`, `INT64_MAX`) are handled with
  checked arithmetic.
* **Frame.** `frame` is in the SDK frame index space `0..frame_count-1`
  (APNG with a separate cover: 0 cover, 1.. animation; TIFF pages etc.); an
  index >= frame_count -> `QWI_E_OUT_OF_RANGE` (`frame.index`).
* **Output.** Tight top-down straight RGBA8 (`QWI_BUFFER_RGBA8`) of
  `tile_width x tile_height`; the buffer is context-owned and survives source
  and view release until `qwi_buffer_release()` / context release.

### 12.3 `QwiViewResult` and flags

`width`/`height` are the resolved tile dims, `frame` echoes the request.
`flags` (also in `QwiViewCost.flags`):

| flag | value | meaning |
|---|---|---|
| `QWI_VIEW_FLAG_NATIVE_REGION` | 1 | M7: a codec-native stream path produced the pixels (path 2 random region or path 3 sequential scan) |
| `QWI_VIEW_FLAG_POST_CROP` | 2 | full-frame decode then crop/scale (fallback path 1); never combined with NATIVE_REGION |
| `QWI_VIEW_FLAG_FROM_CACHE` | 4 | the returned tile came from an output cache entry (decoded_bytes = 0, working_bytes = 0) |
| `QWI_VIEW_FLAG_ORIENTATION_APPLIED` | 8 | set only when an EXIF transform actually ran for this render |
| `QWI_VIEW_FLAG_SCALED` | 16 | set when `sw != dw` or `sh != dh` |

`ORIENTATION_APPLIED` is 0 for identity orientation, for decoders that already
return upright pixels, and for the STORED policy (contrast with the M6-1
thumbnail's `orientation_applied` above). `generation` is bumped by 1 on every
`qwi_view_render` call made on the view (including refused/failed calls;
`qwi_view_estimate` never bumps it; M6-3 seeding). Byte counters:
`decoded_bytes` = the full-frame decode raster bytes A's stats report (`img.size`
in the codec output format: RGBA32 4 B/px, RGB24 3, GRAY8 1, stored dims);
`working_bytes` = `dw*dh*4` display RGBA8 raster staged for mapping;
`output_bytes` = tile pixels * 4; `cache_bytes` = 0. No pixels or results are
published on failure (`out_buffer` is NULL, `out_result` cleared).

### 12.4 `QwiViewCost` (estimate) and the budget pre-flight

`qwi_view_estimate(view, request, &cost)` validates exactly like render and
reports the same geometry (`decoded_width/height` = stored decode raster dims,
`display_width/height` = dims after the orientation policy,
`scaled_width/height`, `output_width/height`), `frame`, `flags` and the
required `decoded_bytes`, `working_bytes`, `output_bytes`, `cache_bytes`
(= 0). It allocates no pixels and does not decode. For a single-frame
positional source it also reads no metadata through the reader (dims come from
the parsed source facts); a multi-frame positional source reads its frame
facts (one metadata pass) - still no pixel decode.

`decoded_bytes` is `stored raster dims x out_format bytes per pixel`
(`QwiSourceInfo` does not carry out_format separately; the value is
`decoded_width*decoded_height* bpp` in the cost fields). It is a conservative
requirement: A's decoder can emit a smaller raster per frame (e.g. optimized
GIF frames that turn out opaque are RGB24 = 288 B instead of the 384 B the
source out_format implies); `QwiViewResult.decoded_bytes` is A's actual stat
and may then be smaller than the estimate. Budget refusal uses the
conservative estimate, matching Image's own region pre-flight.

Before any full-frame decode or output allocation the same pre-flight runs
for estimate and render, in this order:

1. parsed source bytes > `budget.max_source_bytes` -> `QWI_E_LIMIT`
   `budget.source`
2. required decoded bytes > `budget.max_decoded_bytes` -> `QWI_E_LIMIT`
   `budget.decoded`
3. working bytes > `budget.max_working_bytes` -> `QWI_E_LIMIT` `budget.working`
4. output tile dims > context `max_dimension` -> `QWI_E_LIMIT`
   `limit.dimension`; tile pixels > context `max_pixels` -> `QWI_E_LIMIT`
   `limit.pixels`
5. output bytes > `budget.max_output_bytes` -> `QWI_E_LIMIT` `budget.output`

A refusal publishes nothing and leaves the view usable: a smaller request (or
a restored budget) succeeds on the same handle. Need a boundary comparison:
`required == cap` is allowed, one less is refused.

### 12.5 `QwiBudget` and `qwi_context_set_budget`

`QwiBudget` (64 bytes, `QWI_BUDGET_INIT`): `max_source_bytes`,
`max_decoded_bytes`, `max_working_bytes`, `max_output_bytes`,
`max_cache_bytes`, `max_live_jobs`; `reserved[2]` must be 0.

Each call **replaces the effective budget**; there is no per-field set-only
operation. A zero field restores that category's default/inherit value:

| field | default/inherit |
|---|---|
| `max_source_bytes` | context `max_encoded_bytes` |
| `max_decoded_bytes` | context `max_pixels * 4` |
| `max_working_bytes` | context `max_pixels * 4` |
| `max_output_bytes` | context `max_pixels * 4` |
| `max_cache_bytes` | 0 = inherit (no explicit cache cap; hard ceiling `max_pixels * 4`); a cache's own `max_bytes` 0 or `QWI_VIEW_OPTION_NO_DEFAULT_CACHE` disables retention |
| `max_live_jobs` | 0 = default scheduling (hard ceiling 4096) |

A nonzero value above its hard ceiling -> `QWI_E_OUT_OF_RANGE` with detail
`budget.<category>` (`budget.source`, `budget.decoded`, `budget.working`,
`budget.output`, `budget.cache`, `budget.live_jobs`) and **nothing** is
changed (the call is atomic). Otherwise every field is stored: a nonzero
value caps the category (<= its default), zero restores the default - so a
caller may tighten and later restore with zeros. `max_cache_bytes` and
`max_live_jobs` are stored for M6-3; there is no cache and no async job in
M6-2. Invalid header -> `QWI_E_ABI` (`browse.struct_size` /
`browse.version`); nonzero reserved -> `QWI_E_INVALID_ARGUMENT`
(`browse.reserved`); NULL arguments -> `argument.null`.

Limits are checked before allocation; exceeding returns `QWI_E_LIMIT`
(`budget.<category>`), publishes nothing and leaves handles usable. The
context limits at open time (`limit.dimension`, `limit.pixels`,
`input.too_large`) are unchanged.


## 13. M6-3 async additions: executor, jobs, prefetch, cache, accounting, shutdown

All M6-3 entry points live in `qwi_browse.h` next to the M6-2 view API and use
`QWI_BROWSE_API_VERSION 1`; ABI major stays 1.  Every structure carries its own
`struct_size`/`version` and is validated on each call (`browse.struct_size` /
`browse.version` -> `QWI_E_ABI`).

### 13.1 Constants and types

* `QWI_JOB_QUEUED=0`, `QWI_JOB_RUNNING=1`, `QWI_JOB_SUCCEEDED=2`,
  `QWI_JOB_FAILED=3`, `QWI_JOB_CANCELLED=4` (`QwiJobState`).
* `QWI_VIEW_REQUEST_PREFETCH = 1u<<0` is a `QwiViewRequest.flags` bit accepted
  only by `qwi_executor_submit` when the executor has prefetch enabled; render
  and estimate reject it (`argument.enum`).  All other bits are rejected
  everywhere.
* `QWI_WAIT_INFINITE = 0xffffffffu` for wait/drain/shutdown.
* `QWI_ACCOUNTING_FLAG_SCRATCH_UNKNOWN = 1u<<0`: codec scratch memory is not
  observable, so `scratch_peak_bytes` is `UINT64_MAX` and this flag is always
  set in `qwi_context_accounting`.
* `QwiExecutorOptions` {worker_count, queue_depth, prefetch_enabled,
  max_live_jobs, reserved[2]}: worker_count 0 -> 1 (1..64), queue_depth 0 ->
  32 (1..4096 queued), prefetch_enabled 0/1 (default 0), max_live_jobs 0 ->
  inherit (min(context `budget.max_live_jobs` when nonzero, worker_count +
  queue_depth); 1..4096).  Bad header/reserved/enum/bounds -> `QWI_E_ABI`
  (`browse.*`), `argument.enum`, `browse.reserved`, `executor.options`.
* `QwiCacheOptions` {max_bytes, max_entries, max_entry_bytes}: 0 means
  disabled for max_bytes (default; no retention) and "no count/entry cap" for
  the other two.
* `QwiViewOptions` is 40 bytes in M6-3: offsets 0..19 unchanged, then
  `reserved0` (must be 0 at 20), `QwiCache *cache` at 24, `uint64_t revision`
  at 32.  The 36-byte M6-2 layout is still accepted as legacy: it means
  `cache = NULL`, `revision = 0` and all four old reserved words must be 0.
  Any other struct_size -> `browse.struct_size`.  A cache must belong to the
  same context (`argument.context`).
* `QwiCacheStats` and `QwiAccounting` layouts are in the table above;
  `QWI_CACHE_OPTIONS_INIT`, `QWI_CACHE_STATS_INIT`, `QWI_ACCOUNTING_INIT`,
  `QWI_EXECUTOR_OPTIONS_INIT` zero-fill everything except size/version.

### 13.2 Executor and jobs

* `qwi_executor_create(context, options, &ex)` creates a worker pool (default
  1 worker) and a FIFO queue; `qwi_executor_release` cancels pending and
  running work and returns once its workers have stopped.  Job handles stay
  valid until `qwi_job_release` (or context release).
* `qwi_executor_submit(ex, view, request, &job)` validates the request exactly
  like `qwi_view_estimate` / render (same geometry and budget pre-flight) and
  applies the queued/live limits at submit (`QWI_E_LIMIT budget.live_jobs`);
  on any failure no job is created.
* A **current** submit (no PREFETCH flag) bumps the view's uint64 generation
  (the same counter as a sync `qwi_view_render`; a rejected render also bumps
  it) and eagerly cancels every queued prefetch of that executor/view.  A
  **prefetch** submit does not bump the generation and carries the current
  value.
* `qwi_job_poll(job,&state)` never waits; `qwi_job_wait(job,timeout_ms,&state)`
  returns `QWI_OK` for any terminal state (`SUCCEEDED`, `FAILED`, `CANCELLED`)
  and `QWI_E_TIMEOUT` (`job.timeout`) if still queued/running (0 = immediate,
  `QWI_WAIT_INFINITE` = forever).  `qwi_executor_drain(ex,timeout_ms)` waits
  for the executor to have no live jobs (`executor.timeout` on timeout).
* `qwi_job_result(job,&buffer,&result)`: before terminal -> `QWI_E_STATE`
  `job.not_ready`; cancelled -> `QWI_E_CANCELLED` `job.cancelled`; failed ->
  the job's original status/category/detail/message; succeeded but superseded
  by a newer current submit/render on the same view -> `QWI_E_STALE`
  `job.stale` with a NULL buffer.  A current, succeeded job returns a fresh
  `QwiBuffer` on every call (the job keeps its own copy until release);
  `QwiViewResult.generation` is the job's generation snapshot.
* `qwi_job_cancel(job)` may be called from any thread at any time: a queued
  job becomes `CANCELLED` immediately, a running job is asked to stop at the
  next decode cancellation poll (then `CANCELLED`), terminal jobs are
  unchanged.  Cancel never blocks on the queue.  `qwi_job_release` is
  idempotent; use after release returns `QWI_E_CLOSED` `closed.handle`.

### 13.3 Jobs and the output cache

Jobs (current and prefetch) use the view's cache.  A hit returns
`QWI_VIEW_FLAG_FROM_CACHE`, `decoded_bytes = 0`, `working_bytes = 0`,
`cache_bytes = entry bytes`; a miss decodes and stores into the cache when
admitted.  Prefetch therefore warms the cache for a later current job/render
(which still goes through the generation check).  Buffer bytes are
`output_bytes`.

* The cache stores **rendered output tiles only** (no decoded raster cache).
  Key = source content_tag + total_bytes, view `revision`, frame, orientation,
  colour_policy, output kind (1 = view tile RGBA8), scale num/den, viewport
  w/h, resolved tile x/y/w/h, origin_x_q32/origin_y_q32.  M7: byte sources
  use content_tag + total_bytes; reader-backed sources use the unique identity
  of the open (`source_id`) + total_bytes + revision, so a reopened/replaced
  path never hits old pixels.  Reader-backed views with cache == NULL and no
  `QWI_VIEW_OPTION_NO_DEFAULT_CACHE` use an SDK-internal cache bounded by
  `min(32 MiB, total/4)`; byte-source views with cache == NULL retain nothing.
  Asynchronous jobs use the same cache.  A superseded (stale-generation) or
  cancelled request never stores into the cache.
* LRU. `qwi_cache_stats` reports hits, misses, evictions, entries, bytes,
  peak_bytes, stores, rejected_too_large, invalidations and the configured
  caps.  `qwi_cache_clear` empties entries/bytes but keeps cumulative counters
  and peak.  `qwi_cache_set_budget(cache,max_bytes)` changes the cap and
  evicts to fit.  `qwi_cache_invalidate_source(cache, content_tag)` removes
  entries of that content; `qwi_cache_invalidate_generation(cache, revision)`
  removes entries with that view revision value (not the view generation
  counter).  Context `budget.max_cache_bytes` (when nonzero) is a further cap.
* A hit never changes the recorded generation; a sync render still bumps its
  view's generation as usual, and a cache hit result reports that generation.
  `qwi_view_estimate` never consults the cache (`FROM_CACHE` never appears in
  a cost).
* A cache handle released while a view still points at it is simply detached:
  renders succeed without caching.  `qwi_cache_release` is idempotent.

### 13.4 Accounting

`qwi_context_accounting(context,&acc)` reports, for the whole context, live
and peak bytes for: `source` (immutable copied source bytes held), `decoded`
(codec raster during render), `working` (display RGBA8 staging), `cache`
(retained entry bytes), `output` (all live `QwiBuffer` pixel bytes),
`job_metadata` (job/executor bookkeeping while a job handle exists), plus
cumulative `cache_hits`, `cache_misses`, `cache_evictions`, `decode_calls`,
`copy_calls`.  Peaks are high-water marks since context creation.  Live values
drop back to 0 when the object is released.  `flags` always carries
`QWI_ACCOUNTING_FLAG_SCRATCH_UNKNOWN`; `scratch_peak_bytes` is `UINT64_MAX`.
Queries are available after shutdown.

### 13.5 Context shutdown

`qwi_context_shutdown(context,timeout_ms)` marks the context shut down,
cancels every executor's queued and running jobs, refuses ALL new work and
waits up to the timeout for live jobs to finish (`QWI_E_TIMEOUT`
`context.timeout` if not drained; `QWI_OK` otherwise; repeatable and
idempotent).  Once shutdown has started these return `QWI_E_CLOSED`
`context.closed`: `qwi_source_open_bytes`, `qwi_source_open_readat`,
`qwi_view_create`, `qwi_executor_create`, `qwi_cache_create`,
`qwi_executor_submit`, `qwi_view_render`.  Queries, stats, poll/wait/result,
cancel and all release calls keep working.  `qwi_context_release` shuts the
context down first and frees everything.

### 13.6 M6-3 error tokens

`context.closed`, `closed.handle`, `view.prefetch_disabled`, `executor.options`,
`budget.live_jobs`, `job.not_ready`, `job.cancelled`, `job.stale`,
`job.timeout`, `executor.timeout`, `context.timeout`, plus the existing
`argument.null`, `argument.enum`, `argument.context`, `browse.struct_size`,
`browse.version`, `browse.reserved`, `memory.allocation`.


## 14. M6-4 timeline additions (host-clocked animation)

`QwiTimeline` is an opaque, context-owned, read-only timing plan over an
animated source (APNG, GIF, animated WebP).  `qwi_timeline_create(source,&tl)`
reads the engine's parsed animation facts (`QwiFrameInfo` delay_ms / loops /
has_loop) and creates the handle; it never decodes pixels.  The library runs
no timer or thread: the host passes the elapsed playback time to
`qwi_timeline_at()`.  Static PNG/JPEG, multi-page TIFF, cover-only and other
non-animated sources -> `QWI_E_UNSUPPORTED` detail `timeline.not_animated`
(no handle).  `qwi_timeline_create` is new work: after `qwi_context_shutdown`
it returns `QWI_E_CLOSED` `context.closed`; `info`/`frame`/`at`/`seek_index`
are queries and stay usable after shutdown.  A timeline holds a reference to
its source's immutable content (like a view), so the source may be released
first.  `qwi_timeline_release` (NULL / already released is a no-op); use after
release -> `QWI_E_CLOSED` `closed.handle`.  Layouts are in the table above;
`QWI_TIMELINE_INFO_INIT` / `QWI_TIMELINE_FRAME_INIT` /
`QWI_TIMELINE_POSITION_INIT` zero-fill everything except size/version.

### 14.1 Frame indexes and view mapping

Timeline animation frame indexes are `0 .. frame_count-1` counting only real
animation frames (a separate cover is excluded).  `QwiTimelineFrame` (from
`qwi_timeline_frame(tl,index,&frame)`) carries `delay_ms`, `start_ms` (offset
within one iteration) and `view_frame_index`, the index to pass to
`QwiViewRequest.frame` / `qwi_source_frame_info`:
`view_frame_index = animation index + (has_cover ? 1 : 0)`, i.e. for an APNG
with a default cover the cover is view frame 0 and animation frames are view
indexes 1..n; for GIF/animated WebP (and APNG without a cover) they are equal.
An out-of-range index -> `QWI_E_OUT_OF_RANGE` `frame.index`.

### 14.2 Timing and looping

`qwi_timeline_info` fills `frame_count`, `has_loop`, `loops` and
`total_duration_ms` (sum of the per-frame delays = one iteration).
`has_loop=1, loops=0` = infinite (wrap for any uint64 time); `has_loop=1,
loops=N` = N iterations (0..N-1), time >= N*total -> `QWI_E_OUT_OF_RANGE`
`timeline.time`; `has_loop=0` = one play, time >= total -> the same error.
N*total is overflow-checked in 64-bit; a finite limit above UINT64_MAX is
effectively unbounded for uint64 time.  A frame boundary starts the next
frame and the iteration boundary starts the next iteration.  A timeline whose
delays are all zero has total_duration_ms = 0: only time_ms 0 is valid
(frame 0, iteration 0); any greater time -> `timeline.time`.

`qwi_timeline_at(tl, time_ms, &pos)` fills `QwiTimelinePosition`:
`frame_index` (animation index), `frame_delay_ms`, `iteration` (zero-based),
`local_ms` = time since the ITERATION's start (0 .. total-1), `frame_start_ms`
= frame offset within one iteration, `iteration_start_ms` = absolute time at
the iteration start, and `frame_local_ms` = `local_ms - frame_start_ms`
(0 .. frame_delay_ms-1).  Example (APNG blend/dispose, total 750, loops 3):
time 2249 -> frame 4, iteration 2, local_ms 749, frame_start_ms 700,
frame_local_ms 49, iteration_start_ms 1500; time 2250 -> `timeline.time`.

`qwi_timeline_seek_index(tl, index, &pos)` returns the start position of
animation frame index in iteration 0: `frame_index=index`, `iteration=0`,
`local_ms = frame_start_ms = starts[index]`, `frame_local_ms=0`,
`iteration_start_ms=0`; an index outside 0..n-1 -> `frame.index`.

Errors: `argument.null`, `browse.struct_size` / `browse.version` (ABI),
`browse.reserved`, `frame.index`, `timeline.time`, `timeline.not_animated`,
`closed.handle`, `context.closed`.  Capability `timeline` (appended, 40 ids).

## 18. M7 additions: positional file sources, unified session budget, stream views, scaled-window cache

ABI major stays 1.  M7 appends symbols, structures and capability ids; all M6
signatures, layouts, statuses and semantics remain valid.  M7 changes only
what a reader-backed (positional) browse *view* does on the M7 paths; byte
sources keep the M6 path unless a new API is called.

### 18.1 Positional file source and reader traffic

```c
QwiStatus qwi_source_open_path(QwiContext*, const char *utf8_path,
                               const QwiSourceOptions*, QwiSource**);
QwiStatus qwi_source_open_file(...);   /* identical alias */
QwiStatus qwi_source_reader_stats(const QwiSource*, QwiReaderStats*, int reset);
```

`qwi_source_open_path` opens a UTF-8 path in native code (Windows
`CreateFileW` + `ReadFile` with an explicit `OVERLAPPED` offset; Linux
`open(O_CLOEXEC)` + `pread`, 64-bit offsets) and owns the handle until the
source and every view/job holding it is released (or the context is released).
Every read is performed by the native library on whatever thread needs it, so
an executor worker or Dart worker isolate can drive it without calling back
into the isolate that created the handle.  The source is reader-backed:
cache identity is the unique identity of this open, it is not shareable, and
it carries handle-local counters.  Errors: open/stat failure ->
`QWI_E_NOT_FOUND` / `QWI_ERROR_NOT_FOUND` / `"input.open_file"`; empty file ->
`QWI_E_CORRUPT` / `"input.empty"`; too large -> `QWI_E_LIMIT` /
`"budget.source"`; a closed context -> `QWI_E_CLOSED` / `"context.closed"`.

`QwiReaderStats` (104 bytes, `QWI_READER_STATS_INIT`) reports `calls`,
`bytes_requested`, `bytes_read`, `max_request`, `min_offset` (`UINT64_MAX`
when no call), `max_end`, `short_reads`.  `reset != 0` returns the snapshot
and then clears all of them (and the `QwiSourceInfo` requested/read bytes).
Counters include open-time header/directory parsing and every plan/read
performed on the handle.

### 18.2 Reader limits (browse vs editing)

Editing and byte-source opens keep `max_encoded_bytes`, `max_dimension` and
`max_pixels` exactly as in M6.

Reader-backed browsing uses a **browse source cap** = `min(explicit
QwiContextOptions.max_encoded_bytes, explicit QwiBudget.max_source_bytes,
QWI_BROWSE_DEFAULT_MAX_SOURCE_BYTES = 1 TiB)`.  The default 128 MiB
`max_encoded_bytes` does not gate positional sources; an explicitly supplied
value does.  The cap is enforced in `qwi_source_open_path/open_readat/open_file`
before any reader call, and re-checked in view planning (so a later
`qwi_context_set_budget` tightens already-open sources).  Source geometry
(width, height, pixel count) is not checked for reader sources; a streaming
request may address a >1e9-pixel source.

For reader sources the default category limits for `decoded`, `working` and
`output` are the session total budget, so a bounded full-frame fallback (for
example an animated or oriented large source that needs a whole-frame
fallback) is admitted when the session total fits.  An explicit `QwiBudget`
category cap still applies, and
an explicit `QwiContextOptions.max_pixels` still bounds the fallback full
decode and the output tile.  `max_dimension`/`max_pixels` always bound the
output raster: the 1920x1080 and 4K viewports are within the defaults; a single
output above the 20,000,000-pixel ABI ceiling must be split into viewports or
tiles.  `qwi_view_path`/`qwi_view_estimate` report these refusals before any
allocation or read.

### 18.3 Unified session budget

`QwiMemoryBudget` (24 bytes; `QWI_MEMORY_BUDGET_INIT`): `max_total_bytes == 0`
selects `QWI_BROWSE_DEFAULT_TOTAL_BYTES` (256 MiB); a nonzero value (for
example 128 MiB) tightens the session; values above
`QWI_BROWSE_HARD_MAX_TOTAL_BYTES` are rejected (`budget.total`).

`qwi_context_memory_usage` fills `QwiMemoryUsage` (192 bytes,
`QWI_MEMORY_USAGE_INIT`).  The first 72 bytes are the original M7 layout;
callers that pass the legacy 72-byte `struct_size` are still accepted and only
that prefix is written.  New fields: six per-category live/peak pairs,
`scratch_peak_bytes`, and `flags` (`QWI_MEMORY_USAGE_FLAG_SCRATCH_UNKNOWN`).
`total_live = sum(live categories) + reserved_live`; `total_peak` is the
high-water mark of the same sum.

Every session-held byte is admitted before allocation under
`budget_total_bytes`: encoded source copies, materialised positional bytes
before a fallback, decoded rasters, per-call working sets, persistent stream
session/index bytes, cached outputs (including scaled windows), returned output
buffers, job metadata and in-flight/pending-release reservations.  Admission
checks the total and per-category caps; under pressure it first stops queued
prefetch, cancels superseded (older-generation) running jobs, and evicts
least-recently-used cache entries before refusing with `QWI_E_LIMIT`
`"budget.total"` (message gives the need, budget and available bytes).  A
refusal publishes no buffer and leaves handles usable for smaller requests.
Budget accounting is exact for the bytes the SDK and Image allocate; allocator
alignment and OS page rounding are the only tolerance.  On a separate axis,
the M7 stream session itself is included (see 18.4) so `working_live` stays
nonzero while a reader-backed view is alive.

`QwiBudget` (M6) remains the category API: in it and in `QwiCacheOptions`, a
zero value means "restore default / inherit", not "disable".  Zero retention
is expressed by a cache's own `max_bytes == 0` or by
`QWI_VIEW_OPTION_NO_DEFAULT_CACHE` (18.5).

### 18.4 Streaming views: plan, session, path and fallback

For reader-backed sources the SDK creates one persistent Image stream session
per view (`qwimage_pixels_stream_session_create`: reader adapter plus the
codec's bounded checkpoint index) and serialises plan/decode on that view with
a per-view lock.  Different views have independent sessions; a session is
never used concurrently.  The session's fixed bytes plus its index limit are
reserved before the session is created and committed to `working` for the
view's lifetime; they are released with the view.  Formats whose plan reports
no native stream at all (interlaced PNG, animated formats, unsupported
layouts, progressive JPEG until the codec reports streaming) release the
session immediately and use a bounded full-decode fallback.  Static
single-frame Adam7 interlaced PNG is now a native sequential stream (seven
passes, no whole-frame raster); animated PNG still takes the fallback.
`qwi_view_path` reports, without allocating pixels or reading the source:

* `path`: 1 full decode then crop/scale, 2 random native region, 3 sequential
  native scan;
* `fallback`: 0 when native, otherwise the Image stream fallback reason
  (1 format/layout not native, 2 interlaced, 3 frame kind, 4 orientation,
  5/6 budget, 7 unsupported);
* `native_region`: 1 only for path 2;
* `working_bytes`: the whole working reservation for the request (persistent
  session/index plus the per-call working set), `output_bytes`, and
  `scan_rows` (warm estimate when the index already has checkpoints).

`qwi_view_render` reports `QWI_VIEW_FLAG_NATIVE_REGION` only when a native
stream produced the pixels and `QWI_VIEW_FLAG_POST_CROP` only for the
full-decode fallback; `decoded_bytes` is 0 for native streams and cache hits;
`working_bytes` is the per-call working set (0 on a cache hit; the persistent
session/index is in `working_live`).  At 1:1 with the tile fully inside the
source a source window is requested (random-access codecs such as BMP/TIFF do
not scan the whole image); scaled and partially-outside requests use a
rational scaled request with a signed origin (transparent outside the scaled
image).  The plan and the render use the same request construction.  A
fallback is refused before any read/allocation when its whole requirement
(source + decoded + working + output) does not fit the total budget; the error
is `QWI_E_LIMIT` `"budget.total"` / `"budget.source"` etc.

When the installed Image headers lack the M7 stream plan/session surface the
SDK still builds and keeps the earlier stateless PNG-only sequential stream;
all other reader layouts are then reported as fallback 1.

### 18.5 Cache identity, default cache and scaled-window cache

Key: source identity + `QwiViewOptions.revision` + frame + orientation policy
+ colour policy + kind + scale_num/den + viewport/tile + origin.  Byte sources
use the full-content tag plus total size; reader sources use the unique
identity of the open plus total size and revision.  A reopened path is a new
identity, so a replaced file never hits old pixels.

Reader-backed views created with `cache == NULL` and without
`QWI_VIEW_OPTION_NO_DEFAULT_CACHE` use an SDK-internal output cache bounded by
`min(32 MiB, total/4)`, created lazily and released with the view/context; it
is charged to CACHE and the session total.  Byte-source views keep the M6
behaviour (cache NULL = no retention).  An explicit cache always wins; a cache
with `max_bytes == 0` retains nothing.  All caches of a session share the
total budget and the LRU/pressure eviction.

M7 scaled-window cache: for a **whole-viewport** render on a reader-backed
streaming view with a cache, the SDK may render and retain a scaled window
instead of only the requested tile:

* when the whole scaled image fits the effective cache entry limit (for
  S-PNG324 at fit: 1440x1080 = 6.2 MiB), the window is the whole scaled image;
* otherwise the clipped viewport rectangle plus a pan margin (up to half the
  viewport, clamped to 960 scaled pixels) is used, as long as it fits the
  entry limit (1920x1080 -> up to 3840x2160 = 31.6 MiB, within a 32 MiB cap);
* any later whole-viewport request at that source/revision/frame/orientation/
  colour/scale whose clipped rectangle is covered by a cached window is a
  pure crop (transparent outside the scaled image): `FROM_CACHE`,
  `decoded_bytes = 0`, `working_bytes = 0`, `cache_bytes = output_bytes`,
  zero reader traffic;
* the call that builds the window reports `working_bytes` = the window's
  per-call working set and `cache_bytes` = the window bytes stored (0 when it
  could not be retained); `output_bytes` is always the returned tile/viewport.

The window is an opportunistic cache: if the total budget, cache entry limit
or window plan cannot accommodate it the request falls back to the direct path
with the same pixels.  256px tile requests inside a larger viewport (the 5x5
grid replay) never build a window: they keep the exact-tile cache and the
direct session-index path.  Window entries expire by LRU and pressure like any
other cache entry; a cached window is only served for the identical source
identity/revision/frame/orientation/colour/scale and a covering rectangle.
The response does not depend on whether a window was used (crop semantics
match the whole scaled image byte-for-byte).

Cancellation and generations: queued jobs cancel immediately; a running job
polls its cancel flag through the codec (read/decode/scale loops); the final
check before any cache write is the pair (cancel, current generation).  A
cancelled request publishes no output, writes no cache entry and never
poisons the next request; a superseded request completes with a buffer but
`qwi_job_result` returns `QWI_E_STALE`, and it never writes the cache.
Closing drains workers, releases session/index/cache/output reservations and
invokes no caller callback after shutdown/release.

### 18.6 Colour and transparency limits

M7 browse remains codec-RGBA8 (straight alpha, top-down): no ICC profile,
gamma or other colour management is applied.  Sources carrying ICC/gamma are
reported with `QWI_LIMIT_COLOUR_UNMANAGED`; alpha flattening (e.g. TIFF
associated alpha) is reported with `QWI_LIMIT_ALPHA_NOT_PRESERVED`; >8-bit
sources are normalised to 8 bits and flagged `QWI_LIMIT_BIT_DEPTH_REDUCED`.
No M7 path claims colour management or exact >8-bit output.  TIFF
ExtraSamples semantics, premultiplied-alpha handling and orientation fallbacks
follow the Image/TIFF/JPEG packages and are reported through the path/fallback
and limitation fields, never hidden.

### 18.7 POSIX read-ahead prefetch (Linux, sequential PNG only)

On POSIX, an SDK-owned positional file source (`qwi_source_open_path` /
`qwi_source_open_file`) may use a background read-ahead ring while a
**sequential PNG stream** decode runs (`qwi_view_plan`: native path 3 and
source format `png`).  It is never enabled for BMP/TIFF/BigTIFF random-access
blocks, JPEG, interlaced/fallback paths, thumbnails, caller-supplied
`qwi_source_open_readat` readers, or Windows.

* Ring: 8 MiB data + 1 MiB producer chunk buffer = 9 MiB, admitted from the
  session total budget into `working` before the thread starts.  If the
  admission fails (tight budget / minimum working-set cases) the prefetch is
  simply skipped and the decode uses synchronous `pread`; the request is
  never refused because of the ring.  The 9 MiB is released when the decode
  returns, so `working_live` returns to the session/index reserve.
* Lifecycle: the thread is started immediately before the two
  `qwi__stream_session_decode` call sites (normal stream and scaled-window)
  and stopped+joined as soon as the decode returns (success, error or
  cancel).  No background read exists when `qwi_view_render`/`qwi_job_result`
  returns, when a cache hit is served (cache hits never start it), or after a
  cancel is confirmed; the reader handle owns the thread and joins it on
  source release should a stop be missed.
* Behaviour: the first read is synchronous and primes the window after the
  request; the producer then reads 1 MiB chunks sequentially into the ring;
  ring hits are copied out and consumed; a request that jumps outside the
  ring is served synchronously and restarts the window after that request; at
  EOF a short read ends the producer.  Reader callbacks from the decoder may
  block briefly until the producer has the requested bytes.
* Reader counters: while the prefetch thread is active, `QwiReaderStats`
  reports real file I/O: each background or synchronous pread is one call
  with its requested/supplied bytes, max request, offset range and short-read
  count; ring hits are not extra I/O and are not double-counted
  (`bytes_read == bytes_requested` for successful reads).  Read-ahead can
  read at most 8 MiB beyond what the decoder consumed, so `bytes_read` may
  exceed the decoder's logical request total by that bounded amount; this is
  reported as real I/O and is not hidden.  Outside the prefetch window the
  counters keep their callback-call meaning.
* Memory: under a 128 MiB session budget with S-PNG324 the ring adds 9 MiB to
  the native peak (about 100 MiB -> 109 MiB), still below 128 MiB; the ring
  never bypasses the session total or the cache budget.
