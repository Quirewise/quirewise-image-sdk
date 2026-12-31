# Upgrading the Quirewise Image SDK from 0.4.0 to 0.5.0

This page is the upgrade and rollback guide for the 0.5.0 release. Keep the
native library and Dart binding on the same release.

## Versions and downloads

| Item | 0.4.0 (previous) | 0.5.0 (this release) |
|---|---|---|
| Source Git ref | `v0.4.0` | `v0.5.0` |
| Windows x64 package | [quirewise-image-sdk-0.4.0-windows-x64.zip](https://github.com/Quirewise/quirewise-image-sdk/releases/download/v0.4.0/quirewise-image-sdk-0.4.0-windows-x64.zip) | [quirewise-image-sdk-0.5.0-windows-x64.zip](https://github.com/Quirewise/quirewise-image-sdk/releases/download/v0.5.0/quirewise-image-sdk-0.5.0-windows-x64.zip) |
| Linux x64 package | [quirewise-image-sdk-0.4.0-linux-x64.tar.gz](https://github.com/Quirewise/quirewise-image-sdk/releases/download/v0.4.0/quirewise-image-sdk-0.4.0-linux-x64.tar.gz) | [quirewise-image-sdk-0.5.0-linux-x64.tar.gz](https://github.com/Quirewise/quirewise-image-sdk/releases/download/v0.5.0/quirewise-image-sdk-0.5.0-linux-x64.tar.gz) |
| Checksums and ABI | `SHA256SUMS`, `image-sdk-abi.json` | `SHA256SUMS`, `image-sdk-abi.json` |
| Dart package `quirewise_image` | `0.4.0` | `0.5.0` |

Use the [0.5.0 release page](https://github.com/Quirewise/quirewise-image-sdk/releases/tag/v0.5.0)
and compare every downloaded file with `SHA256SUMS`. The Windows package is
MinGW-w64 GCC x64; the Linux package is GCC x64 (Ubuntu). Dart 3.11.x is
required for the binding. MSVC, clang, 32-bit and macOS builds are not part of
this release, and the binaries are not code-signed.

## ABI and compatibility

- ABI major **1** is unchanged. Both releases expose the same 52 capability
  IDs; 0.5.0 exposes **116** exported `qwi_*` symbols.
- Existing 0.4.0 C calls keep their signatures and semantics. Calls made
  through the installed 0.4.0 headers/import library can use the 0.5.0 shared
  library after the normal ABI/layout check.
- 0.5.0 adds native 16-bit raster and edit APIs (`qwi_pixels16_*`,
  `qwi_pixels16_edit_*`, `qwi_decode_loss`), PNG metadata/colour access
  (`qwi_metadata_*`), APNG write (`qwi_apng_encode`), arbitrary-angle rotation
  (`qwi_rotate_angle*`), Image-owned project state behind the existing
  handles, and zero-copy owned job results (`qwi_job_result_owned`,
  `qwi_raster_data`, `qwi_raster_release`).
- New symbols are optional additions. A 0.5.0 C caller uses `qwi_abi_check`
  first; a Dart caller uses the 0.5.0 binding loader. There is no fallback
  library and no alternate ABI.
- The published 0.4.0 native library predates the export-list correction that
  added `qwi_rotate_angle` and `qwi_rotate_angle_params_init`. The 0.5.0 Dart
  loader eagerly resolves every required ABI 1 symbol, so that binary is
  rejected as incomplete (`ImageFailure.incompatibleLibrary`) rather than
  partially loaded. Keep the 0.4.0 binding with the 0.4.0 native library, or
  upgrade both to 0.5.0. A pre-owned library that exports the complete required
  ABI 1 set and lacks only the owned symbols keeps the legacy copy path and
  makes `submitOwned` fail with `ImageFailure.unsupported` /
  `view.result.owned_unavailable`.

## Initialization and minimal calls

C: resolve the explicit library path, run `qwi_abi_check`, then use the
existing context/project calls. A 0.5.0 owned result can be consumed as
follows:

```c
QwiViewResult result;
QwiOwnedRaster *owned = NULL;
QwiStatus st = qwi_job_result_owned(job, &owned, &result);
if (st == QWI_OK) {
    size_t bytes = 0;
    const uint8_t *pixels = qwi_raster_data(owned, &bytes);
    /* pixels is borrowed until qwi_raster_release(owned). */
    qwi_raster_release(owned);
}
```

Dart: load the explicit shared library with
`QuirewiseImageRuntime.load(libraryPath: ...)`, then call the new runtime
methods. The owned path is:

```dart
final job = view.submitOwned(request);
final owned = await job.result;       // OwnedImageViewResult
try {
  final rgba = owned.rgba;            // zero-copy Uint8List view
  // use rgba before dispose
} finally {
  owned.dispose();                    // idempotent
}
```

`qwi_abi_check()` remains the first C gate; the Dart loader performs the
identity, ABI, symbol and layout checks before creating a runtime.

## Lifecycle and errors

- Release each `QwiOwnedRaster` exactly once with `qwi_raster_release`.
  `NULL` is a no-op; releasing twice is undefined. The raster may be released
  after the context is closed. Do not use `qwi_raster_data` after release.
- On a job, `qwi_job_result_owned` and the legacy `qwi_job_result` are
  mutually exclusive for delivery. After either takes/copies a result, the
  other returns `QWI_E_STATE` with detail `job.result_taken` (the legacy call
  itself remains repeatable). Owned pixels leave session output accounting
  when taken, but still count toward process memory while the caller holds
  them.
- In Dart, `OwnedImageViewResult.dispose()` is idempotent and a `Finalizer`
  provides a fallback. After disposal `rgba` throws `StateError`; metadata
  getters remain readable. `session.close()` fails pending owned jobs as
  cancelled, and stale/cancelled/failed results are released.
- 16-bit decode/encode and edit are lossless only for the documented surface;
  unsupported input returns the public status (for example
  `QWI_E_UNSUPPORTED` or `QWI_E_CORRUPT`) and does not silently downgrade.
  Metadata API misuse (for example removing without the matching authorization
  bit) returns `QWI_E_INVALID_ARGUMENT` and leaves the handle unchanged.

## Limits and unverified items

- 16-bit editing is lossless rotate/crop/undo only; resampling, filtering and
  colour transforms for 16-bit data are not implemented. Metadata and colour
  APIs operate on PNG and do not apply ICC or gamma transforms.
- The APNG writer covers colour types 0/2/4/6 at bit depth 8/16, with the
  documented single default IDAT and per-frame fdAT form; it is not a general
  palette/Adam7/filter/ancillary writer.
- The existing 0.4.0 limits remain: read-only browsing where documented,
  full-frame fallbacks for some layouts, no ICC/gamma conversion, 8-bit
  output for the existing editing path, and the format-specific limits in
  [CAPABILITIES.md](CAPABILITIES.md), [PRECISION.md](PRECISION.md) and
  [OWNED_RASTER.md](OWNED_RASTER.md).
- MSVC, clang, sanitizer, 32-bit and macOS builds, and the full historical
  A1-A3 matrices, are not part of this release verification. See
  [VERIFICATION.md](VERIFICATION.md) for the commands, platforms and results.

## Rollback

Keep the previous pair (`v0.4.0` source, 0.4.0 native library and 0.4.0 Dart
package) available. If a 0.5.0 regression affects an existing 0.4.0 workflow,
pin the application and its packages back to `v0.4.0` together; do not mix an
old binding with a new native library or replace release assets in place.
New 0.5.0 outputs that use 16-bit PNG, extended APNG or the owned path are not
understood by 0.4.0; retain the 0.5.0 kit and source to reprocess or reopen
those artifacts. Report the failing case with the library SHA-256, the
`QwiErrorInfo` status/detail and a minimal input so a corrected 0.5.x release
can be prepared without modifying existing tags or assets.
