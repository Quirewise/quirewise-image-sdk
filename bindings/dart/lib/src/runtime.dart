// High-level Dart value API for the Quirewise Image SDK.
//
// The shapes of QuirewiseImage / ImageProject / ImageSnapshot, IrEncoding,
// ImageOutput, ImageOperation, Instance and Raster follow
// the public Dart contract.  No native pointer is
// exposed: callers work with Dart strings, records and Uint8List values only.
//
// Concurrency/lifetime notes (ABI 1, M2):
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

/// Output targets accepted by [ImageSnapshot.encode].  ABI 1 implements PNG;
/// JPEG is recognised and rejected with ImageFailure.unsupported (alpha is
/// never silently dropped and no other format is substituted).
enum ImageOutput { png, jpeg }

/// Edit operations accepted by [ImageProject.apply].  ABI 1 implements
/// grayscale with the exact integer rule (77R + 150G + 29B + 128) >> 8 and
/// alpha preserved.
enum ImageOperation { grayscale }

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

  /// Renders straight RGBA8, top-down, tightly packed, no row padding.
  Future<Raster> render();

  /// Encodes the rendered canvas.  PNG is lossless static 8-bit RGBA;
  /// ImageOutput.jpeg fails with ImageFailure.unsupported in ABI 1.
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

  /// Native release version reported by qwi_abi_check() (e.g. "0.1.0").
  String get versionString => _native.versionString;

  /// True once [close] has run.
  bool get isClosed => _closed;

  /// Static capability ids published by the native library.  Only features
  /// implemented and tested in this build are listed; absence means "not
  /// supported in ABI 1".  A fresh unmodifiable list is returned per call.
  List<String> get capabilities => _native.capabilities();

  void _ensureOpen(String operation) {
    if (_closed) {
      throw ImageSdkError.closed(operation, 'the image runtime');
    }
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
