# Owned raster delivery (additive ABI 1 symbols)

`qwi_owned.h` (included at the end of `qwi_browse.h`) adds three optional exported symbols (ABI major still 1):

- `QwiOwnedRaster` — opaque, caller-owned RGBA8 raster;
- `QWI_API QwiStatus qwi_job_result_owned(QwiJob *job, QwiOwnedRaster **out_raster, QwiViewResult *out_result)`;
- `QWI_API const uint8_t *qwi_raster_data(const QwiOwnedRaster *raster, size_t *out_size)`;
- `QWI_API void qwi_raster_release(QwiOwnedRaster *raster)`.

## Semantics

- `qwi_job_result_owned` is the zero-copy alternative to `qwi_job_result`. On
  success it transfers the job's existing result pixels to the returned
  `QwiOwnedRaster` instead of copying them into a new `QwiBuffer`.  Stale,
  cancelled, failed, not-ready and argument outcomes match `qwi_job_result`
  (`*out_raster = NULL`, `out_result` cleared).
- Taking the owned raster marks the job result as taken: a later
  `qwi_job_result` or `qwi_job_result_owned` on the same job returns
  `QWI_E_STATE` detail `job.result_taken`.  Conversely, once a legacy
  `qwi_job_result` has succeeded on a job, `qwi_job_result_owned` returns the
  same `QWI_E_STATE` / `job.result_taken`; the legacy call remains repeatable
  and returns a fresh copy every time.
- `qwi_raster_data` returns the borrowed pixel pointer and byte size; valid
  until `qwi_raster_release`.
- `qwi_raster_release` releases the raster exactly once (`NULL` is a no-op).
  It does not depend on the context/session/thread; the raster can be read and
  released after the context is closed.  Releasing the same raster twice is a
  caller error (undefined).
- Ownership of delivered pixels leaves the native session output accounting
  when the owned result is taken.  The process memory gate is unchanged: the
  pixels still count in the process RSS while the caller holds them.
- `QWI_ABI_VERSION` stays 1 and the capability table stays 52 entries; the new
  symbols are detected by lazy symbol lookup once the library passes the
  required ABI/browse gates. New Dart plus an older native library keep working
  only when that library exports the complete required ABI 1 set (including
  `qwi_rotate_angle` and `qwi_rotate_angle_params_init`); owned mode then
  reports unsupported. The published 0.4.0 library lacks those two required
  exports and is rejected by the 0.5.0 loader as incomplete. Old Dart + new
  native libraries are unaffected.

## Dart

- `OwnedImageViewResult` (exported from `package:quirewise_image`) wraps a
  native raster: `rgba` is a zero-copy `Uint8List` view over native memory,
  `dispose()` is idempotent, and a `Finalizer` on the view releases the raster
  as a fallback.  After `dispose()` the `rgba` getter throws `StateError`
  (metadata getters stay readable, `rasterAddress` becomes 0); the wrapper
  keeps the view strongly referenced and the Finalizer is attached to that
  view, so neither can be collected while the wrapper is reachable.
  Metadata (`width`, `height`, `frame`, `flags`,
  `generation`, `decodedBytes`, `workingBytes`, `outputBytes`, `cacheBytes`,
  `fromCache`) matches `ImageViewResult`.
- `BrowseView.submitOwned(request, {prefetch})` returns a `BrowseOwnedJob`
  whose `result` future completes with `OwnedImageViewResult`.  The worker
  isolate sends only the native raster address, data address, size and
  metadata to the main isolate — pixels are never copied through the Dart
  heap.  Stale/superseded/closed/discarded results are released exactly once;
  `session.close()` fails pending owned jobs with `ImageFailure.cancelled`
  just like the legacy path. With an older native library that exports the
  complete required ABI 1 set but lacks the three owned symbols, `submitOwned`
  fails with `ImageFailure.unsupported` detail `view.result.owned_unavailable`
  while the legacy path keeps working. The published 0.4.0 native library is
  rejected earlier at load because it lacks the two required `rotate_angle`
  exports.
- Tests: `bindings/dart/test/owned_view_test.dart` (pixels/dart-copy
  counters, idempotent dispose and disposed access, stale, release after
  session close, close with pending owned jobs, Finalizer fallback) and
  `owned_legacy_library_test.dart` (runs when `QWI_LEGACY_LIBRARY` names a
  pre-owned shared library containing the complete required ABI 1 symbol set).
- The legacy `submit` / `BrowseJob.result` / `ImageViewResult` path is
  unchanged (Dart-owned copies, same counters).
