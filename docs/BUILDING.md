# Building, installing and testing

Verified toolchain for this round: Linux x86_64 (Ubuntu 24.04 in WSL2), GCC
13.3.0, CMake 3.28.3, Dart 3.11.5 `linux_x64`. Results and SHA-256 values are in
[VERIFICATION.md](VERIFICATION.md). Windows/MinGW is described for orientation
only and was **not** built or tested in this round.

## 1. Dependencies

The SDK is a standalone product repository that consumes installed Quirewise
CMake packages. Nothing here is vendored.

1. **QuirewiseImage** — `libraries/quirewise-image` built with the optional
   image dialect target enabled:
   `-DQUIREWISE_IMAGE_BUILD_IR_DIALECT=ON`. This exports `Quirewise::Image`,
   `Quirewise::ImageIr` and installs `include/quirewise/image/image_ir.h`.
   A baseline Image install without `ImageIr` makes the SDK configure fail
   with a message naming the missing `Quirewise::ImageIr` target.
2. **QuirewiseIr** — `libraries/quirewise-ir` (prototype 0.1.0, ABI 1) with the
   text and binary codecs, installed for the same flavour (static or shared).
3. **QuirewisePixel** and Image's other transitive dependencies (Core, Types,
   Png, **Jpeg**, Deflate, etc.) for the same flavour, available on
   `CMAKE_PREFIX_PATH` when configuring the SDK static build.

JPEG import/export (M3) needs an Image build whose pixels codec includes
JPEG: with the workspace Image shared library the JPEG codec is an Image
dependency (`libquirewise_jpeg.so` in Image's own `NEEDED`, not a new direct
dependency of this SDK). If a custom Image build lacks JPEG, compiling and
loading still work; `qwi_open_bytes` on JPEG then reports `jpeg.unsupported`
and `qwi_encode(QWI_OUTPUT_JPEG)` reports `encode.unsupported` instead of
silently substituting another format.

There is no PDF, PDF SDK or CLI dependency. All dependency repositories are in
the same workspace (`libraries/quirewise-*`). See
[THIRD-PARTY.md](THIRD-PARTY.md) for the boundary and licence facts (the
reviewed native dependency set, including Quirewise IR, is Apache-2.0 licensed).

### 1a. Building Image + ImageIr from source (if no prefix has it yet)

Static example (a similar shared build uses `-DQUIREWISE_BUILD_SHARED=ON` plus
shared dependency prefixes):

```bash
cmake -S libraries/quirewise-image -B build/image-ir-static \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="<ir-static-prefix>;<baseline-static-prefix>" \
  -DQuirewiseIr_DIR="<ir-static-prefix>/lib/cmake/QuirewiseIr" \
  -DQUIREWISE_IMAGE_BUILD_IR_DIALECT=ON \
  -DBUILD_TESTING=ON \
  -DCMAKE_INSTALL_PREFIX="<image-ir-static-prefix>"
cmake --build build/image-ir-static --parallel
ctest --test-dir build/image-ir-static -R 'quirewise_image_ir_test' --output-on-failure
cmake --install build/image-ir-static
```

For the shared flavour the same commands are used with
`-DQUIREWISE_BUILD_SHARED=ON` and shared dependency prefixes (the shared
Image/ImageIr/IR packages must all be relocatable together; the SDK records
their directories in `DT_RPATH`). The Image package's default static install
is inline under `lib/`; the shared install produces
`libquirewise_image.so`, `libquirewise_image_ir.so`, etc.

Prefixes used in the verified round (generic names; actual scratch directories
are environment-specific):

* `image-ir-static-prefix` — `QuirewiseImage` static package + `ImageIr`;
* `ir-static-prefix` — `QuirewiseIr` static package;
* `baseline-static-prefix` — the workspace baseline shared/static prefix that
  provides `Quirewise::Pixel`, `Quirewise::Core`, `Quirewise::Types`,
  `Quirewise::Png`, etc.;
* matching `*-shared-prefix` variants for the shared build.

If CMake finds a different `QuirewiseImage` than intended, pass
`-DQuirewiseImage_DIR="<prefix>/lib/cmake/QuirewiseImage"` and
`-DQuirewiseIr_DIR="<prefix>/lib/cmake/QuirewiseIr"` explicitly.

## 2. Native SDK build

Options (top-level [CMakeLists.txt](../CMakeLists.txt)):

| Option | Default | Meaning |
|---|---|---|
| `QUIREWISE_IMAGE_SDK_BUILD_SHARED` | `OFF` | build `libquirewise_image_sdk.so` (SOVERSION 1) instead of the static archive |
| `QUIREWISE_IMAGE_SDK_BUILD_TESTS` | `ON` | build the thirteen C test executables (also needs `BUILD_TESTING`) |
| `QUIREWISE_IMAGE_SDK_BUILD_EXAMPLES` | `ON` | build `examples/c/qwi_consumer` |
| `QUIREWISE_IMAGE_SDK_WERROR` | `OFF` | add `-Werror` to the native SDK target (verification runs enable it) |

The installed package name is `QuirewiseImageSdk`; the imported target is
`Quirewise::ImageSdk`. The C++ consumers (`tests/external_consumer/consumer.cpp`)
let CMake pick the C++17 language for the `.cpp` file; the SDK itself is C11.

Static:

```bash
cmake -S . -B build/linux-static -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DQUIREWISE_IMAGE_SDK_BUILD_SHARED=OFF \
  -DCMAKE_PREFIX_PATH="<image-ir-static-prefix>;<ir-static-prefix>;<baseline-static-prefix>"
cmake --build build/linux-static --parallel
ctest --test-dir build/linux-static --output-on-failure
cmake --install build/linux-static --prefix <install-prefix>
```

Shared:

```bash
cmake -S . -B build/linux-shared -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX="<install-prefix>" \
  -DQUIREWISE_IMAGE_SDK_BUILD_SHARED=ON \
  -DCMAKE_PREFIX_PATH="<image-ir-shared-prefix>;<ir-shared-prefix>;<baseline-shared-prefix>"
cmake --build build/linux-shared --parallel
ctest --test-dir build/linux-shared --output-on-failure
cmake --install build/linux-shared
```

`ctest` on the shared build needs the shared dependencies to be loadable. The
test targets in `tests/CMakeLists.txt` set the CTest `ENVIRONMENT` with the
dependency library directories, so plain `ctest --test-dir` works after a
configure from the same shell. For installed shared consumers, the SDK uses
`DT_RPATH` with `$ORIGIN` and relative directories for imported Quirewise
shared libraries. Set `CMAKE_INSTALL_PREFIX` at configure time. Keep the
relative layout intact when moving the SDK and its dependencies, or put all
matching libraries in the SDK library directory. Paths sharing only the
filesystem root are omitted to avoid embedding the full build-host path.
For a staged installation, configure the SDK and dependency prefixes under
the same staging root before running `cmake --install`. Both layouts support
`dlopen` and `DynamicLibrary.open` with `LD_LIBRARY_PATH` unset. Avoid mixing static and shared prefixes in
one command.

### End-to-end verification script

`tests/scripts/verify_install.sh` runs the whole native matrix: static build +
CTest + install + external C/C++ consumers; shared build + CTest + install +
external consumers + exact-export and `NEEDED` checks; and (optionally) an
ASan/UBSan/LSan build + CTest. Prefix lists are colon-separated and converted
to CMake's list separator:

```bash
QWI_STATIC_DEPS="<image-ir-static-prefix>:<ir-static-prefix>:<baseline-static-prefix>" \
QWI_SHARED_DEPS="<image-ir-shared-prefix>:<ir-shared-prefix>:<baseline-shared-prefix>" \
QWI_WORK_DIR=/tmp/qwi-verify QWI_VERIFY_STATIC=1 QWI_VERIFY_SHARED=1 QWI_VERIFY_ASAN=1 \
  bash tests/scripts/verify_install.sh
```

`QWI_CMAKE_GENERATOR=Ninja` and `QWI_JOBS=N` are optional. The script exits
non-zero on any failure and leaves logs and the installed prefixes under
`$QWI_WORK_DIR`.

### ASan/UBSan/LSan directly

```bash
cmake -S . -B build/asan -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DQUIREWISE_IMAGE_SDK_BUILD_SHARED=OFF -DQUIREWISE_IMAGE_SDK_BUILD_EXAMPLES=OFF \
  -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -g" \
  -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -g" \
  -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined" \
  -DCMAKE_PREFIX_PATH="<image-ir-static-prefix>;<ir-static-prefix>;<baseline-static-prefix>"
cmake --build build/asan --parallel
ASAN_OPTIONS="detect_leaks=1:halt_on_error=1" UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1" \
  ctest --test-dir build/asan --output-on-failure
```

The static dependencies are not themselves instrumented; interceptors still
check the SDK's allocations, frees, buffer accesses and leaks. Leak detection
also covers the failure paths and context release with live handles.

## 3. Installing and consuming

`cmake --install build/<variant> --prefix <prefix>` installs:

```
include/quirewise/image_sdk/qwi.h
lib/libquirewise_image_sdk.a            (static)
lib/libquirewise_image_sdk.so{,.1,.0.3.0} (shared)
lib/cmake/QuirewiseImageSdk/...          (Config, ConfigVersion, Targets)
share/doc/QuirewiseImageSdk/...          (README, CHANGELOG, LICENSE, NOTICE, docs)
```

External consumer (see [tests/external_consumer/CMakeLists.txt](../tests/external_consumer/CMakeLists.txt)
and [examples/c/CMakeLists.txt](../examples/c/CMakeLists.txt)):

```cmake
find_package(QuirewiseImageSdk CONFIG REQUIRED)
target_link_libraries(my_tool PRIVATE Quirewise::ImageSdk)
```

```bash
cmake -S tests/external_consumer -B build/consumer -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="<sdk-install-prefix>;<dependency-prefixes-if-static>"
cmake --build build/consumer --parallel
./build/consumer/qwi_external_c
./build/consumer/qwi_external_cpp
```

A static SDK install's package config calls `find_dependency(QuirewiseImage)`,
`find_dependency(QuirewisePixel)` and `find_dependency(QuirewiseIr)`, so those
prefixes must be discoverable at consumer configure time. A shared install
needs only the SDK prefix on `CMAKE_PREFIX_PATH`; runtime dependency lookup uses
the recorded `DT_RPATH`. See [API.md](API.md) and [ABI.md](ABI.md) for the
export/target details.

**Shared consumer link-time note.** The consumer link line for a shared SDK
names only `libquirewise_image_sdk.so`; the SDK's own dependencies are
`DT_NEEDED` of that library and are found at run time through its `DT_RPATH`.
GNU `ld`, however, also resolves the transitive shared dependencies of
`libquirewise_image.so` while linking the executable. If those dependency
libraries live in non-system prefix directories (as in an isolated install),
pass them to the link step, for example:

```bash
cmake -S tests/external_consumer -B build/consumer -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="<sdk-install-prefix>" \
  -DCMAKE_EXE_LINKER_FLAGS="-Wl,-rpath-link,<sdk-prefix>/lib:<image-ir-shared>/lib:<ir-shared>/lib:<baseline-shared>/lib"
```

`tests/scripts/verify_install.sh` adds this `-Wl,-rpath-link,...` flag for the
shared consumer configure. It is a link-time search path only: the resulting
executables and Dart's `DynamicLibrary.open` run with `LD_LIBRARY_PATH` unset
(verified). Alternatively, export the shared dependency library directories in
`LD_LIBRARY_PATH` in the shell that runs the consumer link.

## 4. Dart package, tests and CLI

Requirements: Dart SDK `^3.11.0` (tested 3.11.5 `linux_x64`), `dart pub get`
with `ffi`, `test`, `lints` available (network or a pre-populated `PUB_CACHE`),
and a **shared** native SDK build + its shared dependency prefixes (the loader
opens the `.so`/`.dll` at runtime).

```bash
cd bindings/dart
dart pub get
dart analyze                      # must print "No issues found!"
QWI_LIBRARY=/abs/path/libquirewise_image_sdk.so \
QWI_WRONG_LIBRARY=/abs/path/libquirewise_ir.so \
QWI_FAKE_WRONG_ABI=/abs/path/to/build/test-fakes/libqwi_fake_wrong_abi.so \
QWI_FAKE_WRONG_IDENTITY=/abs/path/to/build/test-fakes/libqwi_fake_wrong_identity.so \
QWI_EXPECT_SHA256=<optional expected sha256 of QWI_LIBRARY> \
  dart test -r expanded
```

* `QWI_LIBRARY`, `QWI_WRONG_LIBRARY`, `QWI_FAKE_WRONG_ABI` and
  `QWI_FAKE_WRONG_IDENTITY` are required; tests fail loudly if they are
  missing. The two fakes are built with the native test suite under
  `<build>/test-fakes/` and export only the identity probe symbols needed to
  prove the loader rejects a wrong ABI major and a wrong identity. The
  "wrong library" test uses a real non-SDK library (`libquirewise_ir.so`), not
  a fake. Nothing is skipped or mocked.
* `QWI_FIXTURE_DIR` defaults to `<repo>/tests/fixtures` through the runner
  script, or is discovered relative to `bindings/dart`.
* On a shared install with `DT_RPATH` the Dart tests pass with
  `LD_LIBRARY_PATH` unset (verified). If you relocated the `.so` away from its
  dependency paths, set `LD_LIBRARY_PATH` to the shared dependency `lib`
  directories or rebuild.
* `tests/scripts/run_dart_tests.sh` wraps `pub get --offline` (falling back to
  online), `dart analyze` and `dart test -r expanded` with the same environment
  variables; `DART=/abs/path/to/dart` overrides `dart` on `PATH`.

CLI and lessons (pure Dart, no Flutter):

```bash
cd examples/dart
dart pub get
dart run bin/qwi_editor.dart --lib /abs/path/libquirewise_image_sdk.so capabilities
dart run bin/qwi_editor.dart --lib /abs/path/libquirewise_image_sdk.so demo --out-dir out/demo
dart run bin/qwi_editor.dart --lib /abs/path/libquirewise_image_sdk.so \
  inspect ../../tests/fixtures/host-32x16.qwir
dart run bin/qwi_editor.dart --lib /abs/path/libquirewise_image_sdk.so \
  edit ../../tests/fixtures/transparent-2x2.png --duplicate-first --gray first \
  --out out/edited.png --ir out/edited.qwir --encoding text
dart run bin/qwi_editor.dart --lib /abs/path/libquirewise_image_sdk.so \
  edit ../../tests/fixtures/host-32x16.qwir --rotate 1 --scale 2/1 \
  --out out/edit.png --jpeg-out out/edit.jpg --ir out/edit.qwir
dart run bin/qwi_editor.dart --lib /abs/path/libquirewise_image_sdk.so \
  inspect ../../tests/fixtures/jpeg-rgb-4x3.jpg
dart run lessons/lesson_02_edit_shared_image.dart --lib /abs/path/libquirewise_image_sdk.so
dart run lessons/lesson_06_jpeg_and_transforms.dart --lib /abs/path/libquirewise_image_sdk.so
```

See [examples/dart/README.md](../examples/dart/README.md) and
[LESSONS.md](LESSONS.md). Use a shared native library for the CLI/lessons; the
Dart binding's loader accepts only an explicit file path (CLI `--lib` or
`QWI_LIBRARY`; there is no default name/search).

## 5. Windows (not verified in this round)

The source is portable C11/C++17 with CMake, `__declspec(dllexport)` /
`__declspec(dllimport)` macros, a Windows `.def` export list, `SOVERSION`-free
DLL naming and DLL-copying in the test helpers. Nothing was compiled or run on
Windows in this round, so treat all Windows statements as design intent, not
evidence. To attempt it you would need:

* MinGW-w64 GCC (or MSVC) + Ninja, and **Windows-flavoured** dependency
  prefixes: Quirewise Ir, Quirewise Pixel, baseline packages and a
  Windows-built Quirewise Image with `-DQUIREWISE_IMAGE_BUILD_IR_DIALECT=ON`.
  A Linux or pre-ImageIr Windows prefix cannot be reused.
* Configure the SDK with `-G Ninja -DCMAKE_PREFIX_PATH="<windows prefixes>"`,
  build, `ctest --test-dir build --output-on-failure`, install.
* For the Dart tests on Windows: `dart` ≥ 3.11 on `PATH`, and
  `QWI_LIBRARY=<...>/quirewise_image_sdk.dll`, the fake DLLs under
  `<build>/test-fakes/`, and a Windows `quirewise_ir.dll` as
  `QWI_WRONG_LIBRARY`. The DLL and its dependency DLLs must be findable at
  load time (same directory or `PATH`); Windows has no `DT_RPATH`.
* Legacy `cmd.exe`: the helper shell scripts target POSIX shells (Git Bash/WSL),
  not `cmd`.

## 6. Fixtures and regeneration

Committed fixtures live in `tests/fixtures/`. `python3 tests/tools/gen_fixtures.py`
(standard library only) regenerates the PNG/APNG binaries and the hand-written
`host-32x16.qwir` text fixture deterministically. `tests/tools/make_host_qwb.c`
is compiled against the installed `Quirewise::ImageIr` and `Quirewise::Ir`
packages (or built via the repository's CMake test helper target) to turn
`host-32x16.qwir` into `host-32x16.qwb`. Regenerating is not needed for a build
or test run; the files are committed.

The M3 JPEG fixtures (`jpeg-*.jpg`) are generated by
`python tests/tools/gen_jpeg_fixtures.py`, which uses **Pillow at development
time only** to produce the baseline/grey/EXIF/XMP/progressive JPEGs and
derives the malformed/truncated/corrupt variants from them with deterministic
byte edits. Pillow is not needed to configure, build, install or test the
product and is not linked into anything; the generated `.jpg` files are
committed. The malformed fixtures are deterministic transformations of the
same generated baseline and are reproduced by the same script.

## 7. Troubleshooting

| Symptom | Cause / action |
|---|---|
| Configure: could not find `QuirewiseImage` | Add the Image prefix to `CMAKE_PREFIX_PATH` or set `QuirewiseImage_DIR`; make sure it is the current Image built with `ImageIr` |
| Configure: `Quirewise::ImageIr` target missing / explicit FATAL_ERROR | You pointed at a baseline (pre-dialect) Image prefix; rebuild Image with `-DQUIREWISE_IMAGE_BUILD_IR_DIALECT=ON` and use that prefix |
| Static configure/link: missing `Quirewise::Pixel`/`Core`/`Png`/`Ir` | Include the baseline dependency prefix in `CMAKE_PREFIX_PATH` (same static/shared flavour) |
| Shared consumer cannot load `.so` / undefined dependency | Use the installed shared prefix built with its matching shared dependency prefixes (DT_RPATH records them); do not move only the `.so` to a machine with different paths |
| Dart: `QuirewiseLibraryLoadException` `file does not exist` | Pass a real explicit path via `--lib`/`QWI_LIBRARY`; there is no default search or fallback |
| Dart: `IncompatibleLibraryException` missing `qwi_abi_version` | You pointed at a non-SDK library (e.g. `libquirewise_ir.so`) or a stale/different SDK build; use the ABI 1 shared SDK `.so` |
| Dart: structure layout mismatch at load | Non-64-bit platform or a mismatched header; the binding refuses instead of mis-reading structures |
| `ctest` shared: dependency not found | Run from a configure made against the matching shared prefixes (CTest environment is set) or use the installed shared prefix where DT_RPATH applies |
| PNG/IR rejection | See the `detail` token and [CAPABILITIES.md](CAPABILITIES.md) / [QWIR.md](QWIR.md); rejection is deliberate for unsupported/corrupt input |
| JPEG open fails `jpeg.header` / `jpeg.decode` | Truncated/corrupt JPEG or a variant the linked Image JPEG decoder rejects; validate with a known-good JPEG (`jpeg-rgb-4x3.jpg`) |
| JPEG open fails `jpeg.unsupported` | The linked Image was built without a JPEG decoder; use a JPEG-capable Image prefix |
| JPEG encode fails `encode.jpeg.alpha_not_opaque` | The rendered canvas has a pixel with alpha != 255 (transparent pixels, a transparent gap, or zero instances). JPEG cannot carry alpha; composite/export as PNG instead. Nothing was flattened or dropped. |
| JPEG encode fails `encode.unsupported` | The linked Image was built without a JPEG encoder; use a JPEG-capable Image prefix |
| `crop.out_of_bounds` / `rotate.quarters` / `scale.ratio` | Invalid transform arguments; bounds are exact and never clamped (except scale's documented right/down origin clamp). See [API.md](API.md#10-m3-additions-transforms-jpeg-and-diagnostics) |
