# ABI 1 — identity, exports, layout gate and compatibility

## Version matrix

| Thing | Version in this round | Notes |
|---|---|---|
| Product `quirewise-image-sdk` | 0.5.0 | Streaming views, precision/metadata, owned raster; 116 exports, 52 capability IDs |
| Native library `quirewise_image_sdk` | **ABI major 1** (`QWI_ABI_VERSION`) | independent of PDF SDK, Image, Pixel and IR ABIs |
| Native release version | 0.5.0 (`qwi_version_string`, `QwiAbiInfo`) | release number distinct from ABI major; M2 0.1.0, M3 0.2.0 |
| Dart package `quirewise_image` | 0.5.0, SDK `^3.11.0` | `ffi ^2.1.0`; tested with Dart 3.11.5 |
| QWIR image dialect | `org.quirewise.image` version 1 | `Canvas`, `Rgba8Image`, `Placement`; module `image` |
| QWIR text / QWB binary | prototype 0.1 / 0.1 | produced by linked Quirewise IR 0.1.0; not frozen |
| `Quirewise::Image` | 0.10.0 | must be built with `QUIREWISE_IMAGE_BUILD_IR_DIALECT=ON` |
| `Quirewise::ImageIr` | dialect v1 | optional target of the Image package; `qwir_image_register_dialect` |
| `Quirewise::Pixel` | 1.0.0, ABI 1 | direct link dependency (see THIRD-PARTY for runtime link note) |
| `Quirewise::Ir` | 0.1.0 prototype, ABI 1 | QWIR/QWB codecs; Apache-2.0 licensed |
| Browse API (`qwi_browse.h`) | `QWI_BROWSE_API_VERSION` 1 | M6-1 source/probe/frame/thumbnail, M6-2 view/estimate/budget, M6-3 async/cache/accounting/shutdown, M6-4 timeline surface; `QwiBrowseAbiCheck` gate |

The native ABI major is independent: a PDF SDK ABI, Image ABI or IR ABI change
does not by itself change `QWI_ABI_VERSION`, and vice versa.

## Identity and loading protocol (no fallback)

Library identity string: `"quirewise_image_sdk"` (`QWI_LIBRARY_ID`,
`qwi_abi_library_id()`). It is not a path or package name. A binding must:

1. Open the **explicit** file path it was given (`DynamicLibrary.open` /
   `LoadLibrary` / `dlopen`). Do not search environment variables, default
   names, system paths or another installed copy.
2. Resolve and call `qwi_abi_version()` only. If the symbol is missing the file
   is not this library; if its result is not `1` the ABI is incompatible. Stop.
3. Resolve and call `qwi_abi_library_id()`. If missing or not
   `"quirewise_image_sdk"`, it is the wrong library. Stop.
4. Eagerly resolve every required ABI 1 symbol. A missing symbol is an
   explicit error (no optional-symbol probing, no older/newer ABI path).
5. Fill `QwiAbiCheck` from the binding's own headers (identity, ABI major and
   every public structure size/alignment) and call `qwi_abi_check()`. Identity,
   ABI major and layout must all agree. Stop on any mismatch.
6. Only then create the context and call other entry points.

The Dart binding (`bindings/dart/lib/src/ffi_bindings.dart`) implements steps
1–6 in that order and additionally rejects a platform whose Dart FFI structure
sizes differ from the 64-bit layout before calling `qwi_abi_check`. There is no
catch/retry, no environment override, no default library name and no fallback
to another ABI. Loader failures are `QuirewiseLibraryLoadException` (code
`io`) for an unreadable/missing file or `QuirewiseIncompatibleLibraryException`
(code `incompatibleLibrary`) for identity/ABI/symbol/layout rejection.

`qwi_abi_check()` itself never looks at the loaded filename: a wrong library
passed by the caller is rejected by comparing the caller-expected identity and
the compiled identity (and, in the Dart loader, by the two identity probes
before the gate). The test suite covers a real non-SDK shared library, a fake
reporting ABI 99, a fake reporting ABI 1 with the wrong identity, a missing
path, a non-library text file and an empty path (argument error).

## Exported symbols (116 including preview, streaming, precision, metadata and owned-raster support)

`nm -D --defined-only libquirewise_image_sdk.so` in the tested shared build
returns exactly these symbols, all beginning with `qwi_`; no upstream `qw_*`,
`qwir_*`, `qwv_*` or private helper is exported (compiled with hidden
visibility and a linker version script; Windows uses `quirewise_image_sdk.def`
and explicit `dllexport`):

```
qwi_abi_check           qwi_abi_library_id      qwi_abi_version
qwi_apply               qwi_buffer_data         qwi_buffer_info
qwi_buffer_release      qwi_capabilities        qwi_context_create
qwi_context_release     qwi_duplicate           qwi_encode
qwi_error_category      qwi_error_category_name qwi_error_get
qwi_error_message       qwi_error_operation     qwi_from_rgba
qwi_list_instances      qwi_open_bytes          qwi_open_ir
qwi_project_release     qwi_render              qwi_save_ir
qwi_snapshot            qwi_snapshot_release    qwi_status_name
qwi_undo                qwi_version_string
```

0.2.0 (M3 slice, ABI major still 1) appends exactly five symbols:
`qwi_crop`, `qwi_rotate`, `qwi_scale`, `qwi_snapshot_diagnostics`,
`qwi_encode_diagnostics`. The version script (`native/cmake/quirewise_image_sdk.map`)
and Windows `.def` include all 34. Bindings loading 0.2.0 must eagerly resolve
them; a 0.1.0 library missing these symbols is rejected as an incomplete
required-symbol set.

Preview builds add eleven optional symbols. Use the capability table to
detect support before resolving them. The statistics call accepts an explicit
size for `QwiPreviewStats`, a sequence of ten native `uint64_t` values.

```
qwi_render_region       qwi_preview_open         qwi_preview_open_rows
qwi_preview_share       qwi_preview_read         qwi_preview_timing
qwi_preview_stats       qwi_preview_set_budget   qwi_preview_cancel
qwi_preview_reset_cancel qwi_preview_release
```

M6-1 (browse slice, ABI major still 1) appends ten optional symbols (55
total). Resolve them only after the relevant capability id (`probe.info`,
`probe.locatable`, `thumbnail`, `orientation.apply`, `format.capabilities`)
is advertised and `qwi_browse_abi_check()` has passed; `qwi_abi_check()` still
comes first. All 45 earlier exports are unchanged.

```
qwi_browse_abi_check    qwi_format_capabilities  qwi_probe_bytes
qwi_source_frame_info   qwi_source_info          qwi_source_open_bytes
qwi_source_open_readat  qwi_source_release       qwi_source_share
qwi_source_thumbnail
```

The browse additions declare `QWI_BROWSE_API_VERSION 1` and a new
`quirewise/image_sdk/qwi_browse.h` (included at the end of `qwi.h`).
M6-2 (view slice, ABI major still 1) appends five optional symbols (60 total):

```
qwi_context_set_budget  qwi_view_create  qwi_view_estimate
qwi_view_release        qwi_view_render
```

Resolve them only when the `view` capability is advertised (plus
`view.scale`, `view.estimate`, `view.orientation`, `budget.set` for those
features). The M6-1 `QwiBrowseAbiCheck`/`QwiBrowseLayout` gate is unchanged;
the M6-2 structures (`QwiViewOptions`, `QwiViewRequest`, `QwiViewResult`,
`QwiViewCost`, `QwiBudget`) are validated by their own `struct_size`/`version`
on each call.

M6-3 (async executor/jobs, output cache, accounting, context shutdown; ABI
major still 1) appends nineteen optional symbols (79 total):

```
qwi_context_accounting       qwi_context_shutdown       qwi_cache_clear
qwi_cache_create             qwi_cache_invalidate_generation
qwi_cache_invalidate_source  qwi_cache_release          qwi_cache_set_budget
qwi_cache_stats              qwi_executor_create        qwi_executor_drain
qwi_executor_release         qwi_executor_set_prefetch  qwi_executor_submit
qwi_job_cancel               qwi_job_poll               qwi_job_release
qwi_job_result               qwi_job_wait
```

Resolve them only when the matching capability is advertised (`executor`,
`job.cancel`, `job.generation`, `prefetch`, `cache`, `accounting`,
`context.shutdown`).  The M6-3 structures (`QwiExecutorOptions`,
`QwiCacheOptions`, `QwiCacheStats`, `QwiAccounting`) and the 40-byte
`QwiViewOptions` are validated by their own `struct_size`/`version` on each
call; a 36-byte M6-2 `QwiViewOptions` is still accepted as legacy (cache NULL,
revision 0).

M6-4 (animation timeline; ABI major still 1) appends six optional symbols (85
total):

```
qwi_timeline_create  qwi_timeline_frame  qwi_timeline_info
qwi_timeline_release qwi_timeline_seek_index qwi_timeline_at
```

Resolve them only when the `timeline` capability (the 40th, appended) is
advertised.  The M6-4 structures (`QwiTimelineInfo`, `QwiTimelineFrame`,
`QwiTimelinePosition`) are validated by their own `struct_size`/`version` on
each call; `QwiTimeline` is opaque.  The Linux map file places all 85 global
symbols in the `global:` section.

`native/cmake/quirewise_image_sdk.map` (Linux link options) and
`native/cmake/quirewise_image_sdk.def` (Windows `LIBRARY
quirewise_image_sdk`) are the export lists. Keeping them in sync with the
header is checked during verification by comparing the `nm -D` output with the
expected `qwi_*` set.

## Artifacts and install layout

| Build | Library file | Notes |
|---|---|---|
| static (`-DQUIREWISE_IMAGE_SDK_BUILD_SHARED=OFF`, default) | `lib/libquirewise_image_sdk.a` (Linux); `lib/libquirewise_image_sdk.a` (MinGW) | default build; consumers resolve Quirewise dependencies through their CMake targets |
| shared (`-DQUIREWISE_IMAGE_SDK_BUILD_SHARED=ON`) | Linux: `lib/libquirewise_image_sdk.so` → `.so.1` → `.so.0.5.0`; Windows x64 (MinGW gcc 15.2): `quirewise_image_sdk.dll` + import library | `SOVERSION 1`, `VERSION 0.5.0`; `DT_RPATH` includes `$ORIGIN` and dependency library directories |

Install prefix layout (both variants):

```
include/quirewise/image_sdk/qwi.h
lib/libquirewise_image_sdk.{a|so*}            (+ Windows DLL/import lib when shared)
lib/cmake/QuirewiseImageSdk/QuirewiseImageSdkConfig.cmake
lib/cmake/QuirewiseImageSdk/QuirewiseImageSdkConfigVersion.cmake
lib/cmake/QuirewiseImageSdk/QuirewiseImageSdkTargets*.cmake
share/doc/QuirewiseImageSdk/{README.md,CHANGELOG.md,LICENSE,NOTICE,docs/...}
```

Consumer usage: `find_package(QuirewiseImageSdk CONFIG REQUIRED)` then link
`Quirewise::ImageSdk`. For a static SDK the generated config calls
`find_dependency(QuirewiseImage)`, `find_dependency(QuirewisePixel)` and
`find_dependency(QuirewiseIr)`, so the dependency prefixes must be on
`CMAKE_PREFIX_PATH` (or their `*_DIR` variables set) when consuming a static
install; a shared install needs no dependency lookup at consumer configure
time. The target name `Quirewise::ImageSdk` is exported with
`EXPORT_NAME ImageSdk`.

The shared library's link interface carries only the private dependency
resolution: `DT_NEEDED` in the tested Linux build is `libquirewise_image.so`,
`libquirewise_image_ir.so`, `libquirewise_ir.so`, `libc.so.6`,
`ld-linux-x86-64.so.2`. PNG is reached transitively through Image (no direct
`libquirewise_png.so` entry in the SDK). No PDF, PDF SDK (`qwv`) or CLI library
appears in the link line or `DT_NEEDED`.

`DT_RPATH` (not `DT_RUNPATH`) is emitted on Linux (`-Wl,--disable-new-dtags`):
the dependency directories of the installed Image/ImageIr/IR shared objects
are searched when those objects load their own dependencies, so
`dlopen`/`DynamicLibrary.open` of the installed `.so` works without the
embedding process setting `LD_LIBRARY_PATH`. (Verified with the installed
external C/C++ consumers and a ctypes `dlopen` with the environment variable
unset.) All entries use `$ORIGIN`. Configure the final SDK prefix
before building. Relocation preserves lookup when the relative layout is
unchanged. If only the SDK moves, place the matching libraries beside it or
configure the process library search path.

## Layout gate and ABI change policy

`qwi_abi_check` compares the caller's `QwiContextOptions`, `QwiAbiInfo`,
`QwiAbiCheck`, `QwiErrorInfo`, `QwiInstanceInfo`, `QwiBufferInfo` and
`QwiCapability` sizes and alignments against the library's compiled values, and
the caller's expected identity and ABI major.

`qwi_browse_abi_check` (M6-1) does the same for the browse structures
(`QwiSourceOptions`, `QwiSourceInfo`, `QwiFrameInfo`, `QwiThumbnailOptions`,
`QwiThumbnailInfo`, `QwiFormatCaps`, `QwiBrowseAbiCheck`) plus
`QWI_BROWSE_API_VERSION` and base ABI major; details `browse.layout`,
`browse.version`, `browse.base_abi`, `browse.struct_size`, `browse.reserved`.
It never replaces `qwi_abi_check`. Current 64-bit sizes/alignments
are in [API.md §8](API.md#8-structure-layout-64-bit).

For ABI 1:

* M6-1 appended `QWI_E_STALE = 15` and `QWI_E_TIMEOUT = 16` (names `stale`,
  `timeout`), new structures (`QwiSourceOptions`, `QwiSourceInfo`,
  `QwiFrameInfo`, `QwiThumbnailOptions`, `QwiThumbnailInfo`, `QwiFormatCaps`,
  `QwiBrowseAbiCheck`, `QwiBrowseLayout`) and a separate
  `qwi_browse_abi_check()` gate. The seven structures checked by
  `qwi_abi_check()` are byte-for-byte unchanged; `QWI_ABI_VERSION` stays 1.
* Existing `QwiStatus`, `QwiErrorCategory`, `QwiIrEncoding`, `QwiOperation`,
  `QwiOutputFormat`, `QwiBufferFormat` numeric values and structure fields do
  not move. New status codes / error categories may only be appended in a
  compatible revision; adding a new field or changing any public structure
  size/alignment requires a new ABI major (the layout gate then rejects the old
  binding from `qwi_abi_check` before any structure is used). 0.2.0 followed
  this rule: `QWI_E_FIDELITY = 13` and `QWI_BUFFER_JPEG = 5` were appended and
  `QwiSnapshotDiagnostics` / `QwiEncodeDiagnostics` (16 bytes, 4-byte
  alignment) were added as **new** structures; the seven structures checked
  by `qwi_abi_check` (`QwiContextOptions`, `QwiAbiInfo`, `QwiAbiCheck`,
  `QwiErrorInfo`, `QwiInstanceInfo`, `QwiBufferInfo`, `QwiCapability`) are
  byte-for-byte unchanged. The new diagnostics structures are validated by
  their `struct_size` fields and the Dart binding's Dart-side size gate, not
  by `qwi_abi_check`.
* New public symbols may be added; all public names start with `qwi_`.
* Required-symbol resolution is eager. A binding built for a newer minor
  revision cannot load an older library that lacks a newly required symbol; it
  must report the missing required symbol. The Dart binding resolves the
  original editing API eagerly. It checks the capability table before using
  preview or region functions on demand.
* ABI major is independent of product release numbers. The product version
  (0.1.x M2, 0.2.x M3 slice) and the QWIR/QWB prototype wire format versions are separate; the
  wire formats are not frozen standards (see [QWIR.md](QWIR.md)).
* Optional dialect target `Quirewise::ImageIr` is a separate library from
  `Quirewise::Image`; its exported symbol is `qwir_image_register_dialect`
  with the C signature in `include/quirewise/image/image_ir.h` (contract
  section 2). The SDK links it; IR itself remains image-format-agnostic.

## M3 symbol/status additions and dependency facts

* Appended exports: `qwi_crop`, `qwi_rotate`, `qwi_scale`,
  `qwi_snapshot_diagnostics`, `qwi_encode_diagnostics` (5; 29 + 5 = 34).
* Appended status: `QWI_E_FIDELITY = 13` (`qwi_status_name` → `"fidelity"`),
  using the pre-existing `QWI_ERROR_FIDELITY_LOSS = 9` category, which is no
  longer reserved. Appended buffer format: `QWI_BUFFER_JPEG = 5`.
* New structures: `QwiSnapshotDiagnostics` and `QwiEncodeDiagnostics` (16
  bytes each; `struct_size` set by the library). `QwiSourceFormat` and the
  `QWI_SNAPSHOT_INFO_*` / `QWI_ENCODE_INFO_*` flags are macros/enum constants
  compiled into the header; no existing enum was extended in place.
* JPEG decode/encode is implemented through `Quirewise::Image`'s public
  `quirewise/image/pixels.h` API (`qwimage_pixels_decode_ex` /
  `qwimage_pixels_encode_ex`, formats `QWIMAGE_PIXEL_RGB24`/`GRAY8`,
  `QWIMAGE_ENCODE_JPEG`). No new direct library dependency was added: Image
  carries its JPEG codec transitively (the installed Linux Image shared object
  already has `libquirewise_jpeg.so` in its `NEEDED` list). The SDK's own
  `DT_NEEDED` list is unchanged from M2: `libquirewise_image.so`,
  `libquirewise_image_ir.so`, `libquirewise_ir.so`, `libc.so.6`,
  `ld-linux-x86-64.so.2`; no `libquirewise_jpeg.so` or other codec appears
  directly in the SDK's link line.

## Error and handle ABI notes

* `QwiErrorInfo.status` is a `QwiStatus` enum (32-bit `int` in C); bindings
  read it as signed 32-bit. `category` likewise `int`. `reserved` is 0.
* Last-error strings are thread-local, owned by the library, valid until the
  next operational `qwi_*` call on the same thread (or next release); they are
  never freed by the caller. `qwi_error_get(NULL)` returns the status without
  copying. Pure name/query getters and `qwi_error_*` readers do not modify the
  record.
* Handle values are opaque pointers to library-owned nodes. They are never
  reused before `qwi_context_release`. After the context is released, all its
  handle values are invalid and using them is undefined (bindings must close
  tracked handles first; the Dart runtime does, and the C tests exercise
  context release with live handles to prove no leaks).
* Calling a release function with a handle of a different kind is a harmless
  no-op; the handle remains usable through its own kind and release function.

## 0.4.0 additions (ABI major 1)

M7 adds **6 exported symbols** to the M6 set of 85 (111 total) and 5 capability
ids (45 total).  No existing symbol, layout, status or semantic is removed or
changed.  The new surface is appended to `qwi_browse.h`:

| symbol | kind |
|---|---|
| `qwi_context_set_memory_budget` | unified session total budget (default 256 MiB, explicit tightening) |
| `qwi_context_memory_usage` | usage snapshot: totals, reserved, 6 categories live/peak, scratch status |
| `qwi_view_path` | non-allocating path/fallback/cost report for a view request |
| `qwi_source_open_path` | native positional UTF-8 file source (thread-safe reads, owned handle) |
| `qwi_source_open_file` | identical alias of `qwi_source_open_path` |
| `qwi_source_reader_stats` | handle-local reader traffic facts with optional reset |

New structures and compatibility:

| structure | sizeof | notes |
|---|---:|---|
| `QwiReaderStats` | 104 | struct_size/version/flags/reserved0, 7 x u64 counters, reserved[4] |
| `QwiMemoryBudget` | 24 | struct_size/version, max_total_bytes, reserved[2]; 0 = default 256 MiB |
| `QwiMemoryUsage` | 192 | first 72 bytes are the original layout (struct_size/version/flags/reserved0, budget, total_live/peak, reserved_live/peak, reserved64[2]); appended: 6 live + 6 peak, scratch_peak_bytes, reserved[2].  A legacy caller passing struct_size == 72 is accepted and only that prefix is written. |
| `QwiViewPath` | 80 | struct_size/version/path/fallback/native_region/reserved0, working/output/scan_rows, reserved64[4] |
| `QwiViewResult` / `QwiViewCost` / `QwiBudget` / `QwiViewOptions` | unchanged (72/88/64/40) | `QwiViewOptions.flags` accepts the appended `QWI_VIEW_OPTION_NO_DEFAULT_CACHE (1u<<0)`; other bits still rejected; the 36-byte legacy layout is still accepted |

ABI gates: `qwi_abi_check` and `qwi_browse_abi_check` are unchanged (their
layouts do not include the M7 structures).  Each new entry validates its own
`struct_size`/`version`/reserved words: wrong `struct_size` -> `QWI_E_ABI`
`"browse.struct_size"` (or `"browse.version"`), nonzero reserved ->
`QWI_E_INVALID_ARGUMENT` `"browse.reserved"`.  New error details:
`"input.open_file"`, `"budget.source"`, `"budget.total"`, `"budget.<category>"`,
`"view.cancelled"`, `"job.stale"` (existing), `"source.not_streamable"`.

Exports: the Windows `.def` and Linux `.map` list all 116 symbols; the DLL/.so
still exposes only `qwi_*`.  Static and shared SDK builds export the same
symbols; the external C11 consumer is built against the installed package.

Compatibility evidence (v0.3.0 baseline): an old consumer compiled against the
v0.3.0 headers/import library runs unchanged against the new shared library
(`qwi_abi_version == 1`, identity and `qwi_abi_check` accept, old views still
render), while the old v0.3.0 library still refuses the 324 MB PNG under its
old default limits.  The old consumer must not call M7-only symbols; new
consumers against the old DLL get the loader's missing-symbol error or the
normal status/ABI diagnostics — no fallback library is loaded.

## 0.5.0 additions (ABI major 1)

Version 0.5.0 keeps ABI major 1 and the 52 capability IDs. It adds:

- native 16-bit raster decode/encode and a lossless 16-bit edit session
  (`qwi_pixels16_*`, `qwi_pixels16_edit_*`), an explicit legacy-decode loss
  report (`qwi_decode_loss`), PNG metadata/colour access (`qwi_metadata_*`)
  and APNG write (`qwi_apng_encode`);
- arbitrary-angle rotation through `qwi_rotate_angle` and
  `qwi_rotate_angle_params_init`, while the existing quarter-turn
  `qwi_rotate` contract is unchanged;
- project/edit state owned by `Quirewise::Image` behind the existing project
  and snapshot handles, with no public `qwi_*` signature change;
- zero-copy owned job results through the three symbols below.

The 16-bit, metadata, APNG and arbitrary-angle surfaces are additive.
Existing 0.4.0 call sequences retain their semantics; new calls require the
matching 0.5.0 library and binding. See
[docs/UPGRADE-0.5.0.md](UPGRADE-0.5.0.md).

### Owned raster delivery

Three optional exported symbols (116 total; capability table unchanged at 52;
ABI major still 1) are declared in `qwi_owned.h`, which is included at the end
of `qwi_browse.h`:

| symbol | kind |
|---|---|
| `qwi_job_result_owned` | zero-copy transfer of a job's result pixels to a caller-owned `QwiOwnedRaster`; marks the job result taken |
| `qwi_raster_data` | borrowed pixel pointer and byte size, valid until release |
| `qwi_raster_release` | release an owned raster once (`NULL` is a no-op); context/thread independent |

`QwiOwnedRaster` is opaque and has no layout.  Resolve the three symbols
lazily (as the Dart binding does) after `qwi_abi_check` /
`qwi_browse_abi_check`; older libraries without them keep the copy path and
`qwi_job_result_owned` callers report unsupported.  Once the owned raster has
been taken, a later `qwi_job_result` or `qwi_job_result_owned` on the same job
returns `QWI_E_STATE` detail `"job.result_taken"`.  Conversely, once a legacy
`qwi_job_result` has succeeded on a job, `qwi_job_result_owned` returns the
same `QWI_E_STATE` / `"job.result_taken"`; the legacy call stays repeatable
(every call still returns a fresh copy).  Pixels of an owned result
leave the native session output accounting when taken, but still count in the
process RSS gate while the caller holds them.  See `docs/OWNED_RASTER.md`.

Export-list correction in the same change: `qwi_rotate_angle` and
`qwi_rotate_angle_params_init` were already public declarations and were
exported by the Windows DLL via `QWI_API`/`dllexport`, but were missing from
`quirewise_image_sdk.def` and `quirewise_image_sdk.map` (so the Linux shared
library hid them and the official Dart loader could not resolve the required
`qwi_rotate_angle_params_init`).  Both are now listed in `.def` and `.map`;
the documented total is 116 (the earlier 111/114 counts omitted these two
pre-existing exports).  No ABI major, capability id or symbol semantic changes.
