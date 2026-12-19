# Verification record — M2 image product (native ABI 1, product 0.1.0)

Recorded from the real builds and test runs on 2026-12-19. Nothing in this file
is projected or simulated; where something was not run it is listed under
[Unverified](#unverified).

The evidence logs referenced below are retained in the working session's
scratch area outside the product repository (paths are environment-specific
and therefore not reproduced here). The commands can be repeated from this
checkout with the dependency prefixes described in [BUILDING.md](BUILDING.md).

## Tested environment

| Item | Value |
|---|---|
| Host | Windows 11 + WSL2; Linux `6.6.87.2-microsoft-standard-WSL2` x86_64 |
| Distribution | Ubuntu 24.04 (GCC package `13.3.0-6ubuntu2~24.04.1`) |
| C / C++ compiler | GCC / G++ 13.3.0 (`cc (Ubuntu 13.3.0-6ubuntu2~24.04.1) 13.3.0`) |
| CMake | 3.28.3; make generator (Ninja available, not required) |
| Dart | Dart SDK 3.11.5 (stable) `linux_x64`; `ffi 2.2.0`, `test 1.34.0`, `lints 5.1.1` resolved |
| Python (fixtures only) | stdlib only (`struct`, `zlib`, `binascii`) |
| Build type | Release (`-O3 -DNDEBUG`); ASan run: RelWithDebInfo with `-fsanitize=address,undefined` |

## Artifacts and SHA-256

The static and shared SDK libraries built from the final tree (static under
`verify/static-prefix`, shared under `verify/shared-prefix`) are byte-identical
to the earlier installed prefixes used for the Dart/example runs. Both complete
re-runs produced the same hashes.

| Artifact | Size-relevant detail | SHA-256 |
|---|---|---|
| `libquirewise_image_sdk.a` (static, SDK 0.1.0 ABI 1) | installed static archive | `59eaaf3e1ac2e393007b616eb784659e41f1b386430f9ba6d770986bb67f79a4` |
| `libquirewise_image_sdk.so.0.1.0` (shared, SDK 0.1.0 ABI 1) | symlinks `.so.1` and `.so`; `DT_RPATH` set | `18382c1e0875f18b7a1c751025e226fece9d77a590cd9f24514f569c385eaf75` |

Dependency archives used for the static build (installed under the own
Image/IR prefixes built in the workspace on the same day):

| Dependency archive | SHA-256 |
|---|---|
| `libquirewise_image.a` (Image 0.10.0, with `ImageIr`) | `9d60e0ca56f47bccbd2ec3c27f60cad5ac00c4314acc867cf057dc8adec7e496` |
| `libquirewise_image_ir.a` (ImageIr dialect v1, same package) | `11889bba80d13f4fccf812b307f97a011e75ce5b1e928fa79e657f00da0aac0f` |
| `libquirewise_ir.a` (IR prototype 0.1.0, ABI 1) | `77de35dd7a4f66eb1d85c02730e6661b38ecd0216e360ba11fe425b0426c2747` |

Dependency commits (workspace repos at verification time): `libraries/quirewise-image`
`1f0f155` ("Add optional QWIR image dialect target (Quirewise::ImageIr)"),
built for both flavours with `QUIREWISE_IMAGE_BUILD_IR_DIALECT=ON`;
`libraries/quirewise-ir` `b848a7a`; `libraries/quirewise-pixel` `572794d`
(baseline packages from the same workspace static/shared prefixes). Product
commits tested:
`40984d8` (native SDK), `6bc966e` (Dart binding + shared rpath), plus the
test-comment cleanup and the docs/examples in the final commit. The only source
change after `6bc966e` that touches compiled/tested code is the
`qwi_ir_test.c` test fix described under [ASan finding](#asanubsanlisan); the
library sources did not change, and both verified `libquirewise_image_sdk`
hashes are unchanged.

## Native verification (`tests/scripts/verify_install.sh`)

Command shape (see script header):

```bash
QWI_STATIC_DEPS="<image-ir-static>:<ir-static>:<baseline-static>" \
QWI_SHARED_DEPS="<image-ir-shared>:<ir-shared>:<baseline-shared>" \
QWI_WORK_DIR=<scratch> QWI_VERIFY_STATIC=1 QWI_VERIFY_SHARED=1 QWI_VERIFY_ASAN=1 \
  bash tests/scripts/verify_install.sh
```

It configures/builds with `-DQUIREWISE_IMAGE_SDK_WERROR=ON` and
`-DQUIREWISE_IMAGE_SDK_BUILD_TESTS=ON -DQUIREWISE_IMAGE_SDK_BUILD_EXAMPLES=ON`.

| Step | Result |
|---|---|
| Static configure/build (GCC 13.3.0, `-Werror`) | OK |
| Static CTest | **5/5 passed** — `qwi_abi_test`, `qwi_lifecycle_test`, `qwi_png_test`, `qwi_edit_test`, `qwi_ir_test` |
| Static install + external C11 consumer (`qwi_external_c`) | `external C consumer: OK (ABI 1, identity quirewise_image_sdk, version 0.1.0)` |
| Static install + external C++17 consumer (`qwi_external_cpp`) | `external C++ consumer: OK (ABI 1, identity quirewise_image_sdk, version 0.1.0)` |
| Shared configure/build (`-Werror`, `SOVERSION 1`) | OK |
| Shared CTest | **5/5 passed** |
| Shared install + external C11 and C++17 consumers | both `OK (ABI 1, identity quirewise_image_sdk, version 0.1.0)` |
| Shared exports (`nm -D --defined-only`) | **exactly 29**, all `qwi_*`, no non-`qwi_` definitions (script checks count and prefix) |
| Shared `DT_NEEDED` | `libquirewise_image.so`, `libquirewise_image_ir.so`, `libquirewise_ir.so`, `libc.so.6`, `ld-linux-x86-64.so.2` — no PDF / `qwv` / CLI |
| Shared `DT_RPATH` | `$ORIGIN:<image-ir-shared>/lib:<baseline-shared>/lib:<ir-shared>/lib` |
| ASan + UBSan + LSan build (static) CTest | **5/5 passed** with `ASAN_OPTIONS=detect_leaks=1:halt_on_error=1`, `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` |
| Script exit | `ALL REQUESTED NATIVE VERIFICATION STEPS PASSED` |

### External shared consumer and link-time dependency lookup

The shared external consumers link against the installed
`libquirewise_image_sdk.so` only (no extra libraries on their link line). GNU
`ld` must resolve the *transitive* shared dependencies of `libquirewise_image.so`
while linking the consumer executable; because those dependencies live in
prefix-specific directories, the script passes
`-DCMAKE_EXE_LINKER_FLAGS=-Wl,-rpath-link,<prefix/lib>:<dep/lib>...` for the
consumer configure. This is a **link-time** search path only. At run time the
installed SDK `.so` carries `DT_RPATH` (including `$ORIGIN` and the dependency
directories), so both external executables and Dart's `DynamicLibrary.open`
work with `LD_LIBRARY_PATH` unset and no environment configuration. Recorded
in [BUILDING.md](BUILDING.md#3-installing-and-consuming).

Also verified earlier during integration: Python `ctypes.CDLL` of the installed
shared SDK with `LD_LIBRARY_PATH` unset succeeds (`dlopen` resolves the
dependency chain through `DT_RPATH`), and the external consumer built without
any dependency-link flags in a shell that exported the shared dependency path
for `ld`.

### ASan/UBSan/LSan finding

The first ASan run reported a **heap-buffer-overflow read in the test code**
(`qwi_ir_test.c`): the test passed a non-NUL-terminated `qwi_buffer_data` copy
of a QWIR text buffer directly to `strstr()`, which read past the 2,616-byte
allocation. That was a defect in the test's string inspection, not in the
library (the SDK API documents the buffer size as exact and not NUL-terminated).
The test was fixed to copy into a `size+1` buffer and append `'\0'` before
string searches; the library sources were unchanged. Re-running the full
ASan/UBSan/LSan build then passed **5/5** with leak detection enabled,
including the failure paths and `qwi_context_release` with live handles.

### Native C test coverage (five executables)

* `qwi_abi_test` — ABI identity/version, `qwi_abi_check` layout gate
  (caller/expected mismatch, wrong identity/ABI/reserved/identity size variants,
  each public structure size and alignment mismatch), status/category names,
  capability table contents (12 ids, no JPEG/crop/resize/animate), error-record
  reset/read semantics, thread-local behaviour, context option validation.
* `qwi_lifecycle_test` — context defaults/explicit limits, handle tombstone
  rules (double release, use-after-release, wrong-kind release is a no-op),
  closed handle errors (`QWI_E_CLOSED`) for every handle kind, output clearing
  on failure, context release with live handles, NULL argument matrix, limits
  (dimension/pixels/encoded bytes/instances/undo depth), allocation-failure
  paths where injectable.
* `qwi_png_test` — RGBA transparency exactness, grey/RGB/grey-alpha/palette
  (`tRNS`) expansion, PNG encode structure + lossless round trip, APNG `acTL`,
  multi-frame, 16-bit, 1-bit, non-PNG, truncated/corrupt, JPEG unsupported with
  no substitution, snapshot continuity after rejections.
* `qwi_edit_test` — the shared-image flow (native mirror of the Dart
  contract's `verifySharedImage`): sharing by resource identity, selective
  rebind, old/new snapshots, duplicate id/order/canvas growth/overlap,
  grayscale exact rule and alpha, undo stack/empty state/redo absence, limits,
  error details, invalid handles, determinism.
* `qwi_ir_test` — hand-written host `host-32x16.qwir` and converted
  `host-32x16.qwb` open to the same instances/pixels as SDK creation
  (`fromRgba(red 16×16)` + duplicate at (16,0)); save/reopen both encodings
  preserves ids, sharing, distinct bindings; further edits after reopen;
  save→open→save byte-identical; self-contained file-removal test; malformed /
  unknown-dialect / duplicate-order / out-of-bounds / fractional / short
  payload / duplicate-symbol rejections; QWB truncation/corruption; raw data
  has no NUL assumption.

External consumers (`tests/external_consumer/consumer.c`, `consumer.cpp`) use
only the installed public header and CMake package, checking ABI identity,
context creation, fromRgba → duplicate → grayscale → snapshot → encode/save →
reopen/undo and pixel expectations.

## Dart verification

Toolchain: Dart SDK 3.11.5 `linux_x64`; package `bindings/dart` (`quirewise_image`
0.1.0); against the **shared** installed SDK
(`.../lib/libquirewise_image_sdk.so`, SHA-256
`18382c1e0875f18b7a1c751025e226fece9d77a590cd9f24514f569c385eaf75`), with
`LD_LIBRARY_PATH` unset. Environment: `QWI_LIBRARY` = that `.so`,
`QWI_WRONG_LIBRARY` = `libquirewise_ir.so` (real non-SDK library),
`QWI_FAKE_WRONG_ABI` and `QWI_FAKE_WRONG_IDENTITY` = the fake shared objects
built under `<native-shared-build>/test-fakes/`, `QWI_EXPECT_SHA256` = the
hash above, `QWI_FIXTURE_DIR` = `tests/fixtures`.

| Step | Result |
|---|---|
| `dart pub get --offline` | resolved from pub cache (`ffi 2.2.0`, `test 1.34.0`, `lints 5.1.1`, …) |
| `dart analyze` | **No issues found!** |
| `dart test -r expanded` | **+32: All tests passed!** |

Test files and what they cover (all against the real shared library):

* `abi_test.dart` (9 tests) — identity/version/SHA/capabilities on the real
  library; pure-Dart SHA-256 vectors; rejection of a real non-SDK library
  (missing `qwi_abi_version`), wrong ABI fake (99), wrong-identity fake,
  missing path (`io`, no fallback), non-library text file, empty path
  `ArgumentError`; `ImageFailure` enum names/order.
* `contract_test.dart` (3) — `verifySharedImage` from the public Dart contract
  run against the real runtime twice on one runtime; explicit instance/
  sharing/paint-order/snapshot immutability checks; project close with live
  snapshot; undo restores sharing/pixels while the edited snapshot remains.
* `ir_test.dart` (5) — I01 host text+binary fixture vs SDK creation; canonical
  self-contained QWIR text (module/type names, one `block $b`, no path/URL/
  import); I03 save/reopen in both encodings preserving sharing/distinct
  bindings, further edits after reopen, duplicate growth to 32×32 (transparent
  uncovered quadrant), grayscale of the new copy, undo; self-contained bytes;
  unknown dialect (`org.quirewise.pdf:Page@1` → `missingDialect` /
  `ir.unknown_type`), QWIR header version, malformed text/corpus cases (two
  canvases, missing canvas, short rgba, out-of-bounds, fractional coordinate,
  duplicate order), garbage/truncated QWB, empty input.
* `png_test.dart` (6) — transparent 2×2 exact straight RGBA bytes; PNG encode
  header checks (signature/IHDR/bit depth 8/colour type 6/no `acTL`), lossless
  round-trip; colour types 0/2/3+TRNS/4/6 fixtures; grayscale alpha including
  A=0/64/128/255; APNG/16-bit/1-bit/non-PNG/truncated/corrupt/empty
  rejections; JPEG unsupported and no substitution, snapshot still usable.
* `errors_limits_test.dart` (9) — limits (dimension on IR/fromRgba, pixels,
  encoded bytes on input and save, instance count atomic failure, undo depth,
  invalid options at load); structured native errors (fromRgba validation,
  edit errors: `undo.empty`, `instance.not_found`, `geometry.negative`, status/
  statusName); closed handles/lifetimes (project close idempotent, snapshot
  survives project close, snapshot/project after close, runtime close closes
  tracked handles and is idempotent, no ops after runtime close, conditional
  undo).

## Examples (`examples/dart/`)

Run against the shared installed SDK with `LD_LIBRARY_PATH` unset, using
`--lib`:

| Run | Result |
|---|---|
| `dart analyze` (examples package) | No issues |
| `bin/qwi_editor.dart capabilities` | printed identity `quirewise_image_sdk`, ABI 1, version 0.1.0, SHA-256, 12 capabilities |
| `bin/qwi_editor.dart demo --out-dir ...` | all `PASS` lines; wrote `original-2x1.png` (71 B), `edited-2x1.png` (74 B), `edited.qwir` (733 B), `edited.qwb` (1090 B), `flat-2x1.png` (74 B), `undone-2x1.png` (71 B); `demo: OK (ABI 1, 0.1.0)` |
| `bin/qwi_editor.dart inspect tests/fixtures/host-32x16.qwir` | canvas 32×16, 2 instances: `first -> source` (0,0) order 0, `second -> source` (16,0) order 1 |
| `bin/qwi_editor.dart edit tests/fixtures/transparent-2x2.png --duplicate-first --gray first --out ... --ir ...` | canvas 4×2; `first -> first-gray` (0,0) order 0, `second -> source` (2,0) order 1; wrote 97-byte PNG and 783-byte QWIR; inspecting the IR reproduces the two instances |
| `lessons/lesson_01_verify_runtime.dart` | `Lesson 1 OK: the runtime is loaded, identity-checked and ready.` |
| `lessons/lesson_02_edit_shared_image.dart` | 14 `PASS` lines, `Lesson 2 OK: sharing, selective rebinding, immutable snapshots and undo.` |
| `lessons/lesson_03_projects_and_ir.dart` | text 2,616 B / binary 1,918 B; all text+binary checks incl. byte-identical re-save; `Lesson 3 OK: ...` |
| `lessons/lesson_04_png_transparency.dart` | 8-bit RGBA PNG (80 B for 2×2), byte-exact round trip; `Lesson 4 OK: ...` |
| `lessons/lesson_05_errors_and_limits.dart` (with `--wrong-lib libquirewise_ir.so`) | all error/limit/closed-handle checks incl. wrong-library rejection; `Lesson 5 OK: ...` |

The number of tests above is the count reported by `dart test` at the time of
recording; the suite lives in `bindings/dart/test/`.

## Independent cross-checks (outside this repository)

The integration lead's M2 host used the SDK through its static install and
validated the rendered pixels/PNG against the PDF/host side in the joint
round; that verification belongs to the integration host and is recorded in the
M2 integration evidence, not in this repository. This repository's own
evidence is the native and Dart suites above (which do not rely on the PDF
stack in any way).

## Unverified

* **Windows / MinGW / MSVC**: no Windows build, test, DLL export check or Dart
  run was done in this round. The `.def` file, `__declspec` macros, DLL copy
  logic and CMake paths are present as design intent only.
* **macOS, other Unix, non-x86_64, 32-bit**: not built/tested. The Dart binding
  intentionally rejects non-64-bit layouts at load.
* **Shared-library `DT_RPATH` relocation**: verified on this machine's install
  layout only; moving the `.so` (or the dependency directories) to different
  paths without rebuilding/setting the library path is not verified to work.
* **Other compilers/toolchains** (Clang, older GCC, musl, etc.), cross-builds,
  and CMake generators other than the default make generator used here were
  not exercised.
* **Windows or multi-OS Dart builds**: only Dart 3.11.5 `linux_x64` was run.
* **Memory-pressure / OOM injection**: allocation-failure behaviour is covered
  by code paths and sanitizer runs but not by an exhaustive fault-injection
  matrix at every allocation point.
* **Large-image performance / fuzzing**: no throughput benchmarks, fuzzing
  campaign, or randomized corpus testing beyond the deterministic fixtures and
  negative cases above. No claim of constant-time or side-channel properties.
* **QWB/text format interoperability with other IR consumers**: only this
  repo's own reopen and the host fixture (`tests/tools/make_host_qwb.c` using
  the public IR codecs) were exercised. The IR prototype's own test suite is
  the authority for the wire format; the formats are prototypes, not frozen.
* **Dart FFI concurrent isolates**: not supported/documented as safe in ABI 1;
  not tested.

## Reproducing

Follow [BUILDING.md](BUILDING.md). The short form: build Image with
`-DQUIREWISE_IMAGE_BUILD_IR_DIALECT=ON` and IR for static and shared prefixes,
then run `tests/scripts/verify_install.sh` with `QWI_VERIFY_ASAN=1`, then
`tests/scripts/run_dart_tests.sh` against the installed shared `.so` and the
fakes under `<shared-build>/test-fakes/`, then the `examples/dart` commands.
