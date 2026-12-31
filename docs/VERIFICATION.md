# Verification record for 0.5.0 (ABI 1)

The Windows x64 (MinGW-w64) and Linux x64 (Ubuntu, GCC) release builds passed
17 native SDK tests each for shared and static linkage (including the owned
raster lifecycle test). On each platform the Dart binding passed analysis and
158 tests against the shared library (including the owned-view, old-library
fallback and capability-id syntax tests). The
shared libraries export the same 116 API functions. External C11 and C++17
consumers were built and run against each extracted static and shared kit.

A 12000 x 9000 RGB PNG (324,162,068 bytes) was opened by path and rendered
in a 1920 x 1080 viewport with a 128 MiB session budget and 32 MiB output
cache. Each host completed 100 tile requests across four scales and a
separate 20-cycle open/render/close run. Cached tile hits read zero source
bytes. These observations apply to this workload. Image layout, orientation,
compression and available memory can change the chosen path. See the
[release notes](../CHANGELOG.md) for fallback and compatibility details.

---

## Historical verification record - product 0.3.0 (M6 read-only browse, ABI 1)

Recorded for the 0.3.0 release on Windows x86_64 with MinGW-w64 GCC 15.2.0
and CMake/Ninja, against the real Quirewise Image and TIFF trees.  Nothing was
pushed, tagged or released.  Earlier Linux x86_64 static/shared/ASan records
for M2-M4 remain in git history.

## Artifact

| Item | Value |
|---|---|
| Native SDK shared library | `quirewise_image_sdk.dll`, 2,320,966 bytes, SHA-256 `f0f42dfaf13b972da442f09556dcd43b398dc890d21ad29dccbfb51e1e48d41b` |
| Installed `qwi.h` SHA-256 | `44c3f015c55b7744dde94417aad52d8a27f91dbbc05256be3668d481511d332d` |
| Installed `qwi_browse.h` SHA-256 | `fd1885440daa0ed11fe43c3aea51b81e76be68cd9ade2772914cdf41b763d531` |
| Windows `.def` SHA-256 | `4e1697f1f87d13218eb709f8720476c5f4c255e60c16470fff186b40b5ed2e97` |
| Linux `.map` SHA-256 | `ecb61c7e76101d88a4658a4323b3a3dd8dd932053fa83b5d53e05a1f86dc4172` |
| Exports / capability ids | **85 / 40** (header declarations == `.def` == `.map` == real DLL export table; baseline 45 and M6-2/M6-3 sets preserved) |
| DLL imports | KERNEL32.dll, msvcrt.dll only |
| Release version | `0.3.0` (`qwi_version_string`, `QwiAbiInfo`), ABI major 1, `QWI_BROWSE_API_VERSION` 1 |

Build inputs: Quirewise Image `5b9a8c1` (pixels.h `046f1aad...`) and Quirewise
TIFF `8137c5a`; the rebuilt `libquirewise_image.a` hash equals the official
prefix hash `12bef4e1...`.  The shared build uses
`-DQUIREWISE_IMAGE_SDK_BUILD_SHARED=ON -DQUIREWISE_IMAGE_SDK_WERROR=ON`.

## Native C tests - ctest 13/13, 13,987 checks

Run with `ctest --test-dir <shared build> -j 3 --no-tests=error
--output-on-failure` (Windows shared build, DLL next to the tests).
Every check passes:

| Test | Checks |
|---|---:|
| `qwi_abi_test` | 454 |
| `qwi_async_test` | 427 |
| `qwi_browse_test` | 1883 |
| `qwi_edit_test` | 240 |
| `qwi_ir_test` | 324 |
| `qwi_jpeg_test` | 1395 |
| `qwi_lifecycle_test` | 877 |
| `qwi_png_test` | 151 |
| `qwi_preview_test` | 99 |
| `qwi_timeline_test` | 1013 |
| `qwi_transform_test` | 606 |
| `qwi_view_test` | 6424 |
| `qwi_view_budget_test` | 94 |
| **total** | **13,987** |

The M6 suites cover: probe/source/frame facts/covers/pages/limitations and
boundary-safe thumbnails; viewport tiles, rational scale, orientation, tile /
origin, estimate and budget; executor jobs, generations (`QWI_E_STALE`),
cancel queued/running from any thread, wait timeouts, prefetch off/warm/eager
cancel, LRU output cache keys/eviction/invalidation, accounting live+peak,
context shutdown (all new work `QWI_E_CLOSED`, queries/releases still work),
live-job budget; host-clocked timeline frozen timing points for the APNG / GIF
/ animated WebP corpus (elapsed-time boundaries, loop wrap, finite
`timeline.time`), cover-excluded frame mapping, `seek_index`, and byte-exact
readback of 23 reference composed-frame dumps through `qwi_view_render`.

## External consumers

`tests/external_consumer` C11 and C++17 programs are built from a fresh build
directory with only the installed SDK prefix on `CMAKE_PREFIX_PATH`, against
the frozen corpus directory: both exit 0.  They exercise the M6 browse/view
surface and the timeline (`qwi_timeline_at` at 2249, `timeline.time` at 2250,
`seek_index`, `timeline.not_animated` for TIFF).

## Independent acceptance and Dart

The M6-1 .. M6-4 acceptance records report: lead verification 396/396,
224/224, 79/79 and 132/132 checks; view/thumbnail/timeline oracle dumps
compared exactly (0 mismatches), including a 23-entry animation-frame dump
with 0 bad; Dart package suite 126/126.  The Dart package at 0.3.0 adds the
M6 browse/session, view, jobs, cache, accounting, shutdown and timeline APIs
with examples `qwi_inspect`, `qwi_thumbnails`, `qwi_viewport`,
`qwi_browse_workload` and `qwi_frames`; see `DART_INTEGRATION.md` and
`DART_CAPABILITIES.md`.

## Limitations / not verified in this record

* View output is POST_CROP only (no native region decode for the rendered tile).
* Job cancellation is cooperative at decoder cancel polls; queued cancel is
  immediate.  Reader-backed sources are never cached; the cache stores rendered
  output tiles only (no decoded-raster cache); codec scratch bytes are
  unaccounted (`QWI_ACCOUNTING_FLAG_SCRATCH_UNKNOWN`, UINT64_MAX).
* TIFF RGBA ExtraSamples=2 is exact; ExtraSamples=1 associated alpha is still
  flattened and flagged `QWI_LIMIT_ALPHA_NOT_PRESERVED`.
* Colour is unmanaged (codec sample values; no ICC/gamma).
* Timeline is host-clocked (no timers/threads/audio) and animation frames only.
* Only Windows x86_64 MinGW-w64 GCC 15.2.0 is verified for 0.3.0 here; Linux
  static/shared/ASan builds and other compilers or architectures were not
  rerun for this release.  Static (non-shared) 0.3.0 was not re-measured.
