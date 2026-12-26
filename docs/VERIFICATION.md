# Verification record — product 0.2.0 (M3 slice, ABI 1)

Recorded **2026-12-19 (UTC)** on Linux x86_64 (WSL Ubuntu, GCC, CMake ≥ 3.21)
against the real workspace libraries. The M3 slice was verified on top of the
M2 candidate base commit `e6ad09ea0c8bde6da71426b179b1a059c102dc2d` (clean);
the M3 changes were committed locally immediately after this run. Nothing was
pushed or published. M2 evidence remains in git history (commit `40984d8`).

Environment used for this record:

| Component | Version / identity | SHA-256 of artifact used |
|---|---|---|
| `Quirewise::Image` (shared) | `0.10.0` with `QUIREWISE_IMAGE_BUILD_IR_DIALECT=ON`, JPEG codec present | `23f3c446be48b2f2e42e3dedfbcc7adc4a348aa9db8846f0f8a6919c46f44a42` (`libquirewise_image.so`) |
| `Quirewise::Ir` (shared) | prototype `0.1.0`, ABI 1 | `cb1e2f7f678b0ecdfca777190dd65e411366cb62e6aa9a15cac5940052a73cc1` (`libquirewise_ir.so`) |
| **SDK static archive** `libquirewise_image_sdk.a` | product `0.2.0`, 130,554 bytes | `859e4a430f2864055bdb8b07b48e214fabdc9e1dd46d18cdf20870f02a5535b5` |
| **SDK shared library** `libquirewise_image_sdk.so.0.2.0` | product `0.2.0`, 95,488 bytes, SONAME `.so.1` | `b6ef343268fc2b78290ee2a84cfc9092e82e75b1b95bfc40b4b375e09c58a081` |
| Dart SDK | `3.11.5` (`linux_x64`) | — |
| Dart package `quirewise_image` | `0.2.0`, `ffi ^2.1.0`, `test`, `lints` | — |
| Fixture generator (dev-time only) | Python + Pillow 12.3.0 for JPEG fixtures | not linked, not a build/test dependency |

The static/shared/ASan builds are independent configurations of the final
working tree; commands are in [BUILDING.md](BUILDING.md), and the full run was
driven by `tests/scripts/verify_install.sh` with
`QWI_VERIFY_STATIC=1 QWI_VERIFY_SHARED=1 QWI_VERIFY_ASAN=1` using installed
Image+ImageIr, IR and baseline static/shared dependency prefixes. Logs from
the recorded run: `static-ctest.log`, `shared-ctest.log`, `asan-ctest.log`,
`shared-needed.txt`, `shared-exports.txt` (in the run work directory).

## 1. Native C tests — 7 executables, all pass in all three builds

| # | Executable | M3 coverage |
|---|---|---|
| 1 | `qwi_abi_test` | version `0.2.0`, 19 capabilities in exact order, statuses/names add `QWI_E_FIDELITY = 13` `fidelity`, appended exports, negative space (no animation/resize/blend/jpeg2000) |
| 2 | `qwi_lifecycle_test` | unchanged M2 lifecycle rules (context/handle tombstones, release safety) |
| 3 | `qwi_png_test` | unchanged M2 PNG rules |
| 4 | `qwi_edit_test` | unchanged M2 duplicate/grayscale/undo/render rules |
| 5 | `qwi_ir_test` | unchanged M2 QWIR/QWB rules |
| 6 | `qwi_jpeg_test` (new) | JPEG import (pattern/grey/EXIF orient 6 & 1/XMP/progressive), opaque A=255 pixels, orientation never applied, metadata/orientation diagnostics, malformed/truncated-header/truncated-scan/corrupt-scan/SOI-only/zero-dim/bad-precision rejections without touching existing project or snapshot, dimension/pixel/encoded-byte limits and exact boundary, opaque deterministic metadata-free JPEG export (markers walked: no APP1–APP15/COM; SOI…EOI), lossy reopen (16×16 solid red: all alpha 255, R≥240/G≤12/B≤12), opaque PNG and host-IR export, non-opaque `QWI_E_FIDELITY`/`fidelity_loss`/`encode.jpeg.alpha_not_opaque` with named offending pixel for transparent PNG/alpha 254/alpha 0 using `qwi_error_get`, no output buffer, snapshot unchanged, PNG still works, `maxEncodedBytes` on JPEG output, `qwi_encode_diagnostics` PNG/JPEG/NULL/enum, `qwi_snapshot_diagnostics` for rgba8/PNG opaque+non-opaque/IR text+binary/lifecycle |
| 7 | `qwi_transform_test` (new) | Crop: straddling placements clipped to `source-crop-2-0-2-3` / `source-crop-0-0-2-3`, identical clips share `source-crop-0-0-1-1`, whole-inside keeps `source`, outside dropped, order/ids/undo, gap/empty canvas transparent + not opaque + JPEG refused + PNG + IR save/reopen both encodings, region/bounds errors incl. INT64_MAX/INT64_MIN/UINT32_MAX. Rotate: exact 90/180/270 with varied alpha, old snapshots, undo/multi-placement shared tile positions `(1,0)`/`(0,2)`, uncovered zero pixels, invalid quarters. Scale: exact 2×, 1/2 of 4→samples 1,3, 1/4 of 16→2,6,10,14, 3/2 of 6×3 shared tiles (canvas 9×5, second origin clamped 4), grayscale→distinct bindings then 2× (8×8), gaps + 1/2, `1/UINT32_MAX`→bottom-right pixel, `UINT32_MAX/UINT32_MAX` identity, `UINT32_MAX/1` → `limit.dimension` without overflow, `maxDimension`/`maxPixels`/default pixel limit, zero ratios, failure atomicity with unchanged project/snapshots and no phantom undo entry, closed handles, composition duplicate→grayscale→rotate→scale→IR save/reopen deterministic, undo unwind |

Result rows (each `100% tests passed, 0 tests failed out of 7`):

| Build | Configuration | CTest |
|---|---|---|
| Static | Release, `-Werror`, static installed deps, installed package + external consumers | **7/7 passed** |
| Shared | Release, `-Werror`, `BUILD_SHARED=ON`, shared installed deps | **7/7 passed** |
| ASan | static + `-fsanitize=address,undefined` with leak detection | **7/7 passed** (no ASan/UBSan/LSan reports) |

## 2. Install, exports, consumers and dependency boundary

* `cmake --install` produced header + CMake package (`Quirewise::ImageSdk`) +
  docs + shared library symlinks (`.so` → `.so.1` → `.so.0.2.0`).
* Shared exports: exactly **34** symbols, all `qwi_*` (`qwi_crop`,
  `qwi_encode_diagnostics`, `qwi_rotate`, `qwi_scale`,
  `qwi_snapshot_diagnostics` appended to the 29 M2 exports); no upstream
  symbol re-exported. `verify_install.sh` count updated 29 → 34.
* Direct `DT_NEEDED` of the SDK shared library is **unchanged from M2** and
  contains no direct JPEG/codec library:
  `libquirewise_image.so`, `libquirewise_image_ir.so`, `libquirewise_ir.so`,
  `libc.so.6`, `ld-linux-x86-64.so.2`. JPEG coding is reached through Image's
  public `quirewise/image/pixels.h` API; the Image shared object carries its
  JPEG codec transitively. No PDF or CLI target is linked.
* External C11 consumer (`consumer.c`) and C++17 consumer (`consumer.cpp`)
  compiled out-of-tree against each installed package (static and shared) and
  passed: `external C consumer: OK (ABI 1, identity quirewise_image_sdk,
  version 0.2.0)` / `external C++ consumer: OK (…)`. Both retain the M2
  acceptance flow and add M3 checks: `qwi_snapshot_diagnostics` source/opaque
  flags, `qwi_encode_diagnostics` JPEG flags, a 2×1 opaque red project rotated
  1 → scaled 2 (2×4 red), JPEG export → reopen → opaque/lossy diagnostics and
  near-red pixels, undo restoration, and non-opaque JPEG refusal
  (`QWI_E_FIDELITY`, `fidelity_loss`, `encode.jpeg.alpha_not_opaque`, no
  output handle).
* `verify_install.sh`: static build+test+install+consumers, shared
  build+test+install+exports(34)+NEEDED+consumers, ASan build+test → all
  requested steps passed (final line `ALL REQUESTED NATIVE VERIFICATION STEPS
  PASSED`).

## 3. Dart binding and tests — analyze clean, 56/56 pass

`dart analyze` in `bindings/dart`: **No issues found!**. Real shared library
loaded from the M3 install; loader validated identity, ABI 1, structure sizes
(including the two 16-byte diagnostics structs) and eagerly resolved all 34
symbols; `QWI_EXPECT_SHA256` matched the shared library hash above.

`dart test -r expanded` (run through `tests/scripts/run_dart_tests.sh` with
the explicit library, wrong-library IR shared object, ABI/identity fakes and
fixture directory): **All tests passed — 56** (32 M2 tests retained; 24 new).

| File | Focus |
|---|---|
| `abi_test.dart` | 19 capabilities in order; negative space updated for M3 (animate/resize/blend/jpeg2000 absent); identity/SHA/wrong-library/fakes |
| `contract_test.dart`, `png_test.dart`, `errors_limits_test.dart`, `ir_test.dart` | M2 contract, PNG, IR, limits, loader/fakes, layout gate retained; only `png_test`'s old "JPEG unsupported" case became the M3 non-opaque `fidelityLoss` rejection |
| `jpeg_test.dart` (new) | JPEG import pixel/opacity/diagnostics (`rgba8`/`png`/`jpeg`/`irText`/`irBinary`); EXIF orientation 6/1, XMP and progressive fixtures; malformed/truncated/corrupt/bad-precision/non-image/empty/limit errors with existing project and snapshot untouched; deterministic metadata-free opaque JPEG export and lossy reopen; opaque PNG/IR export; non-opaque transparent PNG, alpha 254 at (1,0), alpha 0 all `fidelityLoss`/`encode.jpeg.alpha_not_opaque` with unchanged snapshots and PNG fallback; JPEG `maxEncodedBytes`; `encodeDiagnostics` PNG/JPEG and after runtime close; diagnostics after project close and `closed` after snapshot/runtime close |
| `transform_test.dart` (new) | crop clipping/sharing/identical-clip/empty+PNG+IR; rotate exact varied-alpha bytes, shared-placement geometry, undo; scale 2×/1÷2/1÷4/3÷2 clamp, sharing/distinct bindings, gap, extremes, `maxDimension`/`maxPixels`/default pixel limit; invalid parameter matrix, atomicity, empty-history checks, closed handles; composition + IR round-trip + undo; JPEG EXIF provenance after rotate+scale |

Dart-side types added: `ImageSource`, `SnapshotDiagnostics`,
`EncodeDiagnostics`; `ImageProject.crop/rotate/scale`; `ImageSnapshot.diagnostics`;
`QuirewiseImageRuntime.encodeDiagnostics`; `ImageOutput.jpeg` documented and
mapped to native `QWI_OUTPUT_JPEG`; `ImageFailure.fidelityLoss` now produced.

## 4. Examples — CLI and lessons against the M3 shared library

`dart analyze` in `examples/dart`: **No issues found!**. All runs loaded the
M3 shared library hash above. CLI `capabilities` reported identity
`quirewise_image_sdk`, ABI 1, version `0.2.0`, SHA-256 matching, and **19**
capabilities. `demo --out-dir` passed the shared-image acceptance flow.
`inspect host-32x16.qwir` and `inspect jpeg-rgb-4x3.jpg` opened the IR and JPEG
inputs; `edit jpeg-rgb-4x3.jpg --out …png` wrote PNG; M3 flags
`edit host-32x16.qwir --rotate 1 --scale 2/1 --out …png --jpeg-out …jpg --ir
….qwir` wrote 218-byte PNG, 670-byte JPEG and 8,760-byte QWIR; inspecting the
written JPEG reported `canvas 32x64, 1 instance(s), 8192 RGBA8 bytes`.
Lessons 1–6 printed their `PASS` lines and `Lesson N OK` (lesson 6 exercises
diagnostics, rotate/scale/crop, opaque JPEG export + lossy reopen and
non-opaque `fidelityLoss`; lesson 5 updated for M3 JPEG behaviour). Recorded
log: run work directory `examples-run.log`.

## 5. JPEG fixture facts and measured lossiness

Thirteen committed fixtures under `tests/fixtures/jpeg-*.jpg` are generated by
`tests/tools/gen_jpeg_fixtures.py` (Pillow dev-time only; not a dependency):
`jpeg-rgb-4x3.jpg` (12-colour pattern, baseline), `jpeg-gray-2x2.jpg`,
`jpeg-red-16x16.jpg`, `jpeg-exif-orient6-4x3.jpg`, `jpeg-exif-orient1-4x3.jpg`,
`jpeg-xmp-4x3.jpg`, `jpeg-progressive-4x3.jpg`, `jpeg-truncated-scan.jpg`,
`jpeg-truncated-header.jpg`, `jpeg-soi-only.jpg`, `jpeg-zero-dims.jpg`,
`jpeg-bad-precision.jpg`, `jpeg-corrupt-scan.jpg`.

Discovered by probing the linked Image at implementation time and confirmed by
the tests:

* Decoded JPEG pixels are always opaque (RGB24 or GRAY8 expanded to RGBA8 with
  A=255). EXIF Orientation is not applied: orientation-6 pixels and 4×3
  dimensions equal the no-EXIF baseline byte-for-byte; only diagnostics differ.
* The SDK's own exported JPEG contains JFIF APP0, DQT, SOF0, DHT, SOS, entropy
  and EOI — no APP1–APP15/COM metadata. Encoding is deterministic for one
  snapshot. Image's default quality is lossy and fixed: a solid red 16×16
  JPEG round-trips with max channel error 4, while saturated pattern/gradient
  content can differ much more (measured worst channel error up to ~119–154
  on 12-colour/gradient probes). Tests assert exactness only for lossless PNG
  and the transform mappings; JPEG reopen checks use bounded tolerances and
  alpha-255 exactness.
* Truncated headers/scans and corrupt SOS header are rejected explicitly.
  Decoder tolerant of some entropy-bit corruption: an XOR-corrupted entropy
  probe decoded "successfully" and is **not** claimed as detected; only the
  documented header/truncation/SOS/decoder failures are tested rejections.
* The workspace Image decoder accepted the committed progressive fixture;
  progressive support is therefore reported as "accepted when Image decodes
  it", not as an independent guarantee. An Image build without JPEG codec
  yields `jpeg.unsupported` / `encode.unsupported`, never substitution.

## 6. Not verified / limitations in this round

* **Windows/MinGW/MSVC were not built or tested**; Linux x86_64 (WSL Ubuntu,
  GCC) is the only tested platform. No other architecture/compiler.
* No fuzzing campaign, benchmarks or performance claims for M3 JPEG/transforms;
  tests are deterministic unit/integration tests with hand-derived expected
  pixel arrays (plus bounded lossy JPEG tolerances for import/export).
* JPEG quality/subsampling/progressive output control, EXIF/ICC/XMP/COM
  metadata preservation, and EXIF orientation application are not
  implemented (out of ABI 1 scope; see [CAPABILITIES.md](CAPABILITIES.md)).
* JPEG export is intentionally opaque-only; transparency is refused with
  `fidelityLoss`, never dropped/flattened.
* Transforms are whole-canvas; nearest-neighbour scaling only; no arbitrary
  angle rotation, flip, filtering/anti-aliasing or per-instance transforms.
* QWIR/QWB wire format, dialect and serialized fields are unchanged from M2;
  provenance/diagnostics are state facts and are not serialised into projects.
* Quirewise IR is Apache-2.0 licensed; other upstream components retain their own
  licenses. Tagged releases and external distribution still require the
  reviewed Check release gate.
