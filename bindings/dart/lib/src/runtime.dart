// High-level Dart value API for the Quirewise Image SDK.
//
// The shapes of QuirewiseImage / ImageProject / ImageSnapshot, IrEncoding,
// ImageOutput, ImageOperation, Instance and Raster follow
// the public Dart contract.  No native pointer is
// exposed: callers work with Dart strings, records and Uint8List values only.
//
// Concurrency/lifetime notes (ABI 1, package 0.5.0):
//   * The native calls run on the calling isolate and are wrapped in Future
//     so callers can await them; they are not yet offloaded to a worker
//     isolate.  Do not call methods of the same runtime concurrently from
//     multiple isolates (a native context is single-threaded).
//   * Inputs are copied before an asynchronous call returns to the caller.
//     Outputs are Dart-owned Uint8List copies; native buffers are released
//     immediately after the copy.
//   * close() is idempotent.  Closing a project keeps already-taken snapshots
//     readable until their own close().  Closing the runtime closes all
//     projects and snapshots it tracks and releases the native context.
//   * Calling a method on a closed runtime/project/snapshot throws an
//     ImageSdkException with code ImageFailure.closed.
import 'dart:ffi';
import 'dart:typed_data';

import 'browse.dart';
import 'constants.dart';
import 'errors.dart';
import 'ffi_bindings.dart';
import 'owned.dart';
import 'jobs.dart';
import 'limits.dart';
import 'timeline.dart';
import 'view.dart';

/// The Dart contract: an instance as exposed by [ImageSnapshot.instances].
/// `id` and `resource` are project-local identities; `resource` equality means
/// the two instances share the same immutable resource object.
typedef Instance = ({String id, String resource, int x, int y});

/// The Dart contract: a straight (non-premultiplied) RGBA8 raster, rows top-down,
/// tightly packed (width * height * 4 bytes, no row padding).
typedef Raster = ({int width, int height, Uint8List rgba});

/// Project interchange encoding accepted by openIr/saveIr.
enum IrEncoding { text, binary }

/// Output targets accepted by [ImageSnapshot.encode].
///
/// * [png]: lossless static 8-bit RGBA PNG (any alpha allowed).
/// * [jpeg]: lossy JPEG encoded through Image's public pixels API (RGB input,
///   the codec's built-in quality/subsampling; no quality control).  JPEG has
///   no alpha, so the snapshot's rendered canvas must be fully opaque: every
///   pixel alpha must be 255.  If any pixel has alpha != 255, encode fails
///   with [ImageFailure.fidelityLoss] (detail `encode.jpeg.alpha_not_opaque`)
///   and writes nothing; alpha is never dropped, flattened onto a background
///   or premultiplied, and PNG is never substituted.  The output carries no
///   EXIF/ICC/XMP/COM metadata and no EXIF orientation; it is encoded in the
///   canvas's existing top-down orientation.  See
///   [QuirewiseImageRuntime.encodeDiagnostics].
enum ImageOutput { png, jpeg }

/// Edit operations accepted by [ImageProject.apply].  ABI 1 implements
/// grayscale with the exact integer rule (77R + 150G + 29B + 128) >> 8 and
/// alpha preserved.
enum ImageOperation { grayscale }

/// Where a project state's pixels came from (mirrors QwiSourceFormat).
/// Provenance is recorded when a project is opened/created and travels with
/// the state through edits, undo, crop, rotate and scale; it is not
/// serialised into QWIR/QWB, so reopening a saved project reports [irText] or
/// [irBinary].
enum ImageSource { rgba8, png, jpeg, irText, irBinary }

/// Provenance, loss, metadata/orientation and opacity facts for a snapshot
/// (mirrors QwiSnapshotDiagnostics).  Use [ImageSnapshot.diagnostics].
final class SnapshotDiagnostics {
  const SnapshotDiagnostics({
    required this.source,
    required this.lossySource,
    required this.metadataDiscarded,
    required this.exifOrientationPresent,
    required this.exifOrientation,
    required this.opaque,
  });

  /// How the state was opened/created (see [ImageSource]).
  final ImageSource source;

  /// Pixels came from a lossy decode (JPEG).  Stays true across edits of that
  /// project; an IR reopen reports [ImageSource.irText]/[ImageSource.irBinary]
  /// and `lossySource == false`.
  final bool lossySource;

  /// Input carried JPEG APP1..APP15 or COM metadata (EXIF, XMP, ICC, ...) that
  /// the project does not represent; it was ignored.
  final bool metadataDiscarded;

  /// EXIF Orientation tag is present with a value in 2..8 (would require a
  /// transform).  The pixels are NOT rotated: qwi_open_bytes never applies
  /// EXIF orientation.
  final bool exifOrientationPresent;

  /// Raw EXIF Orientation tag value 0..8 (0 absent/unreadable); never applied.
  final int exifOrientation;

  /// Every pixel of the current rendered canvas has alpha 255.  False for any
  /// alpha != 255, including uncovered transparent canvas pixels.  This is
  /// exactly the precondition for JPEG export.
  final bool opaque;

  @override
  String toString() => 'SnapshotDiagnostics(source: ${source.name}, '
      'lossySource: $lossySource, metadataDiscarded: $metadataDiscarded, '
      'exifOrientationPresent: $exifOrientationPresent, '
      'exifOrientation: $exifOrientation, opaque: $opaque)';
}

/// Target policy facts for [ImageSnapshot.encode] (mirrors
/// QwiEncodeDiagnostics).  Stateless; use
/// [QuirewiseImageRuntime.encodeDiagnostics].
final class EncodeDiagnostics {
  const EncodeDiagnostics({
    required this.target,
    required this.lossy,
    required this.requiresOpaque,
    required this.metadataFree,
    required this.orientationIgnored,
  });

  final ImageOutput target;

  /// Target is lossy (JPEG).  PNG is lossless.
  final bool lossy;

  /// Every rendered alpha must be 255 or encode fails with
  /// [ImageFailure.fidelityLoss] (JPEG only).
  final bool requiresOpaque;

  /// Output carries no EXIF/ICC/XMP/COM metadata (PNG: only IHDR/IDAT/IEND;
  /// JPEG: the codec's JFIF APP0 plus frame/coding segments).
  final bool metadataFree;

  /// EXIF orientation is neither applied to pixels nor written to the output.
  final bool orientationIgnored;

  @override
  String toString() => 'EncodeDiagnostics(target: ${target.name}, lossy: $lossy, '
      'requiresOpaque: $requiresOpaque, metadataFree: $metadataFree, '
      'orientationIgnored: $orientationIgnored)';
}

/// A richer view of an instance including its ascending, unique paint order.
/// [ImageSnapshot.instances] returns the Dart contract's record form without
/// `order`; [ImageSnapshot.instanceDetails] returns this form.
final class ImageInstance {
  const ImageInstance({
    required this.id,
    required this.resource,
    required this.x,
    required this.y,
    required this.order,
  });

  final String id;
  final String resource;
  final int x;
  final int y;
  final int order;

  Instance toContractInstance() => (id: id, resource: resource, x: x, y: y);

  @override
  String toString() => 'ImageInstance(id: $id, resource: $resource, x: $x, y: $y, '
      'order: $order)';
}

/// The Dart contract interface: an open image runtime.
abstract interface class QuirewiseImage {
  Future<ImagePreview> openPreview(Uint8List encoded, {int cacheBytes = 0});
  Future<ImageProject> openBytes(Uint8List encoded);
  Future<ImageProject> fromRgba(Raster pixels);
  Future<ImageProject> openIr(Uint8List bytes, IrEncoding encoding);
  Future<void> close();
}

/// The Dart contract interface: a mutable project.  Every edit is an atomic
/// transaction that publishes a new immutable snapshot state; existing
/// snapshots never change.
abstract interface class ImageProject {
  Future<ImageSnapshot> snapshot();

  /// Crop the canvas to [x, x+width) x [y, y+height) in current pixel
  /// coordinates (origin top-left, integer pixel edges; no filtering or
  /// anti-aliasing).
  ///
  /// Placements wholly inside keep their binding; those wholly outside are
  /// dropped; a placement straddling an edge is clipped and rebound to a new
  /// resource holding the intersected sub-rectangle (placements sharing one
  /// old resource and the same sub-rectangle share one new resource).  The
  /// canvas may end up with zero instances and transparent pixels.
  ///
  /// Negative origin or zero width/height fails with [ImageFailure.outOfRange]
  /// (detail `crop.region`); a rectangle extending beyond the canvas (or
  /// coordinates that do not fit signed 64-bit) fails with
  /// [ImageFailure.outOfRange] (detail `crop.out_of_bounds`) and is never
  /// clamped.  On success a new immutable state is published and the previous
  /// state is undoable.  On failure the project, undo history and existing
  /// snapshots are unchanged.
  Future<void> crop({required int x, required int y, required int width, required int height});

  /// Rotate the whole canvas clockwise by `quarterTurns * 90` degrees, where
  /// `quarterTurns` is 1 (90 CW), 2 (180) or 3 (270 CW).  Every pixel byte
  /// (including alpha) moves exactly: new local `(nx, ny)` samples the old
  /// resource at `(x = ny, y = h - 1 - nx)` for 1, `(w - 1 - nx, h - 1 - ny)`
  /// for 2 and `(x = w - 1 - ny, y = nx)` for 3; canvas and resource
  /// dimensions swap for 1 and 3.  Sharing and distinct bindings are
  /// preserved (resource ids stay the same for the rotated resources).
  ///
  /// Any other value, including 0, fails with [ImageFailure.outOfRange]
  /// (detail `rotate.quarters`).  Atomic and undoable like [crop].
  Future<void> rotate({required int quarterTurns});

  /// Rotate the whole canvas clockwise by an arbitrary finite angle.
  ///
  /// Exact multiples of 90 degrees route to the lossless quarter-turn path
  /// (0 mod 360 is a no-op without an undo revision); other angles resample
  /// through Image/ImgProc with the symmetric bounding box, transparent
  /// corners and rotated placement centres.  [sampleMode] is one of
  /// [qwiRotateSampleNearest], [qwiRotateSampleBilinear] (default) or
  /// [qwiRotateSampleArea].  Non-finite angles report
  /// [ImageFailure.outOfRange] (detail `rotate.angle`); failures leave the
  /// project, history and snapshots unchanged.
  Future<void> rotateAngle({required double angleDegrees, int sampleMode = 2});

  /// Scale the whole canvas and every resource by the exact rational factor
  /// `numerator / denominator` (both positive; need not be reduced) with
  /// nearest-neighbour sampling.
  ///
  /// Dimensions use `max(1, floor((v * numerator + denominator ~/ 2) /
  /// denominator))` (nearest, ties up).  Destination index `d` samples source
  /// `min(v - 1, floor(((2*d + 1) * denominator) / (2 * numerator)))`, i.e.
  /// the source pixel containing the destination pixel's centre (integer
  /// upscales replicate pixels; e.g. 16 -> 4 samples 2, 6, 10, 14).
  /// Placements keep id, order and resource binding; their origin is
  /// `floor((origin * numerator + denominator ~/ 2) / denominator)`, clamped
  /// right/down only so `origin + scaled resource size <= canvas size`.
  /// Sharing and distinct bindings are preserved (resource ids stay the same).
  ///
  /// A zero numerator or denominator fails with [ImageFailure.outOfRange]
  /// (detail `scale.ratio`).  Derived dimensions above the context limits
  /// fail with [ImageFailure.tooLarge] (`limit.dimension` / `limit.pixels`)
  /// before anything is allocated or published.  Atomic and undoable like
  /// [crop].
  Future<void> scale({required int numerator, required int denominator});

  /// Clones the placement [instance] at (x, y) bound to the same resource
  /// object.  The canvas grows to the right/down when needed.  Returns the new
  /// instance id.  Negative offsets fail with ImageFailure.outOfRange.
  Future<String> duplicate(String instance, {required int x, required int y});

  /// Applies [operation] to [instance] only and records undo history.  For
  /// grayscale, only the selected instance is rebound to a new resource;
  /// instances that shared the previous resource remain shared on it.
  Future<void> apply(String instance, ImageOperation operation);

  /// Restores the previous state including its resource bindings and sharing.
  /// Empty history fails with ImageFailure.state.
  Future<void> undo();

  /// Idempotent; snapshots already taken stay readable until closed.
  Future<void> close();
}

/// The Dart contract interface: an immutable captured state.
abstract interface class ImageSnapshot {
  /// Instances in ascending paint order, as the Dart contract records (no order).
  List<Instance> get instances;

  /// Instances in ascending paint order with their explicit `order` value.
  List<ImageInstance> get instanceDetails;

  /// Provenance, metadata/orientation, loss and opacity diagnostics for this
  /// snapshot (immutable; repeated calls agree).  Throws
  /// [ImageFailure.closed] after close().
  Future<SnapshotDiagnostics> diagnostics();

  /// Renders straight RGBA8, top-down, tightly packed, no row padding.
  Future<Raster> render();

  /// Copies only placements intersecting the requested canvas rectangle.
  Future<Raster> renderRegion({required int x, required int y,
      required int width, required int height});

  /// Encodes the rendered canvas.  PNG is lossless static 8-bit RGBA;
  /// ImageOutput.jpeg is lossy and allowed only when every rendered pixel is
  /// opaque (alpha == 255); otherwise it fails with ImageFailure.fidelityLoss
  /// and writes nothing (see [ImageOutput]).
  Future<Uint8List> encode(ImageOutput target);

  /// Serialises a self-contained QWIR text or QWB binary project preserving
  /// instances, resource ids, sharing, bindings and pixel bytes.
  Future<Uint8List> saveIr(IrEncoding encoding);

  /// Idempotent; releases the native snapshot.  After close, other methods
  /// throw ImageFailure.closed.
  Future<void> close();
}

int _irEncodingCode(IrEncoding encoding) => switch (encoding) {
      IrEncoding.text => qwiIrText,
      IrEncoding.binary => qwiIrBinary,
    };

int _outputCode(ImageOutput output) => switch (output) {
      ImageOutput.png => qwiOutputPng,
      ImageOutput.jpeg => qwiOutputJpeg,
    };

int _operationCode(ImageOperation operation) => switch (operation) {
      ImageOperation.grayscale => qwiOperationGrayscale,
    };

const int _int64Min = -9223372036854775808;
const int _int64Max = 9223372036854775807;
const int _u32Max = 4294967295;

Never _rangeFailure(String operation, String detail, String message) {
  throw ImageSdkError(
    code: ImageFailure.outOfRange,
    operation: operation,
    message: message,
    detail: detail,
    status: qwiEOutOfRange,
    statusName: 'out_of_range',
  );
}

/// The concrete runtime: loads a native library from an explicit path, checks
/// ABI identity/layout, and owns one native context.
///
/// Typical use:
/// ```dart
/// final runtime = QuirewiseImageRuntime.load(libraryPath: '/path/to/libquirewise_image_sdk.so');
/// try {
///   final project = await runtime.openBytes(pngBytes);
///   ...
/// } finally {
///   await runtime.close();
/// }
/// ```
/// See [QuirewiseImage] for the public Dart contract interface it implements.
class QuirewiseImageRuntime implements QuirewiseImage {
  QuirewiseImageRuntime._(this._native);

  final QuirewiseNativeLibrary _native;

  /// Native library handle used by the additive precision/metadata/APNG
  /// bindings (qwi_precision.h).  Not part of the public Dart value API.
  QuirewiseNativeLibrary get nativeBindings => _native;

  final Set<_QwiImageProject> _projects = <_QwiImageProject>{};
  final Set<_QwiImageSnapshot> _snapshots = <_QwiImageSnapshot>{};
  final Set<ImageInput> _inputs = <ImageInput>{};
  final Set<ImageView> _views = <ImageView>{};
  final Set<ImageCache> _caches = <ImageCache>{};
  final Set<ImageExecutor> _executors = <ImageExecutor>{};
  final Set<ImageTimeline> _timelines = <ImageTimeline>{};
  bool _closed = false;

  /// Load the native library at the explicit [libraryPath] and create a
  /// context with [limits].
  ///
  /// Throws [QuirewiseLibraryLoadException] (code io) when the explicit file
  /// cannot be opened, [QuirewiseIncompatibleLibraryException] (code
  /// incompatibleLibrary) for a missing identity symbol, wrong ABI major,
  /// wrong identity string, missing required symbol or structure layout
  /// mismatch, or [ImageSdkError] when the context limits are rejected.
  /// There is no fallback to another path or library.
  static QuirewiseImageRuntime load({
    required String libraryPath,
    QuirewiseImageLimits limits = const QuirewiseImageLimits(),
  }) {
    final QuirewiseNativeLibrary native = QuirewiseNativeLibrary.load(
      libraryPath: libraryPath,
      limits: limits,
    );
    return QuirewiseImageRuntime._(native);
  }

  /// Absolute path of the native library that was explicitly loaded.
  String get libraryPath => _native.libraryPath;

  /// Lower-case hex SHA-256 of the loaded native library file.
  String get librarySha256 => _native.librarySha256;

  /// Identity reported by the native library: always "quirewise_image_sdk".
  String get libraryId => _native.identity;

  /// Native ABI major (1 for this package).
  int get abiVersion => _native.abiVersion;

  /// Native release version reported by qwi_abi_check() (e.g. "0.2.0").
  String get versionString => _native.versionString;

  /// True once [close] has run.
  bool get isClosed => _closed;

  /// Static capability ids published by the native library.  Only features
  /// implemented and tested in this build are listed; absence means "not
  /// supported in ABI 1".  A fresh unmodifiable list is returned per call.
  List<String> get capabilities => _native.capabilities();

  /// Stateless facts about what [ImageSnapshot.encode] does for [target]:
  /// whether the target is lossy, whether it requires opaque pixels, whether
  /// it writes metadata, and that EXIF orientation is ignored.  Does not use
  /// or close the native context, so it may be called at any time.
  EncodeDiagnostics encodeDiagnostics(ImageOutput target) {
    final ({int format, int flags}) raw =
        _native.encodeDiagnostics(_outputCode(target));
    final int flags = raw.flags;
    return EncodeDiagnostics(
      target: target,
      lossy: (flags & qwiEncodeInfoLossy) != 0,
      requiresOpaque: (flags & qwiEncodeInfoRequiresOpaque) != 0,
      metadataFree: (flags & qwiEncodeInfoMetadataFree) != 0,
      orientationIgnored: (flags & qwiEncodeInfoOrientationIgnored) != 0,
    );
  }

  void _ensureOpen(String operation) {
    if (_closed) {
      throw ImageSdkError.closed(operation, 'the image runtime');
    }
  }

  /// Opens an indexed, read-only preview without decoding a default frame.
  /// Cache size is in decoded bytes. Zero disables retention.
  @override
  Future<ImagePreview> openPreview(Uint8List encoded, {int cacheBytes = 0}) async {
    _ensureOpen('openPreview');
    RangeError.checkNotNegative(cacheBytes, 'cacheBytes');
    final (handle, count) = _native.openPreview(encoded, cacheBytes);
    return ImagePreview._(this, handle, count);
  }

  // -------------------------------------------------------------------------
  // M6 read-only browse surface (qwi_browse.h).  Requires a library built
  // with the appended browse symbols; a pre-M6 library still loads and every
  // pre-M6 method keeps working, while these methods throw
  // ImageFailure.unsupported / detail "capability.missing".
  // -------------------------------------------------------------------------

  /// Classifies [encoded] content without decoding pixels: returns the
  /// verdict (unknown / supported / knownUnsupported / corrupt) and the
  /// parse-only facts in one [ImageSourceInfo].  The native call is
  /// `qwi_probe_bytes`; it always reports a classification (also for
  /// malformed input) and never allocates pixel rasters.
  Future<ImageSourceInfo> probe(Uint8List encoded) async {
    _ensureOpen('probe');
    return _native.probeBytes(encoded);
  }

  /// Opens a read-only browse source over a copied [encoded] input
  /// (`qwi_source_open_bytes`).  The bytes are copied before this Future
  /// returns control to the caller.  Only supported content opens; unknown,
  /// known-unsupported or corrupt input throws [ImageSdkException]
  /// (`unsupported`/`malformed`) with the stable `probe.*` detail.
  Future<ImageInput> openInput(Uint8List encoded) async {
    _ensureOpen('openInput');
    final Pointer<QwiSource> pointer = _native.openSourceBytes(encoded);
    final ImageInput input = ImageInput._(this, pointer);
    _inputs.add(input);
    return input;
  }

  /// Opens a read-only browse source backed by a positional reader
  /// (`qwi_source_open_readat`).  [readAt] is called synchronously on the
  /// calling isolate with the logical [offset] and a destination buffer to
  /// fill; it returns the number of bytes supplied (`0..destination.length`).
  /// A short read inside the declared range is a native IO/corrupt error.
  ///
  /// The reader closure and its native callback stay alive until the returned
  /// [ImageInput] is closed (or the runtime closes).  A reader-backed source is
  /// not shareable with `shareTo` (native `source.not_shareable`).
  Future<ImageInput> openInputReadAt({
    required int totalSize,
    required ImageReadAt readAt,
  }) async {
    _ensureOpen('openInputReadAt');
    RangeError.checkNotNegative(totalSize, 'totalSize');
    final NativeCallable<QwiReadAtC> callable =
        NativeCallable<QwiReadAtC>.isolateLocal(
      (Pointer<Void> user, int offset, Pointer<Uint8> destination, int size) {
        try {
          final Uint8List buffer = destination.asTypedList(size);
          final int written = readAt(offset, buffer);
          if (written <= 0) return 0;
          return written > size ? size : written;
        } catch (_) {
          return 0;
        }
      },
      exceptionalReturn: 0,
    );
    try {
      final Pointer<QwiSource> pointer =
          _native.openSourceReadAt(totalSize, callable.nativeFunction, nullptr);
      final ImageInput input = ImageInput._(this, pointer, readAt: callable);
      _inputs.add(input);
      return input;
    } catch (_) {
      callable.close();
      rethrow;
    }
  }

  /// Opens a read-only browse source from a UTF-8 file path using the native
  /// path reader (`qwi_source_open_path`, M7).  The native library opens the
  /// file and reads it positionally on whatever thread the call runs on
  /// (Windows CreateFileW/OVERLAPPED, Linux pread), so — unlike
  /// [openInputReadAt], whose Dart callback is isolate-local — a path source
  /// is safe to render from executor worker threads and in
  /// [QuirewiseBrowseSession.openInputFile].
  ///
  /// The file is closed when the returned [ImageInput] (or the runtime) is
  /// closed; it is never copied whole and no bytes are preloaded by this
  /// wrapper.  A missing/unopenable path fails with [ImageFailure.notFound] /
  /// `input.open_file`; an empty file with [ImageFailure.malformed] /
  /// `input.empty`; a file above the browse source cap with
  /// [ImageFailure.tooLarge] / `budget.source`.  Reader counters are available
  /// from [ImageInput.readerStats].
  Future<ImageInput> openInputPath(String path) async {
    _ensureOpen('openInputPath');
    final Pointer<QwiSource> pointer = _native.sourceOpenPath(path);
    final ImageInput input = ImageInput._(this, pointer);
    _inputs.add(input);
    return input;
  }

  /// Static per-format browse capability record for a canonical format id
  /// (`qwi_format_capabilities`), e.g. "png", "apng", "jpg", "gif", "webp",
  /// "tiff".  Unknown format -> [ImageFailure.notFound] / `format.unknown`.
  /// Per-input facts (dimensions, sequence, alpha limitation) come from
  /// [probe] / [ImageInput.info], never from this table.
  ImageFormatCapabilities formatCapabilities(String format) {
    _ensureOpen('formatCapabilities');
    return _native.formatCapabilities(format);
  }

  /// Sets the context budget caps for the M6-2 view API
  /// (`qwi_context_set_budget`, see [ImageBudget]).
  ///
  /// A zero field restores that category's default/inherited cap; a non-zero
  /// field tightens it.  A value above the context hard ceiling fails with
  /// [ImageFailure.outOfRange] and detail `budget.<category>` and changes
  /// nothing.  The call is atomic.  View operations check the effective caps
  /// before any full-frame decode: a request that would exceed a cap fails
  /// with [ImageFailure.tooLarge] and detail `budget.<category>`, publishes no
  /// pixels, and leaves the handle usable for a smaller request or after a
  /// later [setBudget] call.
  ///
  /// Requires the M6-2 view/budget symbols: on a library without them this
  /// throws [ImageFailure.unsupported] with detail `capability.missing`.
  Future<void> setBudget(ImageBudget budget) async {
    _ensureOpen('setBudget');
    _native.contextSetBudget(budget);
  }

  /// Sets the total simultaneously-live native-byte budget of this context
  /// (`qwi_context_set_memory_budget`, M7).
  ///
  /// 0 selects the native default (256 MiB); a positive value tightens it, for
  /// example 128 MiB for the 324 MB PNG replay.  Values above the native hard
  /// ceiling fail with [ImageFailure.outOfRange] and change nothing.
  Future<void> setMemoryBudget(int maxTotalBytes) async {
    _ensureOpen('setMemoryBudget');
    _native.contextSetMemoryBudget(maxTotalBytes);
  }

  /// Total session memory record of this context (`qwi_context_memory_usage`,
  /// M7): effective budget, live/peak admitted bytes and live/peak in-flight
  /// reservations.  Native bytes only; Dart copies are counted separately.
  ImageMemoryUsage memoryUsage() {
    _ensureOpen('memoryUsage');
    return _native.contextMemoryUsage();
  }

  // -------------------------------------------------------------------------
  // M6-3 async job / output cache / accounting surface.  The synchronous
  // wrappers below call the native executor/job/cache/accounting functions;
  // QuirewiseBrowseSession (see async.dart) runs them inside its worker
  // isolate with this same public API.
  // -------------------------------------------------------------------------

  /// Creates a context-owned bounded LRU output cache (`qwi_cache_create`).
  ///
  /// [maxBytes] 0 disables retention (no cache entries); a positive value is
  /// the byte cap.  [maxEntries] 0 = no count cap; [maxEntryBytes] 0 = no
  /// separate per-entry cap.  Attach it to a view with
  /// `ImageInput.createView(cache: ..., revision: ...)`.
  ImageCache createCache(
      {int maxBytes = 0, int maxEntries = 0, int maxEntryBytes = 0}) {
    _ensureOpen('createCache');
    if (maxBytes < 0 || maxEntries < 0 || maxEntryBytes < 0) {
      throw ArgumentError.value(
          '($maxBytes, $maxEntries, $maxEntryBytes)', 'cache options', 'must be non-negative');
    }
    final Pointer<QwiCache> pointer = _native.cacheCreate(
        maxBytes: maxBytes, maxEntries: maxEntries, maxEntryBytes: maxEntryBytes);
    final ImageCache cache = ImageCache._(this, pointer);
    _caches.add(cache);
    return cache;
  }

  /// Creates an executor with a private native worker pool (`qwi_executor_create`).
  ///
  /// [workers] 0 = default 1 (1..64); [queueDepth] 0 = default 32 (1..4096);
  /// [prefetch] is OFF by default; [maxLiveJobs] 0 = inherit the context
  /// budget / worker+queue default.  Exceeding a live-jobs/queue cap at submit
  /// is [ImageFailure.tooLarge] / `budget.live_jobs`; invalid option counts
  /// are `outOfRange` / `executor.options`.
  ImageExecutor createExecutor(
      {int workers = 1,
      int queueDepth = 32,
      bool prefetch = false,
      int maxLiveJobs = 0}) {
    _ensureOpen('createExecutor');
    if (workers < 0 || queueDepth < 0 || maxLiveJobs < 0) {
      throw ArgumentError.value(
          '($workers, $queueDepth, $maxLiveJobs)', 'executor options', 'must be non-negative');
    }
    final Pointer<QwiExecutor> pointer = _native.executorCreate(
        workerCount: workers,
        queueDepth: queueDepth,
        prefetchEnabled: prefetch,
        maxLiveJobs: maxLiveJobs);
    final ImageExecutor executor = ImageExecutor._(this, pointer);
    _executors.add(executor);
    return executor;
  }

  /// Per-context live/peak byte categories, counters and the scratch-unknown
  /// flag (`qwi_context_accounting`).  Safe to call while native workers run
  /// (from the thread that owns the context); Dart-side copies are counted
  /// separately by [QuirewiseBrowseSession].
  ImageAccounting accounting() {
    _ensureOpen('accounting');
    return _native.contextAccounting();
  }

  /// Shuts the native context down (`qwi_context_shutdown`): refuses ALL new
  /// work with `closed` / `context.closed`, cancels all queued and in-flight
  /// jobs and waits up to [timeoutMs] for the workers to stop.  Returns true
  /// when drained, false on timeout (repeatable).  Queries, stats, wait/poll/
  /// result, cancel and release stay usable.  The Dart runtime stays usable
  /// for those queries until [close].
  bool shutdown({int timeoutMs = 0}) {
    _ensureOpen('shutdown');
    if (timeoutMs < 0 || timeoutMs > 0xffffffff) {
      throw ArgumentError.value(timeoutMs, 'timeoutMs', 'must fit an unsigned 32-bit timeout');
    }
    return _native.contextShutdown(timeoutMs);
  }

  @override
  Future<ImageProject> openBytes(Uint8List encoded) async {
    _ensureOpen('openBytes');
    final Pointer<QwiProject> pointer = _native.openBytes(encoded);
    final _QwiImageProject project = _QwiImageProject._(this, pointer);
    _projects.add(project);
    return project;
  }

  @override
  Future<ImageProject> fromRgba(Raster pixels) async {
    _ensureOpen('fromRgba');
    final Pointer<QwiProject> pointer =
        _native.fromRgba(pixels.width, pixels.height, pixels.rgba);
    final _QwiImageProject project = _QwiImageProject._(this, pointer);
    _projects.add(project);
    return project;
  }

  @override
  Future<ImageProject> openIr(Uint8List bytes, IrEncoding encoding) async {
    _ensureOpen('openIr');
    final Pointer<QwiProject> pointer =
        _native.openIr(bytes, _irEncodingCode(encoding));
    final _QwiImageProject project = _QwiImageProject._(this, pointer);
    _projects.add(project);
    return project;
  }

  /// Close the runtime: stops accepting work, closes all still-open projects
  /// and snapshots tracked by it (marking them closed), then releases the
  /// native context (which frees every remaining handle).  Idempotent.
  @override
  Future<void> close() async {
    if (_closed) {
      return;
    }
    _closed = true;
    for (final ImageExecutor executor in _executors.toList(growable: false)) {
      executor._closeFromRuntime();
    }
    _executors.clear();
    for (final ImageCache cache in _caches.toList(growable: false)) {
      cache._closeFromRuntime();
    }
    _caches.clear();
    for (final ImageTimeline timeline in _timelines.toList(growable: false)) {
      timeline._closeFromRuntime();
    }
    _timelines.clear();
    for (final ImageView view in _views.toList(growable: false)) {
      view._closeFromRuntime();
    }
    _views.clear();
    for (final _QwiImageSnapshot snapshot
        in _snapshots.toList(growable: false)) {
      snapshot._closeFromRuntime();
    }
    _snapshots.clear();
    for (final _QwiImageProject project
        in _projects.toList(growable: false)) {
      project._closeFromRuntime();
    }
    _projects.clear();
    for (final ImageInput input in _inputs.toList(growable: false)) {
      input._closeFromRuntime();
    }
    _inputs.clear();
    _native.close();
  }
}

class _QwiImageProject implements ImageProject {
  _QwiImageProject._(this._runtime, Pointer<QwiProject> pointer)
      : _pointer = pointer;

  final QuirewiseImageRuntime _runtime;
  Pointer<QwiProject>? _pointer;
  bool _closed = false;

  bool get isClosed => _closed;

  void _ensureUsable(String operation) {
    if (_closed || _pointer == null) {
      throw ImageSdkError.closed(operation, 'the image project');
    }
    if (_runtime._closed) {
      throw ImageSdkError.closed(operation, 'the image runtime');
    }
  }

  Pointer<QwiProject> get _native {
    final Pointer<QwiProject>? pointer = _pointer;
    if (_closed || pointer == null) {
      throw ImageSdkError.closed('project', 'the image project');
    }
    return pointer;
  }

  @override
  Future<ImageSnapshot> snapshot() async {
    _ensureUsable('project.snapshot');
    final Pointer<QwiSnapshot> pointer = _runtime._native.snapshot(_native);
    try {
      final _QwiImageSnapshot snapshot =
          _QwiImageSnapshot._(_runtime, pointer);
      _runtime._snapshots.add(snapshot);
      return snapshot;
    } catch (_) {
      _runtime._native.snapshotRelease(pointer);
      rethrow;
    }
  }

  @override
  Future<void> crop(
      {required int x,
      required int y,
      required int width,
      required int height}) async {
    _ensureUsable('project.crop');
    if (x < _int64Min || y < _int64Min) {
      _rangeFailure('project.crop', 'crop.region',
          'crop origin ($x, $y) is below the signed 64-bit pixel coordinate range');
    }
    if (x > _int64Max || y > _int64Max) {
      _rangeFailure('project.crop', 'crop.out_of_bounds',
          'crop origin ($x, $y) is beyond the signed 64-bit pixel coordinate range '
          'and cannot lie inside the canvas');
    }
    if (width < 0 || width > _u32Max || height < 0 || height > _u32Max) {
      _rangeFailure('project.crop', 'crop.region',
          'crop width and height must fit an unsigned 32-bit dimension '
          '(got ${width}x$height)');
    }
    _runtime._native.crop(_native, x, y, width, height);
  }

  @override
  Future<void> rotate({required int quarterTurns}) async {
    _ensureUsable('project.rotate');
    if (quarterTurns < 0 || quarterTurns > _u32Max) {
      _rangeFailure('project.rotate', 'rotate.quarters',
          'quarterTurns must fit an unsigned 32-bit value (1, 2 or 3 are accepted; '
          'got $quarterTurns)');
    }
    _runtime._native.rotate(_native, quarterTurns);
  }

  @override
  Future<void> rotateAngle({required double angleDegrees, int sampleMode = 2}) async {
    _ensureUsable('project.rotateAngle');
    _runtime._native.rotateAngle(_native, angleDegrees, sampleMode);
  }

  @override
  Future<void> scale({required int numerator, required int denominator}) async {
    _ensureUsable('project.scale');
    if (numerator < 0 || numerator > _u32Max) {
      _rangeFailure('project.scale', 'scale.ratio',
          'scale numerator must fit an unsigned 32-bit value (got $numerator)');
    }
    if (denominator < 0 || denominator > _u32Max) {
      _rangeFailure('project.scale', 'scale.ratio',
          'scale denominator must fit an unsigned 32-bit value (got $denominator)');
    }
    _runtime._native.scale(_native, numerator, denominator);
  }

  @override
  Future<String> duplicate(String instance, {required int x, required int y}) async {
    _ensureUsable('project.duplicate');
    final NativeInstance created =
        _runtime._native.duplicate(_native, instance, x, y);
    return created.id;
  }

  @override
  Future<void> apply(String instance, ImageOperation operation) async {
    _ensureUsable('project.apply');
    _runtime._native.apply(_native, instance, _operationCode(operation));
  }

  @override
  Future<void> undo() async {
    _ensureUsable('project.undo');
    _runtime._native.undo(_native);
  }

  @override
  Future<void> close() async {
    if (_closed) {
      return;
    }
    _closed = true;
    _runtime._projects.remove(this);
    final Pointer<QwiProject>? pointer = _pointer;
    _pointer = null;
    if (pointer != null) {
      _runtime._native.projectRelease(pointer);
    }
  }

  void _closeFromRuntime() {
    if (_closed) {
      return;
    }
    _closed = true;
    final Pointer<QwiProject>? pointer = _pointer;
    _pointer = null;
    if (pointer != null) {
      _runtime._native.projectRelease(pointer);
    }
  }
}

class _QwiImageSnapshot implements ImageSnapshot {
  _QwiImageSnapshot._(this._runtime, Pointer<QwiSnapshot> pointer)
      : _pointer = pointer {
    final List<NativeInstance> nativeInstances =
        _runtime._native.listInstances(pointer);
    final List<ImageInstance> details = <ImageInstance>[
      for (final NativeInstance item in nativeInstances)
        ImageInstance(
          id: item.id,
          resource: item.resource,
          x: item.x,
          y: item.y,
          order: item.order,
        ),
    ];
    _details = List<ImageInstance>.unmodifiable(details);
    _instances = List<Instance>.unmodifiable(
      details.map((ImageInstance item) => item.toContractInstance()),
    );
  }

  final QuirewiseImageRuntime _runtime;
  Pointer<QwiSnapshot>? _pointer;
  late final List<ImageInstance> _details;
  late final List<Instance> _instances;
  bool _closed = false;

  bool get isClosed => _closed;

  void _ensureUsable(String operation) {
    if (_closed || _pointer == null) {
      throw ImageSdkError.closed(operation, 'the image snapshot');
    }
  }

  Pointer<QwiSnapshot> get _native {
    final Pointer<QwiSnapshot>? pointer = _pointer;
    if (_closed || pointer == null) {
      throw ImageSdkError.closed('snapshot', 'the image snapshot');
    }
    return pointer;
  }

  @override
  List<Instance> get instances => _instances;

  @override
  List<ImageInstance> get instanceDetails => _details;

  @override
  Future<SnapshotDiagnostics> diagnostics() async {
    _ensureUsable('snapshot.diagnostics');
    final ({int flags, int sourceFormat, int exifOrientation}) raw =
        _runtime._native.snapshotDiagnostics(_native);
    final ImageSource source;
    switch (raw.sourceFormat) {
      case qwiSourceRgba8:
        source = ImageSource.rgba8;
      case qwiSourcePng:
        source = ImageSource.png;
      case qwiSourceJpeg:
        source = ImageSource.jpeg;
      case qwiSourceIrText:
        source = ImageSource.irText;
      case qwiSourceIrBinary:
        source = ImageSource.irBinary;
      default:
        throw ImageSdkError(
          code: ImageFailure.internal,
          operation: 'qwi_snapshot_diagnostics',
          message: 'native snapshot diagnostics reported unknown source_format '
              '${raw.sourceFormat}',
          detail: 'internal.state',
          status: qwiEInternal,
          statusName: 'internal',
        );
    }
    final int flags = raw.flags;
    return SnapshotDiagnostics(
      source: source,
      lossySource: (flags & qwiSnapshotInfoLossySource) != 0,
      exifOrientationPresent: (flags & qwiSnapshotInfoExifOrientation) != 0,
      metadataDiscarded: (flags & qwiSnapshotInfoMetadataDiscarded) != 0,
      opaque: (flags & qwiSnapshotInfoOpaque) != 0,
      exifOrientation: raw.exifOrientation,
    );
  }

  @override
  Future<Raster> renderRegion({required int x, required int y,
      required int width, required int height}) async {
    _ensureUsable('snapshot.renderRegion');
    _checkRect(x, y, width, height);
    return _runtime._native.renderRegion(_native, x, y, width, height);
  }

  @override
  Future<Raster> render() async {
    _ensureUsable('snapshot.render');
    final ({int width, int height, Uint8List rgba}) raster =
        _runtime._native.renderRaster(_native);
    return (width: raster.width, height: raster.height, rgba: raster.rgba);
  }

  @override
  Future<Uint8List> encode(ImageOutput target) async {
    _ensureUsable('snapshot.encode');
    return _runtime._native.encode(_native, _outputCode(target));
  }

  @override
  Future<Uint8List> saveIr(IrEncoding encoding) async {
    _ensureUsable('snapshot.saveIr');
    return _runtime._native.saveIr(_native, _irEncodingCode(encoding));
  }

  @override
  Future<void> close() async {
    if (_closed) {
      return;
    }
    _closed = true;
    _runtime._snapshots.remove(this);
    final Pointer<QwiSnapshot>? pointer = _pointer;
    _pointer = null;
    if (pointer != null) {
      _runtime._native.snapshotRelease(pointer);
    }
  }

  void _closeFromRuntime() {
    if (_closed) {
      return;
    }
    _closed = true;
    final Pointer<QwiSnapshot>? pointer = _pointer;
    _pointer = null;
    if (pointer != null) {
      _runtime._native.snapshotRelease(pointer);
    }
  }
}

void _checkRect(int x, int y, int width, int height) {
  RangeError.checkValueInInterval(x, 0, 0xffffffff, 'x');
  RangeError.checkValueInInterval(y, 0, 0xffffffff, 'y');
  RangeError.checkValueInInterval(width, 1, 0xffffffff, 'width');
  RangeError.checkValueInInterval(height, 1, 0xffffffff, 'height');
}

/// An indexed preview of display frames, pages, or a composite and its layers.
/// Each returned raster is an independent Dart copy. Closing the runtime also
/// frees any remaining previews. Calls execute on the current isolate.
final class ImagePreview {
  ImagePreview._(this._runtime, this._handle, this.count);

  final QuirewiseImageRuntime _runtime;
  final Pointer<QwiPreview> _handle;
  final int count;
  bool _closed = false;

  bool get isClosed => _closed || _runtime.isClosed;

  void _check(int index) {
    if (isClosed) throw ImageSdkError.closed('preview', 'the image preview');
    RangeError.checkValueInInterval(index, 0, count - 1, 'index');
  }

  /// Omit the rectangle to read the entire selected image.
  Future<Raster> read(int index, {({int x, int y, int width, int height})? region}) async {
    _check(index);
    if (region == null) {
      return _runtime._native.previewRead(_handle, index, 0, 0, 0, 0);
    }
    _checkRect(region.x, region.y, region.width, region.height);
    return _runtime._native.previewRead(
        _handle, index, region.x, region.y, region.width, region.height);
  }

  /// A missing loop field is null. Zero means infinite playback.
  Future<({int delayMs, int? loops})> timing(int index) async {
    _check(index);
    return _runtime._native.previewTiming(_handle, index);
  }

  Future<void> close() async {
    if (!isClosed) _runtime._native.releasePreview(_handle);
    _closed = true;
  }
}

/// M6 read-only browse source (native opaque `QwiSource`).
///
/// Obtained from [QuirewiseImageRuntime.openInput] (copied bytes) or
/// [QuirewiseImageRuntime.openInputReadAt] (positional reader).  It is
/// context-owned: [close] is idempotent, closing the runtime closes every
/// source it still tracks, and every method after close throws an
/// [ImageSdkException] with code [ImageFailure.closed].
///
/// The M6-1 browse calls run synchronously on the calling isolate inside
/// these Future-returning wrappers (the asynchronous executor surface arrives
/// with the M6-3 API).  Input bytes are copied before the opening Future
/// returns; every returned raster is a Dart-owned `Uint8List` copy.
final class ImageInput {
  ImageInput._(this._runtime, Pointer<QwiSource> pointer,
      {NativeCallable<QwiReadAtC>? readAt})
      : _pointer = pointer,
        _readAt = readAt;

  final QuirewiseImageRuntime _runtime;
  Pointer<QwiSource>? _pointer;
  NativeCallable<QwiReadAtC>? _readAt;
  bool _closed = false;

  /// True once this source was closed (or its runtime was closed).
  bool get isClosed => _closed || _runtime.isClosed;

  void _ensureUsable(String operation) {
    if (_closed || _pointer == null) {
      throw ImageSdkError.closed(operation, 'the image input');
    }
    if (_runtime._closed) {
      throw ImageSdkError.closed(operation, 'the image runtime');
    }
  }

  Pointer<QwiSource> get _native {
    final Pointer<QwiSource>? pointer = _pointer;
    if (_closed || pointer == null) {
      throw ImageSdkError.closed('input', 'the image input');
    }
    return pointer;
  }

  /// Parse-only facts about this source (format, dimensions, orientation,
  /// sequence counts, flags, operations, limitations) plus the handle-local
  /// requested/read byte counters.  Never decodes pixels.
  Future<ImageSourceInfo> info() async {
    _ensureUsable('input.info');
    return _runtime._native.sourceInfo(_native);
  }

  /// Handle-local positional-reader counters (`qwi_source_reader_stats`,
  /// M7): calls, requested/supplied bytes, largest request, offset range and
  /// short reads.  With [reset] true the native counters are snapshotted and
  /// then cleared (the requested/read byte counters in [info] are cleared
  /// too).  A byte-backed source has no positional reader and reports zeros.
  Future<ImageReaderStats> readerStats({bool reset = false}) async {
    _ensureUsable('input.readerStats');
    return _runtime._native.sourceReaderStats(_native, reset: reset);
  }

  /// Per-index frame/page/layer facts without decoding pixels.  An index
  /// outside `0 .. frameCount-1` fails with [ImageFailure.outOfRange] and
  /// detail `frame.index`.
  Future<ImageFrameInfo> frameInfo(int index) async {
    _ensureUsable('input.frameInfo');
    if (index < 0 || index > 0xffffffff) {
      throw ImageSdkError(
        code: ImageFailure.outOfRange,
        operation: 'input.frameInfo',
        message: 'frame index $index is outside the addressable range '
            '0 .. frameCount-1',
        detail: 'frame.index',
        status: qwiEOutOfRange,
        statusName: 'out_of_range',
      );
    }
    return _runtime._native.sourceFrameInfo(_native, index);
  }

  /// Produces a thumbnail: fit inside the box on display-oriented dimensions,
  /// never upscaled, NEAREST centre-sampled, straight RGBA8.
  ///
  /// [boxWidth]/[boxHeight]: one zero takes the other side's value (square
  /// box); both zero fails with [ImageFailure.outOfRange] / `thumbnail.box`.
  /// [frame] is the SDK-addressable index (a separate cover is index 0).
  /// [orientation] defaults to [ImageOrientationPolicy.apply] (display
  /// pixels; EXIF orientation applied once); [ImageOrientationPolicy.stored]
  /// keeps stored pixels.  Only the nearest interpolation and the codec
  /// RGBA8 colour policy are implemented in this ABI revision.
  ///
  /// [requireAlphaExact] requests that a decoder limitation which flattens
  /// source alpha (GIF transparency, RGBA TIFF) is rejected: the call fails
  /// with [ImageFailure.unsupported] / `alpha.unsupported`.  Without it the
  /// flattened result is returned but [ImageThumbnail.alphaNotPreserved] is
  /// set — it is never hidden.
  Future<ImageThumbnail> thumbnail({
    int boxWidth = 0,
    int boxHeight = 0,
    int frame = 0,
    ImageOrientationPolicy orientation = ImageOrientationPolicy.apply,
    ImageThumbnailInterpolation interpolation =
        ImageThumbnailInterpolation.nearest,
    bool requireAlphaExact = false,
  }) async {
    _ensureUsable('input.thumbnail');
    if (boxWidth < 0 || boxWidth > 0xffffffff || boxHeight < 0 ||
        boxHeight > 0xffffffff) {
      throw ImageSdkError(
        code: ImageFailure.outOfRange,
        operation: 'input.thumbnail',
        message: 'thumbnail box ($boxWidth x $boxHeight) must fit 32-bit '
            'pixel sizes',
        detail: 'thumbnail.box',
        status: qwiEOutOfRange,
        statusName: 'out_of_range',
      );
    }
    if (frame < 0 || frame > 0xffffffff) {
      throw ImageSdkError(
        code: ImageFailure.outOfRange,
        operation: 'input.thumbnail',
        message: 'frame index $frame is outside the addressable range '
            '0 .. frameCount-1',
        detail: 'frame.index',
        status: qwiEOutOfRange,
        statusName: 'out_of_range',
      );
    }
    final int orientationCode = switch (orientation) {
      ImageOrientationPolicy.apply => qwiOrientationApply,
      ImageOrientationPolicy.stored => qwiOrientationStored,
      ImageOrientationPolicy.unknown => throw ArgumentError.value(
          orientation, 'orientation', 'unknown orientation policy'),
    };
    final int interpolationCode = switch (interpolation) {
      ImageThumbnailInterpolation.nearest => qwiThumbNearest,
      ImageThumbnailInterpolation.unknown => throw ArgumentError.value(
          interpolation, 'interpolation', 'unknown interpolation'),
    };
    return _runtime._native.sourceThumbnail(
      _native,
      boxWidth: boxWidth,
      boxHeight: boxHeight,
      frame: frame,
      orientation: orientationCode,
      interpolation: interpolationCode,
      colourPolicy: qwiColourCodecRgba8,
      requireAlphaExact: requireAlphaExact,
    );
  }

  /// Shares this copied-bytes source into [target]'s context: the new handle
  /// has independent counters and keeps working after the original context is
  /// released.  Only copied-byte sources can be shared; a positional-reader
  /// source fails with [ImageFailure.unsupported] / `source.not_shareable`.
  Future<ImageInput> shareTo(QuirewiseImageRuntime target) async {
    _ensureUsable('input.shareTo');
    target._ensureOpen('input.shareTo');
    final Pointer<QwiSource> shared =
        _runtime._native.sourceShareTo(_native, target._native);
    final ImageInput input = ImageInput._(target, shared);
    target._inputs.add(input);
    return input;
  }

  /// Creates a read-only box/view handle over this source (`qwi_view_create`).
  ///
  /// [orientation] selects display pixels ([ImageOrientationPolicy.apply],
  /// the default: EXIF orientation applied once where the decoder does not
  /// already return upright pixels) or stored pixels
  /// ([ImageOrientationPolicy.stored]).  The view keeps this source's
  /// immutable content alive: closing the input (or its runtime) after
  /// creation does not invalidate a view that is still open.  The view is
  /// context-owned; close it with [ImageView.close] or by closing the runtime.
  ///
  /// M6-3: [cache] optionally attaches a context output cache (must belong to
  /// this runtime and be open); [revision] is the caller revision/token
  /// included in the cache key (default 0).  Without a cache the view behaves
  /// exactly as in M6-2 (no FROM_CACHE, cacheBytes 0).
  Future<ImageView> createView({
    ImageOrientationPolicy orientation = ImageOrientationPolicy.apply,
    ImageCache? cache,
    int revision = 0,
    bool useDefaultCache = true,
  }) async {
    _ensureUsable('input.createView');
    final int orientationCode = switch (orientation) {
      ImageOrientationPolicy.apply => qwiOrientationApply,
      ImageOrientationPolicy.stored => qwiOrientationStored,
      ImageOrientationPolicy.unknown => throw ArgumentError.value(
          orientation, 'orientation', 'unknown orientation policy'),
    };
    if (revision < 0) {
      throw ArgumentError.value(revision, 'revision', 'must be a non-negative 64-bit token');
    }
    Pointer<QwiCache>? cachePointer;
    if (cache != null) {
      if (cache._runtime != _runtime) {
        throw ArgumentError.value(cache, 'cache', 'belongs to another runtime');
      }
      cache._ensureUsable('input.createView.cache');
      cachePointer = cache._pointer;
    }
    final Pointer<QwiView> pointer =
        _runtime._native.viewCreate(_native,
            orientation: orientationCode,
            cache: cachePointer,
            revision: revision,
            flags: useDefaultCache ? 0 : qwiViewOptionNoDefaultCache);
    final ImageView view = ImageView._(_runtime, pointer);
    _runtime._views.add(view);
    return view;
  }

  /// M6-4: creates a read-only animation timeline over this source
  /// (`qwi_timeline_create`).
  ///
  /// Only animated APNG, GIF and animated WebP sources have a timeline.
  /// Static PNG/JPEG, multi-page TIFF and cover-only (no animation frames)
  /// sources throw [ImageFailure.unsupported] with detail
  /// `timeline.not_animated`.  The timeline is context-owned and keeps this
  /// source's immutable content alive: closing the input does not invalidate
  /// it; close it with [ImageTimeline.close] or by closing the runtime.
  /// Creating a timeline after [QuirewiseImageRuntime.shutdown] throws
  /// `closed` / `context.closed`.
  Future<ImageTimeline> timeline() async {
    _ensureUsable('input.timeline');
    final Pointer<QwiTimeline> pointer = _runtime._native.timelineCreate(_native);
    final ImageTimeline timeline = ImageTimeline._(_runtime, pointer);
    _runtime._timelines.add(timeline);
    return timeline;
  }

  /// Idempotent release.  Buffers already returned (thumbnails) are Dart-owned
  /// copies and stay valid.
  Future<void> close() async {
    if (_closed) {
      return;
    }
    _closed = true;
    _runtime._inputs.remove(this);
    final Pointer<QwiSource>? pointer = _pointer;
    _pointer = null;
    if (pointer != null) {
      _runtime._native.sourceRelease(pointer);
    }
    _readAt?.close();
    _readAt = null;
  }

  void _closeFromRuntime() {
    if (_closed) {
      return;
    }
    _closed = true;
    final Pointer<QwiSource>? pointer = _pointer;
    _pointer = null;
    if (pointer != null) {
      _runtime._native.sourceRelease(pointer);
    }
    _readAt?.close();
    _readAt = null;
  }
}

/// M6-4 read-only animation timeline (native opaque `QwiTimeline`).
///
/// Created by [ImageInput.timeline] for animated APNG/GIF/WebP only.  It is
/// a timing plan, not a clock: the library never runs a timer or a thread.
/// Pass elapsed playback time in milliseconds to [positionAt]; the host owns
/// the clock.  Timeline frame indexes count only real animation frames (a
/// separate APNG cover is excluded).
///
/// Rendering a timeline frame goes through the normal view API: request
/// `ImageViewRequest.frame = ImageTimelineFrame.viewFrameIndex`.  With a
/// separate cover (APNG with a default image) that is animation index + 1
/// (index 0 is the cover); otherwise it equals the animation index.
///
/// Error mapping: a static/TIFF source fails `timeline.not_animated`
/// ([ImageFailure.unsupported]); a finite timeline time at or past its last
/// allowed iteration fails `timeline.time` ([ImageFailure.outOfRange]); an
/// out-of-range animation index fails `frame.index`.  [info],
/// [frame] and [seekIndex] still work after [QuirewiseImageRuntime.shutdown].
final class ImageTimeline {
  ImageTimeline._(this._runtime, Pointer<QwiTimeline> pointer) : _pointer = pointer;

  final QuirewiseImageRuntime _runtime;
  Pointer<QwiTimeline>? _pointer;
  bool _closed = false;

  /// True once this timeline was closed (or its runtime was closed).
  bool get isClosed => _closed || _runtime.isClosed;

  void _ensureUsable(String operation) {
    if (_closed || _pointer == null) {
      throw ImageSdkError.closed(operation, 'the image timeline');
    }
    if (_runtime._closed) {
      throw ImageSdkError.closed(operation, 'the image runtime');
    }
  }

  Pointer<QwiTimeline> get _native {
    final Pointer<QwiTimeline>? pointer = _pointer;
    if (pointer == null) {
      throw ImageSdkError.closed('timeline', 'the image timeline');
    }
    return pointer;
  }

  /// Timing plan facts: animation frame count (cover excluded), loops/hasLoop
  /// and the total duration of one iteration.
  Future<ImageTimelineInfo> info() async {
    _ensureUsable('timeline.info');
    return _runtime._native.timelineInfo(_native);
  }

  /// Delay and start offset (within one iteration) of animation frame
  /// [animationIndex], plus the view frame index to render it with.
  /// An index outside `0 .. frameCount-1` throws [ImageFailure.outOfRange] /
  /// `frame.index`.
  Future<ImageTimelineFrame> frame(int animationIndex) async {
    _ensureUsable('timeline.frame');
    if (animationIndex < 0 || animationIndex > 0xffffffff) {
      throw ImageSdkError(
        code: ImageFailure.outOfRange,
        operation: 'timeline.frame',
        message: 'frame index $animationIndex is outside the addressable range 0 .. frameCount-1',
        detail: 'frame.index',
        status: qwiEOutOfRange,
        statusName: 'out_of_range',
      );
    }
    return _runtime._native.timelineFrame(_native, animationIndex);
  }

  /// All animation frames in order (convenience for walking a timeline).
  Future<List<ImageTimelineFrame>> frames() async {
    final ImageTimelineInfo facts = await info();
    return <ImageTimelineFrame>[
      for (int i = 0; i < facts.frameCount; i++) await frame(i),
    ];
  }

  /// Maps an absolute playback time in milliseconds (since playback start) to
  /// an animation frame index, loop iteration and local time within the
  /// frame.  Infinite timelines wrap for any time; a finite timeline throws
  /// [ImageFailure.outOfRange] / `timeline.time` at or past the end of its
  /// last allowed iteration.  Boundaries start the next frame / iteration.
  /// A negative time is rejected by Dart with the same `timeline.time` detail.
  Future<ImageTimelinePosition> positionAt(int timeMs) async {
    _ensureUsable('timeline.positionAt');
    if (timeMs < 0) {
      throw ImageSdkError(
        code: ImageFailure.outOfRange,
        operation: 'timeline.positionAt',
        message: 'playback time $timeMs is negative; time is milliseconds since playback start',
        detail: 'timeline.time',
        status: qwiEOutOfRange,
        statusName: 'out_of_range',
      );
    }
    return _runtime._native.timelineAt(_native, timeMs);
  }

  /// Position at the start of animation frame [animationIndex] in iteration 0
  /// (`qwi_timeline_seek_index`).  An out-of-range index throws
  /// [ImageFailure.outOfRange] / `frame.index`.
  Future<ImageTimelinePosition> seekIndex(int animationIndex) async {
    _ensureUsable('timeline.seekIndex');
    if (animationIndex < 0 || animationIndex > 0xffffffff) {
      throw ImageSdkError(
        code: ImageFailure.outOfRange,
        operation: 'timeline.seekIndex',
        message: 'frame index $animationIndex is outside the addressable range 0 .. frameCount-1',
        detail: 'frame.index',
        status: qwiEOutOfRange,
        statusName: 'out_of_range',
      );
    }
    return _runtime._native.timelineSeekIndex(_native, animationIndex);
  }

  /// Idempotent release.  Timing facts already returned are Dart values and
  /// stay valid.
  Future<void> close() async {
    if (_closed) {
      return;
    }
    _closed = true;
    _runtime._timelines.remove(this);
    final Pointer<QwiTimeline>? pointer = _pointer;
    _pointer = null;
    if (pointer != null) {
      _runtime._native.timelineRelease(pointer);
    }
  }

  void _closeFromRuntime() {
    if (_closed) {
      return;
    }
    _closed = true;
    final Pointer<QwiTimeline>? pointer = _pointer;
    _pointer = null;
    if (pointer != null) {
      _runtime._native.timelineRelease(pointer);
    }
  }
}

/// A small deterministic, host-driven playback helper over an [ImageTimeline].
///
/// It holds an elapsed-milliseconds clock that only changes when the host
/// calls [advance] or [reset]; it creates no timer and no thread.  Use
/// [position] to ask where the current clock lands.  A finite timeline throws
/// at/past its end exactly like [ImageTimeline.positionAt].
final class ImagePlayback {
  ImagePlayback(this.timeline);

  final ImageTimeline timeline;
  int _clockMs = 0;

  /// Current elapsed playback time in milliseconds.
  int get elapsedMs => _clockMs;

  /// Position at the current clock (does not advance it).
  Future<ImageTimelinePosition> position() => timeline.positionAt(_clockMs);

  /// Adds [deltaMs] milliseconds to the host clock and returns the position.
  Future<ImageTimelinePosition> advance(int deltaMs) {
    if (deltaMs < 0) {
      throw ArgumentError.value(deltaMs, 'deltaMs', 'must be non-negative');
    }
    _clockMs += deltaMs;
    return timeline.positionAt(_clockMs);
  }

  /// Sets the host clock back to 0 without touching the native timeline.
  void reset() {
    _clockMs = 0;
  }
}

/// M6-2 read-only view over an [ImageInput] (native opaque `QwiView`).
///
/// Created by [ImageInput.createView].  A view is context-owned: it keeps the
/// source's immutable content alive, so closing the input (or the context)
/// after creation does not invalidate a view that is still usable; releasing
/// the context closes every view it still tracks.  [close] is idempotent.
/// Every method after close throws an [ImageSdkException] with code
/// [ImageFailure.closed].
///
/// The view calls are synchronous on the calling isolate behind these
/// Future-returning wrappers (the asynchronous executor arrives with M6-3).
/// Render outputs are Dart-owned RGBA8 copies.  There is no native region
/// decoder and no cache in this revision: every successful result reports
/// POST_CROP, never NATIVE_REGION or FROM_CACHE.
final class ImageView {
  ImageView._(this._runtime, Pointer<QwiView> pointer) : _pointer = pointer;

  final QuirewiseImageRuntime _runtime;
  Pointer<QwiView>? _pointer;
  bool _closed = false;

  /// True once this view was closed (or its runtime was closed).
  bool get isClosed => _closed || _runtime.isClosed;

  void _ensureUsable(String operation) {
    if (_closed || _pointer == null) {
      throw ImageSdkError.closed(operation, 'the image view');
    }
    if (_runtime._closed) {
      throw ImageSdkError.closed(operation, 'the image runtime');
    }
  }

  /// Rejects Dart values that cannot be represented by the native unsigned
  /// 32-bit fields with the same stable detail the native view uses.  Zero or
  /// inconsistent-but-representable values are left to the native validation
  /// (for example an all-zero tile means "whole viewport").
  void _validate(ImageViewRequest r, String operation) {
    checkImageViewRequest(r, operation);
  }

  /// Reports what a render of [request] would need (geometry, path flags and
  /// the decoded/working/output/cache bytes) without allocating pixels or
  /// decoding.  It performs the same request validation and the same budget
  /// pre-check as [render]; a refused request returns cost type
  /// [ImageFailure.tooLarge] / `budget.<category>` or the matching range error
  /// and allocates nothing.  It does not bump the render generation.
  Future<ImageViewCost> estimate(ImageViewRequest request) async {
    _ensureUsable('view.estimate');
    _validate(request, 'view.estimate');
    return _runtime._native.viewEstimate(_pointer!, request);
  }

  /// Reports the decode path a render of [request] would take without
  /// decoding or allocating pixels (`qwi_view_path`, M7).  The result names
  /// the path (full decode, native region or sequential scan), any fallback
  /// reason, and the working/output/scan cost.  It is a planning query only.
  Future<ImageViewPath> path(ImageViewRequest request) async {
    _ensureUsable('view.path');
    _validate(request, 'view.path');
    return _runtime._native.viewPath(_pointer!, request);
  }

  /// Renders [request] (whole viewport or one tile) into a Dart-owned RGBA8
  /// copy.  A successful result carries the resolved tile dimensions, the
  /// `QWI_VIEW_FLAG_*` flags, the per-view [ImageViewResult.generation] and
  /// the byte counters.  A failed call (range error, budget refusal, closed
  /// view) publishes nothing and leaves the view usable for a smaller or
  /// corrected request, except that a closed view stays closed.
  Future<ImageViewResult> render(ImageViewRequest request) async {
    _ensureUsable('view.render');
    _validate(request, 'view.render');
    return _runtime._native.viewRender(_pointer!, request);
  }

  /// Idempotent release of the view handle.  The context also releases any
  /// view still tracked when it closes.
  Future<void> close() async {
    if (_closed) {
      return;
    }
    _closed = true;
    _runtime._views.remove(this);
    final Pointer<QwiView>? pointer = _pointer;
    _pointer = null;
    if (pointer != null) {
      _runtime._native.viewRelease(pointer);
    }
  }

  void _closeFromRuntime() {
    if (_closed) {
      return;
    }
    _closed = true;
    final Pointer<QwiView>? pointer = _pointer;
    _pointer = null;
    if (pointer != null) {
      _runtime._native.viewRelease(pointer);
    }
  }
}

/// M6-3 context-owned bounded LRU output cache (`QwiCache`).
///
/// Create it with [QuirewiseImageRuntime.createCache] and attach it to a view
/// through `ImageInput.createView(cache: cache, revision: rev)`.  A cache
/// holds rendered RGBA8 view outputs for the exact request key (source
/// content tag + total size + revision + frame + orientation + colour policy +
/// scale + viewport + tile + Q32.32 origin).  A hit returns the cached bytes
/// with FROM_CACHE set, decodedBytes/workingBytes 0 and cacheBytes = entry
/// bytes.  A source without a known content tag (positional reader) is never
/// cached.  `close()` is idempotent; a closed cache acts as detached.
final class ImageCache {
  ImageCache._(this._runtime, Pointer<QwiCache> pointer) : _pointer = pointer;

  final QuirewiseImageRuntime _runtime;
  Pointer<QwiCache>? _pointer;
  bool _closed = false;

  /// True once this cache was closed (or its runtime was closed).
  bool get isClosed => _closed || _runtime.isClosed;

  void _ensureUsable(String operation) {
    if (_closed || _pointer == null) {
      throw ImageSdkError.closed(operation, 'the image cache');
    }
    if (_runtime._closed) {
      throw ImageSdkError.closed(operation, 'the image runtime');
    }
  }

  Pointer<QwiCache> get _native {
    final Pointer<QwiCache>? pointer = _pointer;
    if (_closed || pointer == null) {
      throw ImageSdkError.closed('cache', 'the image cache');
    }
    return pointer;
  }

  /// Counters and limits of this cache (`qwi_cache_stats`).
  ImageCacheStats stats() {
    _ensureUsable('cache.stats');
    return _runtime._native.cacheStats(_native);
  }

  /// Drops all entries now; cumulative counters and peak_bytes are kept.
  void clear() {
    _ensureUsable('cache.clear');
    _runtime._native.cacheClear(_native);
  }

  /// Changes the byte cap; 0 disables the cache and evicts all entries.
  void setBudget(int maxBytes) {
    _ensureUsable('cache.setBudget');
    if (maxBytes < 0) {
      throw ArgumentError.value(maxBytes, 'maxBytes', 'must be non-negative');
    }
    _runtime._native.cacheSetBudget(_native, maxBytes);
  }

  /// Drops every entry whose source content tag is [contentTag]
  /// ([ImageSourceInfo.contentTag]).
  void invalidateSource(int contentTag) {
    _ensureUsable('cache.invalidateSource');
    _runtime._native.cacheInvalidateSource(_native, contentTag);
  }

  /// Drops every entry whose caller revision/token equals [revision]
  /// (`qwi_cache_invalidate_generation`; the argument is the
  /// `QwiViewOptions.revision` value, not the view render generation).
  void invalidateRevision(int revision) {
    _ensureUsable('cache.invalidateRevision');
    _runtime._native.cacheInvalidateGeneration(_native, revision);
  }

  /// Idempotent release.  Views still pointing at a released cache treat it
  /// as detached (no cache, no FROM_CACHE).
  Future<void> close() async {
    if (_closed) {
      return;
    }
    _closed = true;
    _runtime._caches.remove(this);
    final Pointer<QwiCache>? pointer = _pointer;
    _pointer = null;
    if (pointer != null && !_runtime.isClosed) {
      _runtime._native.cacheRelease(pointer);
    }
  }

  void _closeFromRuntime() {
    if (_closed) {
      return;
    }
    _closed = true;
    final Pointer<QwiCache>? pointer = _pointer;
    _pointer = null;
    if (pointer != null) {
      _runtime._native.cacheRelease(pointer);
    }
  }
}

/// M6-3 native worker-pool executor (`QwiExecutor`).
///
/// Created by [QuirewiseImageRuntime.createExecutor]; `submit` enqueues a
/// view request on the native worker threads and returns immediately with an
/// [ImageJob].  Current submissions bump the view's render generation
/// (newest wins; an older job's result is [ImageFailure.stale] and never
/// returns pixels); prefetch submissions need prefetch enabled on the
/// executor, do not supersede current work and are cancelled eagerly by a
/// later current submit on the same view.  `close()` cancels pending and
/// running jobs and returns when the native workers have stopped.
final class ImageExecutor {
  ImageExecutor._(this._runtime, Pointer<QwiExecutor> pointer) : _pointer = pointer;

  final QuirewiseImageRuntime _runtime;
  Pointer<QwiExecutor>? _pointer;
  bool _closed = false;

  /// True once this executor was closed (or its runtime was closed).
  bool get isClosed => _closed || _runtime.isClosed;

  void _ensureUsable(String operation) {
    if (_closed || _pointer == null) {
      throw ImageSdkError.closed(operation, 'the image executor');
    }
    if (_runtime._closed) {
      throw ImageSdkError.closed(operation, 'the image runtime');
    }
  }

  Pointer<QwiExecutor> get _native {
    final Pointer<QwiExecutor>? pointer = _pointer;
    if (_closed || pointer == null) {
      throw ImageSdkError.closed('executor', 'the image executor');
    }
    return pointer;
  }

  /// Enqueues [request] on [view].  The request is validated exactly like
  /// [ImageView.estimate] (same range/budget errors; no job is created on
  /// failure).  A current submit bumps the view generation and eagerly
  /// cancels queued prefetch jobs of that view; a `prefetch: true` submit
  /// requires the executor's prefetch enabled (else
  /// [ImageFailure.unsupported] / `view.prefetch_disabled`), keeps the
  /// current generation and has lower priority than current work.
  ImageJob submit(ImageView view, ImageViewRequest request, {bool prefetch = false}) {
    _ensureUsable('executor.submit');
    if (view._runtime != _runtime) {
      throw ArgumentError.value(view, 'view', 'belongs to another runtime');
    }
    view._ensureUsable('executor.submit');
    checkImageViewRequest(request, 'executor.submit');
    final Pointer<QwiJob> job = _runtime._native.executorSubmit(
        _native, view._pointer!, request,
        prefetch: prefetch);
    return ImageJob._(_runtime, job);
  }

  /// Waits until no job of this executor is queued or running, or the timeout
  /// expires.  Returns true when drained, false on timeout.
  bool drain({int timeoutMs = 0}) {
    _ensureUsable('executor.drain');
    if (timeoutMs < 0 || timeoutMs > 0xffffffff) {
      throw ArgumentError.value(timeoutMs, 'timeoutMs', 'must fit an unsigned 32-bit timeout');
    }
    return _runtime._native.executorDrain(_native, timeoutMs);
  }

  /// Enables/disables prefetch for future submissions.  Disabling also
  /// cancels all queued prefetch jobs immediately.
  void setPrefetch(bool enabled) {
    _ensureUsable('executor.setPrefetch');
    _runtime._native.executorSetPrefetch(_native, enabled);
  }

  /// Cancels pending and running jobs and waits for the native workers to
  /// stop.  Job handles already handed out stay valid until their close().
  Future<void> close() async {
    if (_closed) {
      return;
    }
    _closed = true;
    _runtime._executors.remove(this);
    final Pointer<QwiExecutor>? pointer = _pointer;
    _pointer = null;
    if (pointer != null && !_runtime.isClosed) {
      _runtime._native.executorRelease(pointer);
    }
  }

  void _closeFromRuntime() {
    if (_closed) {
      return;
    }
    _closed = true;
    final Pointer<QwiExecutor>? pointer = _pointer;
    _pointer = null;
    if (pointer != null) {
      _runtime._native.executorRelease(pointer);
    }
  }
}

/// M6-3 handle of one submitted view job (`QwiJob`).
///
/// [poll] and [wait] observe the job state; [result] returns the fresh
/// RGBA8 pixels only when the job succeeded and its view generation is still
/// current.  Otherwise it throws: [ImageFailure.stale] / `job.stale` for a
/// superseded success (no pixels), [ImageFailure.cancelled] / `job.cancelled`
/// for a cancelled job, [ImageFailure.state] / `job.not_ready` while still
/// queued/running, or the job's own failure.  [cancel] sets the native atomic
/// cancel flag from any thread; a queued job is cancelled immediately, a
/// running job aborts at the decoder's next poll/boundary.  [close] releases
/// the job handle (a running worker keeps an internal reference).
final class ImageJob {
  ImageJob._(this._runtime, Pointer<QwiJob> pointer) : _pointer = pointer;

  final QuirewiseImageRuntime _runtime;
  Pointer<QwiJob>? _pointer;
  bool _closed = false;

  /// True once this job handle was released (or its runtime was closed).
  bool get isClosed => _closed || _runtime.isClosed;

  void _ensureUsable(String operation) {
    if (_closed || _pointer == null) {
      throw ImageSdkError.closed(operation, 'the image job');
    }
    if (_runtime._closed) {
      throw ImageSdkError.closed(operation, 'the image runtime');
    }
  }

  Pointer<QwiJob> get _native {
    final Pointer<QwiJob>? pointer = _pointer;
    if (_closed || pointer == null) {
      throw ImageSdkError.closed('job', 'the image job');
    }
    return pointer;
  }

  /// Non-blocking state query.
  ImageJobState poll() {
    _ensureUsable('job.poll');
    return _runtime._native.jobPoll(_native);
  }

  /// Waits until the job is terminal or the timeout expires; returns the
  /// terminal state, or null on timeout.  Default is no deadline
  /// (`qwiWaitInfinite`).
  ImageJobState? wait({int timeoutMs = qwiWaitInfinite}) {
    _ensureUsable('job.wait');
    if (timeoutMs < 0 || timeoutMs > 0xffffffff) {
      throw ArgumentError.value(timeoutMs, 'timeoutMs', 'must fit an unsigned 32-bit timeout');
    }
    return _runtime._native.jobWait(_native, timeoutMs);
  }

  /// Fetches the result.  Each successful call returns a new Dart-owned RGBA8
  /// copy (the job keeps its own pixel copy until [close]); failures throw the
  /// stable native failure (stale / cancelled / job.not_ready / job failure).
  ImageViewResult result() {
    _ensureUsable('job.result');
    return _runtime._native.jobResult(_native);
  }

  /// Fetches the result as an owned native raster without copying pixels into
  /// the Dart heap (additive surface; requires a library exporting
  /// `qwi_job_result_owned`).  Returns raw addresses and metadata; exactly one
  /// owner must hand the raster address to `qwi_raster_release`
  /// (see [OwnedImageViewResult] / [OwnedRasterReleaser]).
  ({
    int rasterAddress,
    int dataAddress,
    int size,
    int width,
    int height,
    int frame,
    int flags,
    int generation,
    int decodedBytes,
    int workingBytes,
    int outputBytes,
    int cacheBytes,
  }) resultOwnedAddress() {
    _ensureUsable('job.resultOwned');
    final ({
      Pointer<QwiOwnedRaster> raster,
      Pointer<Uint8> data,
      int size,
      ({
        int width,
        int height,
        int frame,
        int flags,
        int generation,
        int decodedBytes,
        int workingBytes,
        int outputBytes,
        int cacheBytes
      }) info
    }) r = _runtime._native.jobResultOwned(_native);
    return (
      rasterAddress: r.raster.address,
      dataAddress: r.data.address,
      size: r.size,
      width: r.info.width,
      height: r.info.height,
      frame: r.info.frame,
      flags: r.info.flags,
      generation: r.info.generation,
      decodedBytes: r.info.decodedBytes,
      workingBytes: r.info.workingBytes,
      outputBytes: r.info.outputBytes,
      cacheBytes: r.info.cacheBytes,
    );
  }

  /// Requests cancellation.  Safe to call at any time; a finished job is not
  /// changed.  Does not wait for the worker.
  void cancel() {
    _ensureUsable('job.cancel');
    _runtime._native.jobCancel(_native);
  }

  /// Releases the job handle; a running worker keeps an internal reference.
  /// Idempotent; after release the job is closed.
  Future<void> close() async {
    if (_closed) {
      return;
    }
    _closed = true;
    final Pointer<QwiJob>? pointer = _pointer;
    _pointer = null;
    if (pointer != null && !_runtime.isClosed) {
      _runtime._native.jobRelease(pointer);
    }
  }
}
