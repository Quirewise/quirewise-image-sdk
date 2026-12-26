# Read-only image previews

These additions to native ABI 1 are available on builds advertising
`preview.indexed`, `preview.rows` and `render.region`. An editing project
continues to accept only its documented input formats. A preview cannot
save, edit or certify the precision of the source.

## Select a frame, page or layer

With an open Dart `QuirewiseImage` runtime and the bytes of a two-frame APNG,
read the second displayed frame and a patch from the same frame.

```dart
final preview = await runtime.openPreview(bytes, cacheBytes: 8 * 1024 * 1024);
try {
  final frame = await preview.read(1);
  final patch = await preview.read(1, region: (x: 0, y: 0, width: 1, height: 1));
  final timing = await preview.timing(1);
  print((frame.width, patch.rgba, timing.delayMs, timing.loops));
} finally {
  await preview.close();
}
```

Indexes start at zero. GIF, APNG and animated WebP use display order,
TIFF uses page order, and layered PSD uses the composite at zero followed
by its layers. Check `preview.count` before reading. Timing is available
for animated inputs. Missing loop metadata is distinct from an infinite
loop (zero). The decoder composes frames according to the source disposal
rules. Previews expose displayed pixels and timing, without a disposal
editing API. Some decoders flatten transparency or normalize precision.
RGB and gray expand to opaque RGBA. RGBA retains the Image decoder's
alpha convention, including any associated-alpha output.

The native equivalents are `qwi_preview_open`, `qwi_preview_read`,
`qwi_preview_timing` and `qwi_preview_release`. Release every successful
output with `qwi_buffer_release`. A zero rectangle in the native preview
call selects the full image. All explicit regions are nonempty, top-left
pixel rectangles that must fit without clipping. Use `qwi_render_region`
or `snapshot.renderRegion` to redraw a project rectangle. The renderer
copies only intersecting placement spans in paint order.

## Reading and memory

Opening an encoded preview copies the source once and counts entries.
A miss requests a complete selected raster from Image. Animation may
require earlier frames. A hit performs only the requested output copy.
Raw RGBA8 callers can use `qwi_preview_open_rows` with a synchronous
positional callback. Each selected row requests exactly the covered bytes.
Keep this source immutable and alive through release. A short read fails
the operation. No partial output is published.

The LRU holds up to 16 decoded images within the per-handle byte limit.
A zero limit disables retention. Lowering the limit evicts immediately.
An oversized image can be read once without admission. Context input and
geometry limits still apply. Use `qwi_preview_stats` with the size of
`QwiPreviewStats` for payload accounting. Read bytes measure source
ingress. Decode bytes count returned codec rasters. Copy bytes count
successful RGBA outputs. These exclude internal codec scratch and scans,
handle metadata, and Dart copies. The retention budget is separate from
process peak memory and temporary allocations.

## Worker lifetime and cancellation

In C, call `qwi_preview_share` before starting workers, once per independent
target context. The new preview retains immutable source bytes and warmed
frames. Further cache misses, eviction, counters and cancellation are
independent. Row callbacks cannot be shared this way. A shared payload
lives until its final reference closes. Releasing the source context leaves
the worker contexts valid.

Use one thread per context. Only `qwi_preview_cancel` may race a read.
Keep the handle live until both calls finish. Cancellation is polled at
codec boundaries and between output rows. Reset it with
`qwi_preview_reset_cancel` before the next read. Cancellation returns
`QWI_E_CANCELLED` and no output. Dart calls run on the calling isolate
and cannot interrupt a running native operation from that isolate.
