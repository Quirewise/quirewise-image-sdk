# Quirewise Image SDK — pure-Dart CLI editor and lessons

A small pure-Dart package (`examples/dart`) that uses the `quirewise_image`
FFI package to edit image projects from the command line and to teach the SDK
through five runnable lessons. No Flutter, no plugins, no code generation.

```
examples/dart/
  pubspec.yaml            path dependency on ../../bindings/dart
  bin/qwi_editor.dart     CLI editor: capabilities | inspect | edit | demo
  lessons/lesson_01_verify_runtime.dart
  lessons/lesson_02_edit_shared_image.dart
  lessons/lesson_03_projects_and_ir.dart
  lessons/lesson_04_png_transparency.dart
  lessons/lesson_05_errors_and_limits.dart
```

The guided English text for the lessons is [`docs/LESSONS.md`](../../docs/LESSONS.md).

## Setup

1. Build/install the **shared** native SDK (see
   [`docs/BUILDING.md`](../../docs/BUILDING.md)); the loader needs a shared
   library (`.so` / `.dll`), not the static archive.
2. Dart ≥ 3.11 (`dart --version`; tested 3.11.5 `linux_x64`).
3. In this directory: `dart pub get` (uses the cached/online `ffi`, `test`,
   `lints` packages; the local `quirewise_image` path dependency is resolved
   from the checkout).

Every command takes the native library path **explicitly** via `--lib <path>`
(the CLI also accepts `QWI_LIBRARY`; lessons accept `--lib` or `QWI_LIBRARY`).
There is no default library name, no search and no fallback: a wrong/missing
path is reported, never silently replaced.

```bash
export QWI_LIBRARY=/abs/path/to/libquirewise_image_sdk.so   # convenience
```

## CLI: `bin/qwi_editor.dart`

```
dart run bin/qwi_editor.dart --lib <native-library> <command> [options]
```

| Command | What it does |
|---|---|
| `capabilities` | Prints library path, identity, ABI major, release version, SHA-256 and the 12 capability ids. |
| `inspect <file>` | Detects content from bytes (PNG signature → `openBytes`; leading `qwir` → `openIr(text)`; else `openIr(binary)`), prints canvas size and each instance (`id -> resource at (x,y), order n`), and renders once. |
| `edit <file> [options]` | Opens a PNG/QWIR/QWB project, applies the requested edits, prints the resulting instances and can write the rendered PNG and/or a self-contained project. |
| `demo [--out-dir <dir>]` | Runs the shared-image acceptance sequence (fromRgba → duplicate → snapshot → grayscale → snapshot → save/reopen both encodings → PNG flatten round trip → undo) with `PASS` checks; optionally writes the artifacts. |
| `help` | Usage summary. |

### `edit` options

| Option | Meaning |
|---|---|
| `--out <file.png>` | Write the final rendered canvas as a static 8-bit RGBA PNG. |
| `--ir <file>` | Write the final project as self-contained QWIR text or QWB binary. |
| `--encoding text\|binary` | Encoding for `--ir` (default `text`). |
| `--duplicate-first` | Duplicate the `"first"` instance to its right: `duplicate("first", x: canvasWidth, y: 0)`; the canvas grows right, the clone shares the `"source"` resource. |
| `--gray <instance-id>` | Apply `ImageOperation.grayscale` to that instance only. |
| `--undo` | Undo the last edit before rendering/exporting. |

Flags apply in this fixed order: duplicate-first → grayscale → undo. Parent
directories of output files are created as needed. Errors are printed to
stderr as `error: <code>: <message> [<detail>]` with a non-zero exit code; a
format argument error exits 2.

### Examples

```bash
# identity / capabilities
dart run bin/qwi_editor.dart --lib "$QWI_LIBRARY" capabilities

# inspect the host text fixture (two placements sharing "source", 32x16)
dart run bin/qwi_editor.dart --lib "$QWI_LIBRARY" inspect ../../tests/fixtures/host-32x16.qwir

# edit a transparent 2x2 PNG: append a duplicate of "first" to its right,
# grayscale only "first", write PNG + QWIR text
dart run bin/qwi_editor.dart --lib "$QWI_LIBRARY" \
  edit ../../tests/fixtures/transparent-2x2.png --duplicate-first --gray first \
  --out out/edited.png --ir out/edited.qwir --encoding text
# result: canvas 4x2; first -> first-gray at (0,0) order 0; second -> source at (2,0) order 1

# reopen the saved project (self-contained; no dependency on the PNG)
dart run bin/qwi_editor.dart --lib "$QWI_LIBRARY" inspect out/edited.qwir

# full demo, writing artifacts
dart run bin/qwi_editor.dart --lib "$QWI_LIBRARY" demo --out-dir out/demo
```

`demo --out-dir out/demo` writes `original-2x1.png`, `edited-2x1.png`,
`edited.qwir`, `edited.qwb`, `flat-2x1.png` and `undone-2x1.png`, and prints
`PASS` lines for sharing, selective rebinding, both IR encodings, PNG
flattening, undo/old-snapshot immutability, ending with
`demo: OK (ABI 1, 0.1.0)`.

## Lessons

| Lesson | File | Teaches |
|---|---|---|
| 1 | `lessons/lesson_01_verify_runtime.dart` | Explicit-path loading; identity, ABI, SHA-256 and capabilities; why a wrong library is rejected. |
| 2 | `lessons/lesson_02_edit_shared_image.dart` | fromRgba, duplicate with shared resource, grayscale selective rebinding, immutable old/new snapshots, undo restoring sharing. |
| 3 | `lessons/lesson_03_projects_and_ir.dart` | QWIR text/QWB project save/reopen: ids, sharing, distinct bindings, self-contained payload, deterministic re-save, further edits after reopen. |
| 4 | `lessons/lesson_04_png_transparency.dart` | Lossless static 8-bit RGBA PNG output; straight alpha (RGB under A=0) preserved; tight rows. |
| 5 | `lessons/lesson_05_errors_and_limits.dart` | Explicit loader/native errors and detail tokens, wrong-library rejection, JPEG unsupported, empty-undo state, closed handles, limits. |

Run any lesson with:

```bash
dart run lessons/lesson_02_edit_shared_image.dart --lib "$QWI_LIBRARY"
```

Lesson 5 additionally accepts `--wrong-lib <non-SDK-shared-library>` (for
example the shared `libquirewise_ir.so`; falls back to `QWI_WRONG_LIBRARY` if
set) to demonstrate wrong-library rejection; without it that one check is
skipped with a printed note. Every lesson prints `PASS ...` lines and ends with
`Lesson N OK: ...`; a failed check throws and exits non-zero.

## Notes and limitations

* The CLI detects content from bytes only: PNG signature, then QWIR text prefix
  `qwir`, otherwise QWB binary. It does not consult file extensions.
* PNG input flattens to one instance (`first` → `source`); `--duplicate-first`
  on a PNG duplicates that single instance to the right, doubling the canvas
  width. IR input keeps its instances, sharing and ids; `--gray` names an
  existing instance.
* Only the ABI 1 feature set is exposed: straight RGBA8, static 8-bit PNG,
  QWIR/QWB image projects, immutable snapshots, duplicate, grayscale, undo,
  render, lossless PNG encode. JPEG, animation, scaling/cropping and blending
  are not available; the CLI never substitutes another format.
* A single runtime/context is single-threaded; these tools call it from one
  isolate. Native calls are synchronous inside `Future`-returning methods.
* The CLI/lessons do file I/O with `dart:io`; the SDK itself only consumes and
  produces bytes.
* This example package is not published; its only dependency is the local
  `quirewise_image` path (plus `lints` for development).
