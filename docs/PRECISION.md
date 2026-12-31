# Precision, metadata and APNG write (C11)

`qwi_precision.h` adds a native 16-bit raster, a lossless 16-bit edit session,
an explicit down-conversion report for the legacy 8-bit decode, PNG
metadata/colour read-remove-embed and APNG writing.  The existing 8-bit
editing/browse/encode surface in `qwi.h` and `qwi_browse.h` is unchanged.

## 16-bit raster

- `qwi_pixels16_probe(data, size)` returns 1 for a 16-bit PNG (signature and
  IHDR bit depth 16), 0 otherwise.
- `qwi_pixels16_decode(context, data, size, &pixels)` decodes a 16-bit PNG at
  native precision into host-endian `uint16_t` samples
  (`QWI_PIXELS16_GRAY16`, `GRAY_ALPHA32`, `RGB48`, `RGBA64`).  A non-16-bit or
  non-PNG input returns `QWI_E_UNSUPPORTED`; malformed data returns
  `QWI_E_CORRUPT`.  Context `max_dimension`/`max_pixels` limits apply.  The
  output is released with `qwi_pixels16_release`.
- `qwi_pixels16_encode(context, &pixels, &buffer)` returns a
  `QWI_BUFFER_PNG` buffer holding a native 16-bit PNG.  The encoded size is
  checked against `max_encoded_bytes`.

## Lossless 16-bit edit session

`qwi_pixels16_edit_create(context, png, size, &edit)` decodes a 16-bit PNG and
retains the original encoded bytes.  `_rotate(quarter_turns)` and
`_crop(x, y, width, height)` commit a new snapshot (new `current_id`);
`_undo` restores the previous state and `_encode` returns the current state as
a 16-bit PNG (`QWI_BUFFER_PNG`).  `_info` reports the current size, format,
snapshot count, `current_id`, `can_undo` and `has_original`;
`_original_png` returns the unchanged original encoded bytes.  Operations are
lossless permutations/crops only (no 16-bit resampling or colour transform);
a failed edit leaves the session unchanged.

## Legacy down-conversion report

`qwi_decode_loss(context, data, size, &rgba_buffer, &loss)` runs the legacy
8-bit decode and returns the raster as a `QWI_BUFFER_RGBA8` buffer.  `loss`
reports `source_width`, `source_height`, `source_bit_depth`,
`source_color_type`, `downconverted_16_to_8` (a 16-bit PNG was rounded to 8
bits) and `metadata_not_exposed`.  The old 8-bit entry points keep their
behaviour; this call makes the loss explicit.

## Metadata and colour

- `qwi_metadata_open(context, data, size, &meta)` validates the PNG skeleton
  and known ancillary chunks (malformed known chunks return `QWI_E_CORRUPT`;
  an invalid `iCCP` CRC, wrong compression method, bad declared size or
  missing `acsp`, zero `gAMA`, out-of-range `sBIT`, duplicate single-occurrence
  chunks, colour chunks after `PLTE`/`IDAT`, `mDCV` without `cICP`, malformed
  text keywords and an `eXIf` without TIFF header are diagnosed).
- `qwi_metadata_info` reports width/height, present mask, bit depth, colour
  type, `gAMA`, flags for `gAMA`/`cHRM`/`sRGB`/`cICP`/`sBIT`/`iCCP`/`mDCV`/
  `cLLI`, ICC profile size and name.  `qwi_metadata_icc_profile` returns the
  inflated ICC profile as a `QWI_BUFFER_ICC` buffer.
- `qwi_metadata_remove(meta, remove_mask, allow_loss_mask, &removed)` removes
  chunks whose kind bit is in both masks.  Without the matching
  `allow_loss_mask` bit the call returns `QWI_E_INVALID_ARGUMENT` and the
  handle is unchanged.  Kind bits are built with
  `QWI_METADATA_BIT(QWI_METADATA_ICCP)` etc. (values equal to the Image
  metadata kinds).
- `qwi_metadata_embed(context, png, png_size, meta, flags, &buffer)` inserts
  the retained chunks into a metadata-free PNG of compatible colour type and
  bit depth without changing pixel bytes.  Unsafe-to-copy chunks (uppercase
  fourth type byte) require `QWI_METADATA_EMBED_COPY_UNSAFE_CHUNKS`; without
  the flag the call fails with `QWI_E_INVALID_ARGUMENT`.  Incompatible
  chunks (for example an RGB `sBIT` for an RGBA target, or a chunk already
  present in the target) must be removed first with explicit loss
  authorization.
- `qwi_metadata_release(meta)` releases the handle.

No colour transform is applied: ICC application, gamma correction and HDR
tone mapping are not performed; the chunks are read, preserved, removed with
authorization or embedded.

## APNG write

`qwi_apng_encode(context, &spec, &buffer)` encodes an APNG
(`QWI_BUFFER_PNG`) from `QwiApngSpec`: canvas size, `color_type` 0/2/4/6,
`bit_depth` 8 or 16, `loop_count`, `default_image_in_animation`, frames
(`QwiApngFrame`: geometry, delay numerator/denominator, dispose/blend
operation, samples), optional `tRNS` for gray/RGB and optional
`max_fdat_payload`.  With `default_image_in_animation = 1`, `frames[0]`
supplies the IDAT image and is animation frame 0; with 0, `default_samples`
supplies IDAT and every frame is an fdAT frame.  Samples are tight row-major
bytes (bit depth 8) or host-endian `uint16_t` values (bit depth 16).  APNG
rules (acTL/fcTL/fdAT sequencing and splitting, CRC, deterministic output)
stay in `quirewise-png`.

## Limits and gaps

- 16-bit editing is lossless rotate/crop/undo only; 16-bit resampling,
  filtering and colour transforms are not implemented (Image/Pixel/ImgProc
  capability gap).
- Metadata applies to PNG only; no colour management is applied.
- APNG write covers colour types 0/2/4/6 at bit depth 8/16, one IDAT for the
  default image and one fdAT per frame (or split by `max_fdat_payload`);
  palette/Adam7/filter/ancillary APNG output is not part of this writer.
- The SDK tests are `tests/native/qwi_precision_test.c` (C11, public header
  only); the same fixtures are used by the Dart binding test.
