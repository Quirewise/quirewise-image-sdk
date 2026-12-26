// High-level Dart value API for the Quirewise Image SDK.
//
// The shapes of QuirewiseImage / ImageProject / ImageSnapshot, IrEncoding,
// ImageOutput, ImageOperation, Instance and Raster follow
// the public Dart contract.  No native pointer is
// exposed: callers work with Dart strings, records and Uint8List values only.
//
// Concurrency/lifetime notes (ABI 1, package 0.2.0):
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

import 'constants.dart';
import 'errors.dart';
import 'ffi_bindings.dart';
import 'limits.dart';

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
  final Set<_QwiImageProject> _projects = <_QwiImageProject>{};
  final Set<_QwiImageSnapshot> _snapshots = <_QwiImageSnapshot>{};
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
