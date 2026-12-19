# Native C API reference — Quirewise Image SDK ABI 1

Public header: `#include <quirewise/image_sdk/qwi.h>`.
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

## 1. Loading, identity, ABI and capabilities

```c
unsigned int qwi_abi_version(void);        /* returns 1 */
const char  *qwi_abi_library_id(void);     /* returns "quirewise_image_sdk" */
const char  *qwi_version_string(void);     /* e.g. "0.1.0" */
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
build implements and its tests exercise; do not free. ABI 1 publishes 12 ids:
`open.rgba8`, `open.png.static8`, `open.ir.text`, `open.ir.binary`,
`snapshot.immutable`, `edit.duplicate`, `edit.grayscale`, `edit.undo`,
`render.rgba8`, `encode.png`, `save.ir.text`, `save.ir.binary`. Absence means
"not supported in ABI 1". See [CAPABILITIES.md](CAPABILITIES.md).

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

`QwiErrorCategory` is a coarse stable family. Values 1–11 match the Dart
binding's `ImageFailure` names; 12–15 cover additional C situations:
`none=0`, `incompatible_library=1`, `malformed=2`, `unsupported=3`,
`out_of_range=4`, `too_large=5`, `cancelled=6` (reserved), `closed=7`,
`missing_dialect=8`, `fidelity_loss=9` (reserved), `io=10` (reserved: the
in-memory API performs no file I/O), `internal=11`, `invalid_argument=12`,
`memory=13`, `state=14`, `not_found=15`.

Stable names: `qwi_status_name(QwiStatus)` → `ok`, `invalid_argument`,
`library`, `abi`, `corrupt`, `unsupported`, `limit`, `nomem`, `closed`,
`internal`, `state`, `not_found`, `out_of_range` (else `unknown`);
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

The PNG header is inspected before decoding. Rejections: non-PNG →
`QWI_E_UNSUPPORTED` (`png.signature`); APNG `acTL` → `QWI_E_UNSUPPORTED`
(`png.animated`); frame count != 1 → `QWI_E_UNSUPPORTED` (`png.multi_frame`);
bit depth != 8 → `QWI_E_UNSUPPORTED` (`png.bit_depth`); unsupported colour type
→ `QWI_E_UNSUPPORTED` (`png.color_type`); zero dimensions / bad IHDR / invalid
compression/filter/interlace method → `QWI_E_CORRUPT` (`png.header`); truncated
chunks → `QWI_E_CORRUPT` (`png.truncated`); decoder format/decode failure →
`QWI_E_CORRUPT` (`png.decode`). Size above `max_encoded_bytes` →
`QWI_E_LIMIT` (`input.too_large`); IHDR dimensions above `max_dimension` or
pixels above `max_pixels` → `QWI_E_LIMIT` (`limit.dimension` / `limit.pixels`)
before decoding. Empty input → `QWI_E_CORRUPT` (`input.empty`).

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
    QWI_BUFFER_IR_TEXT = 3, QWI_BUFFER_IR_BINARY = 4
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
  6, straight alpha, lossless, no `acTL`) via Image's pixels API. Format
  `QWI_BUFFER_PNG`; `info.width/height` = canvas size. `QWI_OUTPUT_JPEG`
  returns `QWI_E_UNSUPPORTED` (`encode.jpeg.unsupported`); no format
  substitution or alpha drop. Unknown target → `QWI_E_INVALID_ARGUMENT`
  (`argument.enum`). Exceeding `max_encoded_bytes` or encoder limits →
  `QWI_E_LIMIT` (`limit.encoded_bytes`). Format `QWI_BUFFER_IR_*` for save.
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
* Encode/internal: `encode.unsupported`, `encode.jpeg.unsupported`,
  `encode.png`, `memory.allocation`, `internal.state`, `internal.invariant`.

Bindings should branch on `QwiStatus` (or `QwiErrorCategory`) and use `detail`
and `message` for diagnostics. Messages are English and may add specifics; the
tokens above are the stable part.
