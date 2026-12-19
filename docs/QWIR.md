# Project interchange: QWIR text / QWB binary and the image dialect

`qwi_save_ir` and `qwi_open_ir` exchange image **projects** (instances, resource
sharing, bindings, geometry and pixel payloads) as self-contained documents in
the `org.quirewise.image` version-1 dialect, encoded by the linked Quirewise IR
0.1 prototype as QWIR text (`qwi 0.1;`) or QWB binary. PNG exchange through
`qwi_encode` / `qwi_open_bytes` is a flattened raster and carries no instances
or sharing.

The wire formats are prototypes, not frozen standards. The dialect's C
registration lives in the optional Image target `Quirewise::ImageIr`
(`include/quirewise/image/image_ir.h`, `qwir_image_register_dialect`); IR
itself contains no image-format knowledge.

## Dialect (contract section 2)

Namespace `org.quirewise.image`, version `1`, host module `image`.

| Type name | Kind | Required properties (IR type) |
|---|---|---|
| `Canvas` | OBJECT | `width` (Pixels), `height` (Pixels) |
| `Rgba8Image` | RESOURCE | `width` (Pixels), `height` (Pixels), `rgba` (Bytes) |
| `Placement` | OBJECT | `canvas` (ObjectRef Canvas), `image` (ObjectRef Rgba8Image), `x` (Pixels), `y` (Pixels), `order` (Int) |

All properties are required (`QWIR_PROPERTY_REQUIRED`). There are no relations,
operations or extra properties in version 1. `qwir_image_register_dialect()`
defines the three types in order on the caller's `QwirContext` and returns their
type ids (or clears the output and returns the IR status); registering twice on
the same context yields `QWIR_E_DUPLICATE`. See the header for the full
semantics; the rules enforced by this SDK's `qwi_open_ir` are below.

## Document → project mapping

The document must contain exactly **one** `Canvas`, one `Rgba8Image` per
distinct resource object, and one `Placement` per instance. Objects are
supported in any module, but `qwi_save_ir` always emits module `image`;
object ids are the symbols (a `Canvas` without a symbol gets a generated unique
id, as do anonymous resources/instances: `canvas`, `resource-N`, `instance-N`).

| Document object | Project meaning |
|---|---|
| `Canvas` symbol | canvas id (not exposed by the Dart API; round-tripped by save) |
| `Canvas.width/height` | canvas pixel dimensions; origin top-left, x right, y down |
| `Rgba8Image` symbol | resource id (`Instance.resource`; equality means shared object) |
| `Rgba8Image.width/height` | resource pixel dimensions |
| `Rgba8Image.rgba` | tight top-down straight RGBA8 payload, exactly `width*height*4` bytes; inline `hex "..."` or a block reference `$name[offset,length]` both accepted |
| `Placement` symbol | instance id (`Instance.id`) |
| `Placement.canvas` | must be an ObjectRef to this project's single Canvas |
| `Placement.image` | must be an ObjectRef to an `Rgba8Image` in this project |
| `Placement.x`, `Placement.y` | non-negative integer canvas offset of the source top-left |
| `Placement.order` | signed 64-bit paint order; unique; instances are listed/rendered in ascending order |

Instance `order` is preserved. `qwi_save_ir` writes Placements in ascending
`order`, so reopening yields the same ordering, ids, resource bindings and
coordinates. `qwi_duplicate` gives a new instance `order = current max + 1`.

## Semantic rules enforced on open and on save

The IR layer validates structural rules (registered types, required
properties, value kinds, object-reference target types, dangling references,
duplicate symbols within a module, limit on identifier length, document
syntax, header version, required capabilities). The SDK then enforces the
dialect semantics; violations are `QWI_E_CORRUPT` (category `malformed`) unless
noted, and no project handle is published:

| Rule | Detail token |
|---|---|
| Exactly one Canvas object | `ir.canvas.count` |
| Canvas `width`/`height` are Pixels values that are finite, integral, strictly positive and in the signed-32-bit range | `ir.canvas.property` |
| Rgba8Image `width`/`height` likewise | `ir.resource.property` |
| Rgba8Image `rgba` is a Bytes value or a block reference; block range must lie inside the block | `ir.resource.property` |
| `rgba` byte length is exactly `width * height * 4` | `ir.rgba.length` |
| Placement `canvas` is an ObjectRef Canvas denoting the project's Canvas object | `ir.placement.reference` / `ir.placement.property` |
| Placement `image` is an ObjectRef Rgba8Image denoting an Rgba8Image object of this project | `ir.placement.reference` / `ir.placement.property` |
| Placement `x`/`y` are Pixels values that are finite, integral, non-negative and in the signed-32-bit range (fractions are rejected, never rounded) | `ir.placement.property` |
| Placement lies fully inside the Canvas: `x + image.width <= canvas.width` and `y + image.height <= canvas.height`; no clipping or shifting | `ir.placement.out_of_bounds` |
| Placement `order` is a unique Int; ties are rejected | `ir.order.duplicate` |
| All object symbols are unique project-wide (across modules) and at most 255 bytes | `ir.symbol.duplicate` / `ir.symbol.too_long` |
| Objects whose type is not one of the three dialect types | `ir.object.unknown` (`QWI_E_UNSUPPORTED`, category `missing_dialect`) |
| Configured limits: Canvas/resource dimensions > `max_dimension` or pixels > `max_pixels`; placement or resource count > `max_instances`; too many objects | `QWI_E_LIMIT` (`limit.dimension`, `limit.pixels`, `limit.instance_count`) |
| Unknown/foreign custom types (e.g. PDF dialect types), unregistered relations | `QWI_E_UNSUPPORTED`, category `missing_dialect`, `ir.unknown_type` |
| Wrong QWIR header version / unknown required capability | `QWI_E_UNSUPPORTED` (`ir.version`) |
| Syntax errors, wrong value kinds, missing required properties, truncated binary, corrupt framing | `QWI_E_CORRUPT` (`ir.corrupt` / `ir.validate`) |
| Input larger than `max_encoded_bytes` | `QWI_E_LIMIT` (`input.too_large`) |
| Empty input | `QWI_E_CORRUPT` (`input.empty`) |

The IR diagnostic message (including line/column for text or offset for
binary) is included in the SDK error message where available.

## Sharing, identity and ids

* Sharing is object identity: two `Placement` objects that reference the same
  `Rgba8Image` object share its resource. One `Rgba8Image` object is encoded
  once — one object and one payload block — regardless of how many placements
  reference it.
* `qwi_save_ir` emits one `Rgba8Image` per distinct **resource object** (by
  pointer identity in the snapshot), in order of first use, using its resource
  id as symbol. Two distinct resource objects with identical bytes remain two
  objects; `qwi_apply` always creates a new resource object, so a grayscale
  result that happens to equal an existing resource is still distinct.
* Ids are project-local strings and survive round trips. Ids are unique across
  canvas, resources and instances so IR symbols never collide on save.
* Numeric IR object ids/handles are never compared across processes or
  encodings; instance/resource ids and object-reference sharing are the
  semantic identity.

## Saving rules

* Self-contained: the payload bytes are embedded in the document (one block
  per resource object, referenced as `$b<id>[0,length]`). No path, filename,
  URL, include, external reference, native code or source-file dependency is
  written or read. Text contains no `/`, `\`, `http`, `file:`, `import` or
  `.png` references; the block carries lowercase hex of the RGBA bytes. A
  document can be moved, stored alone and reopened after any source image or
  project file is deleted.
* Current state only: `qwi_save_ir` saves the snapshot's current state
  (including edits such as grayscale results). Undo history is not serialized;
  reopening starts with an empty undo history. Stale original payloads are not
  written for rebound instances.
* Deterministic: for a given snapshot, both encodings are deterministic;
  reopening a saved snapshot and saving it again yields **byte-identical**
  output for both QWIR text and QWB binary (ids, order, block ids and object
  order are stable). The C and Dart suites assert this after edits and after
  further duplicate/grayscale edits following reopen.
* Preserved across save → open → save: instance ids, resource ids, sharing
  (which instances share one object), distinct bindings, coordinates, paint
  order, canvas size and every RGBA byte. Reopened projects can be edited
  further with `duplicate`/`apply`/`undo` and saved again.
* Output is checked against `max_encoded_bytes`; exceeding it returns
  `QWI_E_LIMIT` (`limit.encoded_bytes`) and publishes no buffer. QWIR text is
  hex-encoded (about 2× raw payload plus overhead), QWB is about payload size
  plus graph overhead; a maximal default-limits image may need a larger
  `max_encoded_bytes` for text output.
* On any failure, `*out_buffer` is NULL.

## Host fixture (contract section 2)

Module `image`; symbols `canvas`, `source`, `first`, `second`. Canvas 32×16 px;
one `Rgba8Image` `source` 16×16 opaque red RGBA8; two `Placement`s both
referencing `@source`: `first` at (0,0,order 0), `second` at (16,0,order 1).

`tests/fixtures/host-32x16.qwir` is a hand-written QWIR text document with this
graph; `tests/fixtures/host-32x16.qwb` is its QWB conversion produced by
`tests/tools/make_host_qwb.c` (public ImageIr + IR codecs only). The SDK
reproduces the same graph from `qwi_from_rgba(16×16 red)` + `qwi_duplicate
("first", 16, 0)`; the C and Dart tests compare instance ids/resources/order,
32×16 render bytes and the saved text's structure against the host fixture.
The reopen of the hand-written fixture is covered for both text and binary.

A minimal text document (the canonical writer output for the SDK-created
fixture is equivalent; block ids start at 1):

```
qwir 0.1;
block $b1 : bytes = hex "ff0000ff...";   // 16*16*4 bytes, one block per resource object
module image {
  export @canvas, @source, @first, @second;
  @canvas : org.quirewise.image:Canvas@1 { width = 32px; height = 16px; }
  @source : org.quirewise.image:Rgba8Image@1 {
    width = 16px; height = 16px; rgba = $b1[0,1024];
  }
  @first : org.quirewise.image:Placement@1 {
    canvas = @canvas; image = @source; x = 0px; y = 0px; order = 0;
  }
  @second : org.quirewise.image:Placement@1 {
    canvas = @canvas; image = @source; x = 16px; y = 0px; order = 1;
  }
}
```

(`export` is accepted but not required for a self-contained document; the
writer emits it for every object.)

## Limits on open

* Input bytes > `max_encoded_bytes` → `QWI_E_LIMIT` (`input.too_large`).
* Object count > `2 * max_instances + 16`, resources > `max_instances`, or
  placements > `max_instances` → `QWI_E_LIMIT` (`limit.instance_count`).
* Canvas/resource dimension or pixel limits as above; these are checked during
  parsing before allocating payload copies.
* Text identifiers/names are limited by the IR prototype (255 bytes for
  symbols/modules; the SDK id arrays are `QWI_ID_MAX = 256` including NUL).

## M3 transforms, provenance and diagnostics (no wire-format change)

The M3 slice (product 0.2.0) does **not** change QWIR text, QWB binary, the
`org.quirewise.image` v1 types or this dialect. `qwi_crop`, `qwi_rotate` and
`qwi_scale` produce ordinary new project states (instances bound to resources
with the rules in [CAPABILITIES.md](CAPABILITIES.md)/[API.md](API.md)); their
derived resource ids (e.g. `<old>-crop-<left>-<top>-<w>-<h>`) are ordinary
dialect identifiers and follow the same symbol rules. Saving after any
transform writes one `Canvas`, one `Rgba8Image` per distinct resource object,
one `Placement` per instance, preserving ids, sharing, distinct bindings,
orders, coordinates and pixels; reopening and deterministically re-saving is
byte-identical. Cropping to zero placements (or to a region with no covered
pixels) is a valid self-contained project with an empty placement list and
round-trips through both encodings.

Provenance and loss/metadata/orientation/opacity facts are runtime
diagnostics, **not** serialised IR properties: an opened project always
reports `source_format = QWI_SOURCE_IR_TEXT` or `QWI_SOURCE_IR_BINARY`, with
no lossy-source flag, no EXIF orientation and no metadata-discarded flag.
Opened pixels (and all transforms) remain straight RGBA8; `qwi_snapshot_diagnostics`
computes current-canvas opacity from the rendered alpha coverage.
