# Third-party components, dependency boundary and licence facts

This product repository is MIT-licensed (see [LICENSE](../LICENSE)). It does
**not** vendor its Quirewise dependencies: they are built and installed
separately as CMake packages and linked at build time.

## Dependency boundary

| Dependency | Role in this SDK | Direct? | Linked/needed in shared build |
|---|---|---|---|
| `Quirewise::Image` (`libraries/quirewise-image`, 0.10.0) | PNG **and JPEG** pixel decode/encode through the public `quirewise/image/pixels.h` API (`qwimage_pixels_decode_ex`, `qwimage_pixels_encode_ex`, RGB24/GRAY8, `QWIMAGE_ENCODE_JPEG`) | yes | `libquirewise_image.so` |
| `Quirewise::ImageIr` (optional target of the same Image package; requires `QUIREWISE_IMAGE_BUILD_IR_DIALECT=ON`) | `qwir_image_register_dialect()` and the `org.quirewise.image` v1 type declarations when saving/opening QWIR/QWB | yes (part of the Image package) | `libquirewise_image_ir.so` |
| `Quirewise::Pixel` (`libraries/quirewise-pixel`, ABI 1) | Direct dependency in the link set; ABI 1 grayscale uses the same documented integer luma rule directly and references no Pixel symbol | yes | in link set; dropped from `DT_NEEDED` by `--as-needed` because unused |
| `Quirewise::Ir` (`libraries/quirewise-ir`, prototype 0.1.0, ABI 1) | `QwirContext`/`QwirSnapshot`/transactions and the QWIR text + QWB binary codecs | yes | `libquirewise_ir.so` |
| `Quirewise::Png`, `Quirewise::Jpeg` (`libquirewise_jpeg.so`) and other Image dependencies (Core, Types, Deflate, Lzma, Ccitt, Bzip2, Jp2, Tiff, Webp, Jxl, Heif, …) | Transitive dependencies of `Quirewise::Image`; PNG and JPEG codecs used by Image for our encode/decode | transitive only | loaded transitively through `libquirewise_image.so` |
| PDF, PDF SDK, CLI (`quirewise-pdf`, `quirewise-pdf-sdk`, `quirewise-cli`) | none — no include, link dependency, runtime call or symbol | **no** | **not present** |

Verification of the boundary (Linux shared build, ABI 1): `readelf -d
libquirewise_image_sdk.so` shows exactly these `NEEDED` entries:
`libquirewise_image.so`, `libquirewise_image_ir.so`, `libquirewise_ir.so`,
`libc.so.6`, `ld-linux-x86-64.so.2`. `nm -D --defined-only` lists exactly the
34 public `qwi_*` symbols; no upstream symbol is re-exported. There is no
`pdf`, `qwv` or CLI dependency in the link line or `DT_NEEDED` list. The
Dart binding depends only on the Dart package `ffi` at runtime (and `test`,
`lints` for development); Flutter is not a dependency.

The native public header includes no upstream header: it uses only
`<stddef.h>` and `<stdint.h>`. The native CMake configure requires a
`QuirewiseImage` package whose `Quirewise::ImageIr` target exists; a baseline
Image prefix that predates the dialect target is rejected with an explicit
`FATAL_ERROR` naming the missing target.

## License facts for upstream components

These are facts read from the dependency repositories at verification time;
they are not a legal opinion.

| Component | Licence evidence |
|---|---|
| `libraries/quirewise-image` (Image, 0.10.0) | `LICENSE`: MIT ("Copyright (c) 2026 Quirewise contributors"). The optional `ImageIr` target is source added in the same repository (`include/quirewise/image/image_ir.h`, `src/ir/image_ir.c`) and is covered by that repository's MIT `LICENSE`. |
| `libraries/quirewise-pixel` (Pixel 1.0.0, ABI 1) | `LICENSE`: MIT. |
| `libraries/quirewise-png` | `LICENSE`: MIT. |
| `libraries/quirewise-core`, `quirewise-types`, `quirewise-deflate` (inspected transitive packages) | Each has an MIT `LICENSE`. |
| `libraries/quirewise-ir` (IR prototype 0.1.0, ABI 1) | **No LICENSE file.** Its `README.md` states: "This is an internal local prototype. No licence is granted or implied for" the prototype, and "Remote publishing and a distribution licence require a separate decision; no licence is granted by this prototype." |

### Quirewise IR licensing note (important)

This SDK links `Quirewise::Ir`, uses its QWIR/QWB codecs and therefore depends
on that prototype. **No licence is granted for Quirewise IR**, and nothing in
this repository's MIT `LICENSE` or `NOTICE` should be read as granting rights
to it. Redistribution, publication, external delivery or packaging of binaries
or source built from this repository is **not cleared** while the Quirewise IR
licence decision is pending. Treat this repository and its build products as an
internal local candidate. If the product is to be distributed, the IR
licence must be resolved first (for example by a separate decision on
`libraries/quirewise-ir`), and the `NOTICE`/`THIRD-PARTY` facts re-verified.

## Dart packages

`bindings/dart/pubspec.yaml` declares:

* `ffi` (runtime dependency, resolved to 2.2.0 in the tested run) — BSD-3-Clause.
* `test` (dev), `lints` (dev) and their transitive packages — BSD-3-Clause
  (some MIT/BSD transitive packages), fetched by `dart pub get` from pub.dev.

They are not vendored in this repository. The `examples/dart` package depends
on `quirewise_image` by path and `lints` for development only. No Flutter or
third-party native codec is a Dart dependency.

## Test fixtures and sample data

No third-party sample files are included (all images are synthetic patterns
created for these tests). Fixtures under `tests/fixtures/` are original:

* PNG/APNG binaries and the hand-written host QWIR text fixture
  (`host-32x16.qwir`) are generated by `tests/tools/gen_fixtures.py` using only
  the Python standard library (`struct`, `zlib`, `binascii`).
* `host-32x16.qwb` is produced from `host-32x16.qwir` by
  `tests/tools/make_host_qwb.c` using only the public `Quirewise::ImageIr`
  dialect and IR text/binary codecs; the helper is in the repository so the
  binary fixture is reproducible.
* The M3 JPEG fixtures (`jpeg-*.jpg`, 13 files) are produced at development
  time by `tests/tools/gen_jpeg_fixtures.py`, which imports **Pillow 12.3.0**
  to encode the baseline pattern / grey / solid-red / EXIF-orientation /
  XMP / progressive JPEGs and then derives the truncated, zero-dimension,
  bad-precision, SOI-only and corrupt-scan fixtures by deterministic byte
  edits. Pillow is a **fixture-generation tool only**: it is not a build,
  install, runtime or test-time dependency of the SDK or Dart package, and it
  is not linked or shipped. Pillow is distributed under the MIT-CMU (HPND)
  licence; the generated JPEGs are committed, and no Pillow source or sample
  image is vendored here.
* C and Dart tests also construct rasters and malformed documents in code.

## Build-time tooling

CMake ≥ 3.21, a C11/C++17 compiler, the workspace's installed Quirewise CMake
packages, and (for the Dart tests) the Dart SDK ≥ 3.11 and a pub cache/network
for `ffi`/`test`/`lints`. Python is needed only to regenerate fixtures, not to
build or test; the JPEG generator additionally needs Pillow, while the
PNG/QWIR generator uses only the standard library.
