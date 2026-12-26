// Direct FFI surface, native structure declarations and explicit-path loader.
//
// Loading is deliberately strict and never falls back:
//   1. DynamicLibrary.open(explicit path only; no env lookup, no search).
//   2. Resolve and call qwi_abi_version(); a file that does not export it is
//      not this library.  Its return value must be the ABI major we know.
//   3. Resolve and call qwi_abi_library_id(); the identity must be exactly
//      "quirewise_image_sdk".
//   4. Eagerly resolve every required qwi_* symbol; a missing symbol is an
//      explicit error (no optional-symbol probing, no older/newer ABI path).
//   5. Build QwiAbiCheck from Dart's own structure sizes/alignments and call
//      qwi_abi_check(); library identity/ABI/layout must all agree.
// Only then is a native context created.  The public Dart API never exposes
// these pointers; tests exercise this layer through the real runtime.
import 'dart:convert';
import 'dart:ffi';
import 'dart:io';
import 'dart:typed_data';

import 'package:ffi/ffi.dart';

import 'constants.dart';
import 'errors.dart';
import 'limits.dart';
import 'sha256.dart';

// ---------------------------------------------------------------------------
// Opaque native handles
// ---------------------------------------------------------------------------

final class QwiContext extends Opaque {}

final class QwiProject extends Opaque {}
final class QwiPreview extends Opaque {}

final class QwiSnapshot extends Opaque {}

final class QwiBuffer extends Opaque {}

// ---------------------------------------------------------------------------
// Public structures (must match native/include/quirewise/image_sdk/qwi.h)
// ---------------------------------------------------------------------------

final class QwiContextOptions extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int abiVersion;

  @Uint32()
  external int maxDimension;

  @Uint32()
  external int maxInstances;

  @Uint32()
  external int reserved;

  @Uint64()
  external int maxPixels;

  @Uint64()
  external int maxEncodedBytes;

  @Uint64()
  external int maxUndoDepth;
}

final class QwiAbiInfo extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int abiVersion;

  @Uint32()
  external int versionMajor;

  @Uint32()
  external int versionMinor;

  @Uint32()
  external int versionPatch;

  @Uint32()
  external int reserved;

  external Pointer<Utf8> libraryId;

  external Pointer<Utf8> versionString;
}

/// QwiAbiCheck with the nested QwiPublicLayout flattened into 14 uint32
/// fields.  The nested C struct is 56 bytes with 4-byte alignment and starts
/// at offset 24, so the flattened offsets are identical; the ABI gate compares
/// every value with the library's compiled sizeof/_Alignof.
final class QwiAbiCheck extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int abiVersion;

  external Pointer<Utf8> libraryId;

  @Uint32()
  external int versionMajor;

  @Uint32()
  external int reserved;

  // QwiPublicLayout layout; (in declaration order)
  @Uint32()
  external int contextOptionsSize;

  @Uint32()
  external int contextOptionsAlign;

  @Uint32()
  external int abiInfoSize;

  @Uint32()
  external int abiInfoAlign;

  @Uint32()
  external int abiCheckSize;

  @Uint32()
  external int abiCheckAlign;

  @Uint32()
  external int errorInfoSize;

  @Uint32()
  external int errorInfoAlign;

  @Uint32()
  external int instanceInfoSize;

  @Uint32()
  external int instanceInfoAlign;

  @Uint32()
  external int bufferInfoSize;

  @Uint32()
  external int bufferInfoAlign;

  @Uint32()
  external int capabilitySize;

  @Uint32()
  external int capabilityAlign;
}

final class QwiErrorInfo extends Struct {
  @Uint32()
  external int structSize;

  @Int32()
  external int status;

  @Int32()
  external int category;

  @Uint32()
  external int reserved;

  external Pointer<Utf8> operation;

  external Pointer<Utf8> message;

  external Pointer<Utf8> detail;
}

final class QwiInstanceInfo extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int reserved;

  @Array(qwiIdMax)
  external Array<Uint8> id;

  @Array(qwiIdMax)
  external Array<Uint8> resource;

  @Int64()
  external int x;

  @Int64()
  external int y;

  @Int64()
  external int order;
}

final class QwiBufferInfo extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int format;

  @Uint32()
  external int width;

  @Uint32()
  external int height;

  @Uint64()
  external int size;
}

final class QwiCapability extends Struct {
  external Pointer<Utf8> id;
  external Pointer<Utf8> summary;
}

/// QwiSnapshotDiagnostics (M3, 16 bytes): provenance/loss/metadata/orientation
/// facts and current-canvas opacity for a snapshot.
final class QwiSnapshotDiagnostics extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int flags;

  @Uint32()
  external int sourceFormat;

  @Uint32()
  external int exifOrientation;
}

/// QwiEncodeDiagnostics (M3, 16 bytes): target loss/opaque/metadata/orientation
/// policy facts for qwi_encode().
final class QwiEncodeDiagnostics extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int format;

  @Uint32()
  external int flags;

  @Uint32()
  external int reserved;
}

// ---------------------------------------------------------------------------
// Native/Dart function signature pairs
// ---------------------------------------------------------------------------

typedef _AbiVersionC = Uint32 Function();
typedef _AbiVersionD = int Function();
typedef _AbiLibraryIdC = Pointer<Utf8> Function();
typedef _AbiLibraryIdD = Pointer<Utf8> Function();
typedef _AbiCheckC = Int32 Function(Pointer<QwiAbiCheck>, Pointer<QwiAbiInfo>);
typedef _AbiCheckD = int Function(Pointer<QwiAbiCheck>, Pointer<QwiAbiInfo>);
typedef _CapabilitiesC = Pointer<QwiCapability> Function();
typedef _CapabilitiesD = Pointer<QwiCapability> Function();
typedef _ErrorGetC = Int32 Function(Pointer<QwiErrorInfo>);
typedef _ErrorGetD = int Function(Pointer<QwiErrorInfo>);
typedef _ContextCreateC = Int32 Function(
    Pointer<QwiContextOptions>, Pointer<Pointer<QwiContext>>);
typedef _ContextCreateD = int Function(
    Pointer<QwiContextOptions>, Pointer<Pointer<QwiContext>>);
typedef _ContextReleaseC = Void Function(Pointer<QwiContext>);
typedef _ContextReleaseD = void Function(Pointer<QwiContext>);
typedef _FromRgbaC = Int32 Function(Pointer<QwiContext>, Uint32, Uint32, Pointer<Uint8>,
    UintPtr, Pointer<Pointer<QwiProject>>);
typedef _FromRgbaD = int Function(Pointer<QwiContext>, int, int, Pointer<Uint8>, int,
    Pointer<Pointer<QwiProject>>);
typedef _OpenBytesC = Int32 Function(
    Pointer<QwiContext>, Pointer<Uint8>, UintPtr, Pointer<Pointer<QwiProject>>);
typedef _OpenBytesD = int Function(
    Pointer<QwiContext>, Pointer<Uint8>, int, Pointer<Pointer<QwiProject>>);
typedef _OpenIrC = Int32 Function(Pointer<QwiContext>, Pointer<Uint8>, UintPtr, Int32,
    Pointer<Pointer<QwiProject>>);
typedef _OpenIrD = int Function(
    Pointer<QwiContext>, Pointer<Uint8>, int, int, Pointer<Pointer<QwiProject>>);
typedef _ProjectReleaseC = Void Function(Pointer<QwiProject>);
typedef _ProjectReleaseD = void Function(Pointer<QwiProject>);
typedef _SnapshotC = Int32 Function(Pointer<QwiProject>, Pointer<Pointer<QwiSnapshot>>);
typedef _SnapshotD = int Function(Pointer<QwiProject>, Pointer<Pointer<QwiSnapshot>>);
typedef _SnapshotReleaseC = Void Function(Pointer<QwiSnapshot>);
typedef _SnapshotReleaseD = void Function(Pointer<QwiSnapshot>);
typedef _ListInstancesC = Int32 Function(
    Pointer<QwiSnapshot>, Pointer<QwiInstanceInfo>, UintPtr, Pointer<UintPtr>);
typedef _ListInstancesD = int Function(
    Pointer<QwiSnapshot>, Pointer<QwiInstanceInfo>, int, Pointer<UintPtr>);
typedef _DuplicateC = Int32 Function(
    Pointer<QwiProject>, Pointer<Utf8>, Int64, Int64, Pointer<QwiInstanceInfo>);
typedef _DuplicateD = int Function(
    Pointer<QwiProject>, Pointer<Utf8>, int, int, Pointer<QwiInstanceInfo>);
typedef _ApplyC = Int32 Function(Pointer<QwiProject>, Pointer<Utf8>, Int32);
typedef _ApplyD = int Function(Pointer<QwiProject>, Pointer<Utf8>, int);
typedef _UndoC = Int32 Function(Pointer<QwiProject>);
typedef _UndoD = int Function(Pointer<QwiProject>);
typedef _RenderC = Int32 Function(Pointer<QwiSnapshot>, Pointer<Pointer<QwiBuffer>>);
typedef _RenderD = int Function(Pointer<QwiSnapshot>, Pointer<Pointer<QwiBuffer>>);
typedef _EncodeC = Int32 Function(
    Pointer<QwiSnapshot>, Int32, Pointer<Pointer<QwiBuffer>>);
typedef _EncodeD = int Function(Pointer<QwiSnapshot>, int, Pointer<Pointer<QwiBuffer>>);
typedef _SaveIrC = Int32 Function(
    Pointer<QwiSnapshot>, Int32, Pointer<Pointer<QwiBuffer>>);
typedef _SaveIrD = int Function(Pointer<QwiSnapshot>, int, Pointer<Pointer<QwiBuffer>>);
typedef _BufferDataC = Pointer<Uint8> Function(Pointer<QwiBuffer>, Pointer<UintPtr>);
typedef _BufferDataD = Pointer<Uint8> Function(Pointer<QwiBuffer>, Pointer<UintPtr>);
typedef _BufferInfoC = Int32 Function(Pointer<QwiBuffer>, Pointer<QwiBufferInfo>);
typedef _BufferInfoD = int Function(Pointer<QwiBuffer>, Pointer<QwiBufferInfo>);
typedef _BufferReleaseC = Void Function(Pointer<QwiBuffer>);
typedef _BufferReleaseD = void Function(Pointer<QwiBuffer>);
typedef _CropC = Int32 Function(Pointer<QwiProject>, Int64, Int64, Uint32, Uint32);
typedef _CropD = int Function(Pointer<QwiProject>, int, int, int, int);
typedef _RotateC = Int32 Function(Pointer<QwiProject>, Uint32);
typedef _RotateD = int Function(Pointer<QwiProject>, int);
typedef _ScaleC = Int32 Function(Pointer<QwiProject>, Uint32, Uint32);
typedef _ScaleD = int Function(Pointer<QwiProject>, int, int);
typedef _SnapshotDiagnosticsC = Int32 Function(
    Pointer<QwiSnapshot>, Pointer<QwiSnapshotDiagnostics>);
typedef _SnapshotDiagnosticsD = int Function(
    Pointer<QwiSnapshot>, Pointer<QwiSnapshotDiagnostics>);
typedef _EncodeDiagnosticsC = Int32 Function(Int32, Pointer<QwiEncodeDiagnostics>);
typedef _EncodeDiagnosticsD = int Function(int, Pointer<QwiEncodeDiagnostics>);

// ---------------------------------------------------------------------------
// Small allocation helpers
// ---------------------------------------------------------------------------

T _withNativeBytes<T>(Uint8List bytes, T Function(Pointer<Uint8> data, int length) action) {
  final int count = bytes.isEmpty ? 1 : bytes.length;
  final Pointer<Uint8> data = calloc<Uint8>(count);
  try {
    if (bytes.isNotEmpty) {
      data.asTypedList(bytes.length).setAll(0, bytes);
    }
    return action(data, bytes.length);
  } finally {
    calloc.free(data);
  }
}

String _pointerString(Pointer<Utf8> pointer) {
  if (pointer.address == 0) {
    return '';
  }
  return pointer.toDartString();
}

String _statusToken(int status) {
  switch (status) {
    case qwiOk:
      return 'ok';
    case qwiEInvalidArgument:
      return 'invalid_argument';
    case qwiELibrary:
      return 'library';
    case qwiEAbi:
      return 'abi';
    case qwiECorrupt:
      return 'corrupt';
    case qwiEUnsupported:
      return 'unsupported';
    case qwiELimit:
      return 'limit';
    case qwiENomem:
      return 'nomem';
    case qwiEClosed:
      return 'closed';
    case qwiEInternal:
      return 'internal';
    case qwiEState:
      return 'state';
    case qwiENotFound:
      return 'not_found';
    case qwiEOutOfRange:
      return 'out_of_range';
    case qwiECancelled:
      return 'cancelled';
    case qwiEFidelity:
      return 'fidelity';
    default:
      return 'unknown';
  }
}

/// One instance read from the native list.  `order` is the ascending unique
/// paint order; the public Dart contract `Instance` record omits it.
typedef NativeInstance = ({String id, String resource, int x, int y, int order});

// ---------------------------------------------------------------------------
// QuirewiseNativeLibrary
// ---------------------------------------------------------------------------

/// Owns one native context and all bound function pointers.  This class is an
/// implementation detail of [QuirewiseImageRuntime]; it is not exported from
/// the public library.
class QuirewiseNativeLibrary {
  final DynamicLibrary _library;

  QuirewiseNativeLibrary._({
    required DynamicLibrary library,
    required this.libraryPath,
    required this.librarySha256,
    required this.identity,
    required this.abiVersion,
    required _AbiCheckD abiCheckFn,
    required _CapabilitiesD capabilitiesFn,
    required _ErrorGetD errorGetFn,
    required _ContextCreateD contextCreateFn,
    required _ContextReleaseD contextReleaseFn,
    required _FromRgbaD fromRgbaFn,
    required _OpenBytesD openBytesFn,
    required _OpenIrD openIrFn,
    required _ProjectReleaseD projectReleaseFn,
    required _SnapshotD snapshotFn,
    required _SnapshotReleaseD snapshotReleaseFn,
    required _ListInstancesD listInstancesFn,
    required _DuplicateD duplicateFn,
    required _ApplyD applyFn,
    required _UndoD undoFn,
    required _RenderD renderFn,
    required _EncodeD encodeFn,
    required _SaveIrD saveIrFn,
    required _BufferDataD bufferDataFn,
    required _BufferInfoD bufferInfoFn,
    required _BufferReleaseD bufferReleaseFn,
    required _CropD cropFn,
    required _RotateD rotateFn,
    required _ScaleD scaleFn,
    required _SnapshotDiagnosticsD snapshotDiagnosticsFn,
    required _EncodeDiagnosticsD encodeDiagnosticsFn,
  })  : _library = library,
        _abiCheckFn = abiCheckFn,
        _capabilitiesFn = capabilitiesFn,
        _errorGetFn = errorGetFn,
        _contextCreateFn = contextCreateFn,
        _contextReleaseFn = contextReleaseFn,
        _fromRgbaFn = fromRgbaFn,
        _openBytesFn = openBytesFn,
        _openIrFn = openIrFn,
        _projectReleaseFn = projectReleaseFn,
        _snapshotFn = snapshotFn,
        _snapshotReleaseFn = snapshotReleaseFn,
        _listInstancesFn = listInstancesFn,
        _duplicateFn = duplicateFn,
        _applyFn = applyFn,
        _undoFn = undoFn,
        _renderFn = renderFn,
        _encodeFn = encodeFn,
        _saveIrFn = saveIrFn,
        _bufferDataFn = bufferDataFn,
        _bufferInfoFn = bufferInfoFn,
        _bufferReleaseFn = bufferReleaseFn,
        _cropFn = cropFn,
        _rotateFn = rotateFn,
        _scaleFn = scaleFn,
        _snapshotDiagnosticsFn = snapshotDiagnosticsFn,
        _encodeDiagnosticsFn = encodeDiagnosticsFn;

  /// Absolute path of the explicitly loaded native library.
  final String libraryPath;

  /// Lower-case hex SHA-256 of the loaded file (computed in Dart).
  final String librarySha256;

  /// Identity reported by qwi_abi_library_id(); always "quirewise_image_sdk".
  final String identity;

  /// ABI major reported by qwi_abi_version() and confirmed by the layout gate.
  final int abiVersion;

  final _AbiCheckD _abiCheckFn;
  final _CapabilitiesD _capabilitiesFn;
  final _ErrorGetD _errorGetFn;
  final _ContextCreateD _contextCreateFn;
  final _ContextReleaseD _contextReleaseFn;
  final _FromRgbaD _fromRgbaFn;
  final _OpenBytesD _openBytesFn;
  final _OpenIrD _openIrFn;
  final _ProjectReleaseD _projectReleaseFn;
  final _SnapshotD _snapshotFn;
  final _SnapshotReleaseD _snapshotReleaseFn;
  final _ListInstancesD _listInstancesFn;
  final _DuplicateD _duplicateFn;
  final _ApplyD _applyFn;
  final _UndoD _undoFn;
  final _RenderD _renderFn;
  final _EncodeD _encodeFn;
  final _SaveIrD _saveIrFn;
  final _BufferDataD _bufferDataFn;
  final _BufferInfoD _bufferInfoFn;
  final _BufferReleaseD _bufferReleaseFn;
  final _CropD _cropFn;
  final _RotateD _rotateFn;
  final _ScaleD _scaleFn;
  final _SnapshotDiagnosticsD _snapshotDiagnosticsFn;
  final _EncodeDiagnosticsD _encodeDiagnosticsFn;

  Pointer<QwiContext>? _context;
  bool _closed = false;
  String _reportedVersion = '';

  bool get isClosed => _closed;

  /// Native release version reported by qwi_abi_check() (e.g. "0.2.0").
  String get versionString => _reportedVersion;

  // -- Loading --------------------------------------------------------------

  /// Load the native library from an explicit path.
  ///
  /// There is no fallback to environment variables, default names, search
  /// paths or another located copy: a failure to open, a missing identity
  /// symbol, a wrong ABI major, a wrong identity string, a missing required
  /// symbol, a structure layout mismatch or a context option rejection all
  /// throw instead of retrying elsewhere.
  static QuirewiseNativeLibrary load({
    required String libraryPath,
    QuirewiseImageLimits limits = const QuirewiseImageLimits(),
  }) {
    if (libraryPath.trim().isEmpty) {
      throw ArgumentError.value(
        libraryPath,
        'libraryPath',
        'an explicit path to the native quirewise_image_sdk library is required',
      );
    }
    final File file = File(libraryPath);
    final String absolutePath = file.absolute.path;
    if (!file.existsSync()) {
      throw QuirewiseLibraryLoadException(
        path: absolutePath,
        cause: 'file does not exist (explicit path; no fallback is attempted)',
      );
    }

    final DynamicLibrary library;
    try {
      library = DynamicLibrary.open(absolutePath);
    } catch (error) {
      throw QuirewiseLibraryLoadException(path: absolutePath, cause: error);
    }

    // Step 1: ABI major probe.  Only qwi_abi_version is resolved and called.
    _AbiVersionD? abiVersionFn;
    try {
      abiVersionFn = library.lookupFunction<_AbiVersionC, _AbiVersionD>('qwi_abi_version');
    } on ArgumentError {
      abiVersionFn = null;
    }
    if (abiVersionFn == null) {
      throw QuirewiseIncompatibleLibraryException(
        path: absolutePath,
        reason: 'does not export qwi_abi_version; this file is not the Quirewise '
            'Image SDK (no fallback to another library is attempted)',
      );
    }
    final int reportedAbi = abiVersionFn();
    if (reportedAbi != qwiAbiVersion) {
      throw QuirewiseIncompatibleLibraryException(
        path: absolutePath,
        reportedAbi: reportedAbi,
        expectedAbi: qwiAbiVersion,
        reason: 'qwi_abi_version() reported ABI $reportedAbi; this binding requires '
            'ABI $qwiAbiVersion (older/newer ABIs are rejected, never used as a fallback)',
      );
    }

    // Step 2: identity probe.
    _AbiLibraryIdD? idFn;
    try {
      idFn =
          library.lookupFunction<_AbiLibraryIdC, _AbiLibraryIdD>('qwi_abi_library_id');
    } on ArgumentError {
      idFn = null;
    }
    if (idFn == null) {
      throw QuirewiseIncompatibleLibraryException(
        path: absolutePath,
        reportedAbi: reportedAbi,
        expectedAbi: qwiAbiVersion,
        reason: 'reports ABI $reportedAbi but does not export qwi_abi_library_id; '
            'library identity cannot be established',
      );
    }
    final String identity = _pointerString(idFn());
    if (identity != qwiLibraryId) {
      throw QuirewiseIncompatibleLibraryException(
        path: absolutePath,
        reportedAbi: reportedAbi,
        expectedAbi: qwiAbiVersion,
        reason: 'qwi_abi_library_id() reported "$identity"; this binding requires '
            '"$qwiLibraryId" (wrong library; no fallback is attempted)',
      );
    }

    // Step 3: eagerly resolve every required ABI 1 symbol.  `bind` takes an
    // explicit lookup closure (dart:ffi requires concrete native function
    // types at the lookupFunction call site; a type parameter cannot be used
    // there), and reports a missing symbol with the library path and name.
    D bind<D extends Function>(String symbol, D Function() lookup) {
      try {
        return lookup();
      } on ArgumentError {
        throw QuirewiseIncompatibleLibraryException(
          path: absolutePath,
          reportedAbi: reportedAbi,
          expectedAbi: qwiAbiVersion,
          reason: 'reports the Quirewise Image SDK identity and ABI but does not export '
              'required symbol $symbol; the library is incomplete or from an '
              'incompatible build',
        );
      }
    }

    final String sha256;
    try {
      sha256 = sha256Hex(file.readAsBytesSync());
    } catch (error) {
      throw QuirewiseLibraryLoadException(
        path: absolutePath,
        cause: 'cannot read the library file to compute its SHA-256: $error',
      );
    }

    final QuirewiseNativeLibrary native = QuirewiseNativeLibrary._(
      library: library,
      libraryPath: absolutePath,
      librarySha256: sha256,
      identity: identity,
      abiVersion: reportedAbi,
      abiCheckFn: bind<_AbiCheckD>('qwi_abi_check',
          () => library.lookupFunction<_AbiCheckC, _AbiCheckD>('qwi_abi_check')),
      capabilitiesFn: bind<_CapabilitiesD>('qwi_capabilities',
          () => library.lookupFunction<_CapabilitiesC, _CapabilitiesD>('qwi_capabilities')),
      errorGetFn: bind<_ErrorGetD>('qwi_error_get',
          () => library.lookupFunction<_ErrorGetC, _ErrorGetD>('qwi_error_get')),
      contextCreateFn: bind<_ContextCreateD>('qwi_context_create',
          () => library.lookupFunction<_ContextCreateC, _ContextCreateD>(
              'qwi_context_create')),
      contextReleaseFn: bind<_ContextReleaseD>('qwi_context_release',
          () => library.lookupFunction<_ContextReleaseC, _ContextReleaseD>(
              'qwi_context_release')),
      fromRgbaFn: bind<_FromRgbaD>('qwi_from_rgba',
          () => library.lookupFunction<_FromRgbaC, _FromRgbaD>('qwi_from_rgba')),
      openBytesFn: bind<_OpenBytesD>('qwi_open_bytes',
          () => library.lookupFunction<_OpenBytesC, _OpenBytesD>('qwi_open_bytes')),
      openIrFn: bind<_OpenIrD>('qwi_open_ir',
          () => library.lookupFunction<_OpenIrC, _OpenIrD>('qwi_open_ir')),
      projectReleaseFn: bind<_ProjectReleaseD>('qwi_project_release',
          () => library.lookupFunction<_ProjectReleaseC, _ProjectReleaseD>(
              'qwi_project_release')),
      snapshotFn: bind<_SnapshotD>('qwi_snapshot',
          () => library.lookupFunction<_SnapshotC, _SnapshotD>('qwi_snapshot')),
      snapshotReleaseFn: bind<_SnapshotReleaseD>('qwi_snapshot_release',
          () => library.lookupFunction<_SnapshotReleaseC, _SnapshotReleaseD>(
              'qwi_snapshot_release')),
      listInstancesFn: bind<_ListInstancesD>('qwi_list_instances',
          () => library.lookupFunction<_ListInstancesC, _ListInstancesD>(
              'qwi_list_instances')),
      duplicateFn: bind<_DuplicateD>('qwi_duplicate',
          () => library.lookupFunction<_DuplicateC, _DuplicateD>('qwi_duplicate')),
      applyFn: bind<_ApplyD>('qwi_apply',
          () => library.lookupFunction<_ApplyC, _ApplyD>('qwi_apply')),
      undoFn: bind<_UndoD>('qwi_undo',
          () => library.lookupFunction<_UndoC, _UndoD>('qwi_undo')),
      renderFn: bind<_RenderD>('qwi_render',
          () => library.lookupFunction<_RenderC, _RenderD>('qwi_render')),
      encodeFn: bind<_EncodeD>('qwi_encode',
          () => library.lookupFunction<_EncodeC, _EncodeD>('qwi_encode')),
      saveIrFn: bind<_SaveIrD>('qwi_save_ir',
          () => library.lookupFunction<_SaveIrC, _SaveIrD>('qwi_save_ir')),
      bufferDataFn: bind<_BufferDataD>('qwi_buffer_data',
          () => library.lookupFunction<_BufferDataC, _BufferDataD>('qwi_buffer_data')),
      bufferInfoFn: bind<_BufferInfoD>('qwi_buffer_info',
          () => library.lookupFunction<_BufferInfoC, _BufferInfoD>('qwi_buffer_info')),
      bufferReleaseFn: bind<_BufferReleaseD>('qwi_buffer_release',
          () => library.lookupFunction<_BufferReleaseC, _BufferReleaseD>(
              'qwi_buffer_release')),
      cropFn: bind<_CropD>('qwi_crop',
          () => library.lookupFunction<_CropC, _CropD>('qwi_crop')),
      rotateFn: bind<_RotateD>('qwi_rotate',
          () => library.lookupFunction<_RotateC, _RotateD>('qwi_rotate')),
      scaleFn: bind<_ScaleD>('qwi_scale',
          () => library.lookupFunction<_ScaleC, _ScaleD>('qwi_scale')),
      snapshotDiagnosticsFn: bind<_SnapshotDiagnosticsD>('qwi_snapshot_diagnostics',
          () => library.lookupFunction<_SnapshotDiagnosticsC, _SnapshotDiagnosticsD>(
              'qwi_snapshot_diagnostics')),
      encodeDiagnosticsFn: bind<_EncodeDiagnosticsD>('qwi_encode_diagnostics',
          () => library.lookupFunction<_EncodeDiagnosticsC, _EncodeDiagnosticsD>(
              'qwi_encode_diagnostics')),
    );

    // Step 4: structure size/alignment gate and library identity confirmation.
    native._establishAbi();
    // Step 5: native context with validated limits.
    native._createContext(limits);
    return native;
  }

  // -- Error helpers ---------------------------------------------------------

  String _readNativeErrorText() {
    final Pointer<QwiErrorInfo> info = calloc<QwiErrorInfo>();
    try {
      _errorGetFn(info);
      final QwiErrorInfo e = info.ref;
      final String operation = _pointerString(e.operation);
      final String message = _pointerString(e.message);
      final String detail = _pointerString(e.detail);
      return '$operation: $message${detail.isEmpty ? '' : ' [$detail]'}';
    } finally {
      calloc.free(info);
    }
  }

  Never _throwNativeError() {
    final Pointer<QwiErrorInfo> info = calloc<QwiErrorInfo>();
    try {
      final int status = _errorGetFn(info);
      final QwiErrorInfo e = info.ref;
      final String operation = _pointerString(e.operation);
      final String message = _pointerString(e.message);
      final String detail = _pointerString(e.detail);
      throw ImageSdkError(
        code: failureFromNativeCategory(e.category),
        operation: operation.isEmpty ? 'qwi' : operation,
        message: message.isEmpty
            ? 'native call failed (${_statusToken(status)})'
            : message,
        detail: detail,
        status: status,
        statusName: _statusToken(status),
      );
    } finally {
      calloc.free(info);
    }
  }

  // -- ABI gate --------------------------------------------------------------

  void _establishAbi() {
    // Dart-side layout facts for the 64-bit ABI.  If any differs from the
    // native header, the binding refuses to continue instead of reading
    // structures with wrong offsets.
    final int contextOptionsSize = sizeOf<QwiContextOptions>();
    final int abiInfoSize = sizeOf<QwiAbiInfo>();
    final int abiCheckSize = sizeOf<QwiAbiCheck>();
    final int errorInfoSize = sizeOf<QwiErrorInfo>();
    final int instanceInfoSize = sizeOf<QwiInstanceInfo>();
    final int bufferInfoSize = sizeOf<QwiBufferInfo>();
    final int capabilitySize = sizeOf<QwiCapability>();
    final int snapshotDiagnosticsSize = sizeOf<QwiSnapshotDiagnostics>();
    final int encodeDiagnosticsSize = sizeOf<QwiEncodeDiagnostics>();

    final bool sizesMatch = contextOptionsSize == 48 &&
        abiInfoSize == 40 &&
        abiCheckSize == 80 &&
        errorInfoSize == 40 &&
        instanceInfoSize == 544 &&
        bufferInfoSize == 24 &&
        capabilitySize == 16 &&
        snapshotDiagnosticsSize == 16 &&
        encodeDiagnosticsSize == 16;
    if (!sizesMatch) {
      throw QuirewiseIncompatibleLibraryException(
        path: libraryPath,
        reportedAbi: abiVersion,
        expectedAbi: qwiAbiVersion,
        reason: 'Dart FFI structure layout does not match the 64-bit ABI 1 layout '
            '(sizes: options=$contextOptionsSize abiInfo=$abiInfoSize '
            'abiCheck=$abiCheckSize errorInfo=$errorInfoSize '
            'instanceInfo=$instanceInfoSize bufferInfo=$bufferInfoSize '
            'capability=$capabilitySize snapshotDiagnostics=$snapshotDiagnosticsSize '
            'encodeDiagnostics=$encodeDiagnosticsSize); this binding supports 64-bit '
            'targets only',
      );
    }

    const int align = 8; // all public structures contain 8-byte fields/pointers
    final Pointer<QwiAbiCheck> check = calloc<QwiAbiCheck>();
    final Pointer<QwiAbiInfo> info = calloc<QwiAbiInfo>();
    final Pointer<Utf8> identity = qwiLibraryId.toNativeUtf8();
    try {
      check.ref
        ..structSize = abiCheckSize
        ..abiVersion = qwiAbiVersion
        ..libraryId = identity
        ..versionMajor = 0 // ABI major is always gated; release major is informational
        ..reserved = 0
        ..contextOptionsSize = contextOptionsSize
        ..contextOptionsAlign = align
        ..abiInfoSize = abiInfoSize
        ..abiInfoAlign = align
        ..abiCheckSize = abiCheckSize
        ..abiCheckAlign = align
        ..errorInfoSize = errorInfoSize
        ..errorInfoAlign = align
        ..instanceInfoSize = instanceInfoSize
        ..instanceInfoAlign = align
        ..bufferInfoSize = bufferInfoSize
        ..bufferInfoAlign = align
        ..capabilitySize = capabilitySize
        ..capabilityAlign = align;

      final int status = _abiCheckFn(check, info);
      if (status != qwiOk) {
        final String detail = _readNativeErrorText();
        throw QuirewiseIncompatibleLibraryException(
          path: libraryPath,
          reportedAbi: abiVersion,
          expectedAbi: qwiAbiVersion,
          reason: 'qwi_abi_check() rejected the library: $detail',
        );
      }
      final QwiAbiInfo got = info.ref;
      final String gotVersion = _pointerString(got.versionString);
      final String gotIdentity = _pointerString(got.libraryId);
      if (got.structSize != abiInfoSize ||
          got.abiVersion != qwiAbiVersion ||
          gotIdentity != qwiLibraryId) {
        throw QuirewiseIncompatibleLibraryException(
          path: libraryPath,
          reportedAbi: got.abiVersion,
          expectedAbi: qwiAbiVersion,
          reason: 'qwi_abi_check() succeeded but returned inconsistent info '
              '(structSize=${got.structSize}, abi=${got.abiVersion}, identity="$gotIdentity")',
        );
      }
      if (gotVersion.isEmpty) {
        throw QuirewiseIncompatibleLibraryException(
          path: libraryPath,
          reason: 'qwi_abi_check() reported an empty version string',
        );
      }
      _reportedVersion = gotVersion;
    } finally {
      calloc.free(check);
      calloc.free(info);
      malloc.free(identity);
    }
  }

  void _createContext(QuirewiseImageLimits limits) {
    if (limits.maxDimension < 0 || limits.maxDimension > 0xffffffff) {
      throw ImageSdkError(
        code: ImageFailure.invalidArgument,
        operation: 'load',
        message: 'maxDimension must be in 0..4294967295 (got ${limits.maxDimension})',
        detail: 'options.max_dimension',
        status: qwiEInvalidArgument,
        statusName: 'invalid_argument',
      );
    }
    if (limits.maxInstances < 0 || limits.maxInstances > 0xffffffff) {
      throw ImageSdkError(
        code: ImageFailure.invalidArgument,
        operation: 'load',
        message: 'maxInstances must be in 0..4294967295 (got ${limits.maxInstances})',
        detail: 'options.max_instances',
        status: qwiEInvalidArgument,
        statusName: 'invalid_argument',
      );
    }
    if (limits.maxPixels < 0) {
      throw ImageSdkError(
        code: ImageFailure.invalidArgument,
        operation: 'load',
        message: 'maxPixels must be non-negative (got ${limits.maxPixels})',
        detail: 'options.max_pixels',
        status: qwiEInvalidArgument,
        statusName: 'invalid_argument',
      );
    }
    if (limits.maxEncodedBytes < 0) {
      throw ImageSdkError(
        code: ImageFailure.invalidArgument,
        operation: 'load',
        message: 'maxEncodedBytes must be non-negative (got ${limits.maxEncodedBytes})',
        detail: 'options.max_encoded_bytes',
        status: qwiEInvalidArgument,
        statusName: 'invalid_argument',
      );
    }
    if (limits.maxUndoDepth < 0) {
      throw ImageSdkError(
        code: ImageFailure.invalidArgument,
        operation: 'load',
        message: 'maxUndoDepth must be non-negative (got ${limits.maxUndoDepth})',
        detail: 'options.max_undo_depth',
        status: qwiEInvalidArgument,
        statusName: 'invalid_argument',
      );
    }

    final Pointer<QwiContextOptions> options = calloc<QwiContextOptions>();
    final Pointer<Pointer<QwiContext>> out = calloc<Pointer<QwiContext>>();
    try {
      options.ref
        ..structSize = sizeOf<QwiContextOptions>()
        ..abiVersion = qwiAbiVersion
        ..maxDimension = limits.maxDimension
        ..maxInstances = limits.maxInstances
        ..reserved = 0
        ..maxPixels = limits.maxPixels
        ..maxEncodedBytes = limits.maxEncodedBytes
        ..maxUndoDepth = limits.maxUndoDepth;
      final int status = _contextCreateFn(options, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final Pointer<QwiContext> context = out.value;
      if (context.address == 0) {
        throw ImageSdkError(
          code: ImageFailure.internal,
          operation: 'qwi_context_create',
          message: 'native context creation returned a NULL handle',
          detail: 'internal.state',
          status: qwiEInternal,
          statusName: 'internal',
        );
      }
      _context = context;
    } finally {
      calloc.free(options);
      calloc.free(out);
    }
  }

  // -- Runtime ---------------------------------------------------------------

  Pointer<QwiContext> _requireContext() {
    final Pointer<QwiContext>? context = _context;
    if (_closed || context == null) {
      throw ImageSdkError.closed('runtime', 'the image runtime');
    }
    return context;
  }

  /// Static capability ids published by the native library.  Only tested
  /// features are listed; absence means "not supported in ABI 1".
  List<String> capabilities() {
    final Pointer<QwiCapability> table = _capabilitiesFn();
    final List<String> ids = <String>[];
    if (table.address == 0) {
      return List<String>.unmodifiable(ids);
    }
    for (int index = 0; index < 256; index++) {
      final QwiCapability entry = (table + index).ref;
      if (entry.id.address == 0) {
        break;
      }
      ids.add(entry.id.toDartString());
    }
    return List<String>.unmodifiable(ids);
  }

  /// Releases the native context and every handle still attached to it.  The
  /// Dart runtime closes its tracked projects/snapshots before calling this.
  void close() {
    if (_closed) {
      return;
    }
    _closed = true;
    final Pointer<QwiContext>? context = _context;
    _context = null;
    if (context != null && context.address != 0) {
      _contextReleaseFn(context);
    }
  }

  // -- Content ---------------------------------------------------------------

  Pointer<QwiProject> fromRgba(int width, int height, Uint8List rgba) {
    final Pointer<QwiContext> context = _requireContext();
    if (width < 0 || width > 0xffffffff || height < 0 || height > 0xffffffff) {
      throw ImageSdkError(
        code: ImageFailure.outOfRange,
        operation: 'qwi_from_rgba',
        message: 'width and height must fit a 32-bit pixel dimension '
            '(got ${width}x$height)',
        detail: 'geometry.dimension',
        status: qwiEOutOfRange,
        statusName: 'out_of_range',
      );
    }
    final Pointer<Pointer<QwiProject>> out = calloc<Pointer<QwiProject>>();
    try {
      return _withNativeBytes<Pointer<QwiProject>>(rgba, (data, length) {
        final int status = _fromRgbaFn(context, width, height, data, length, out);
        if (status != qwiOk) {
          _throwNativeError();
        }
        final Pointer<QwiProject> project = out.value;
        if (project.address == 0) {
          throw ImageSdkError(
            code: ImageFailure.internal,
            operation: 'qwi_from_rgba',
            message: 'native fromRgba reported success without publishing a project',
            detail: 'internal.state',
            status: qwiEInternal,
            statusName: 'internal',
          );
        }
        return project;
      });
    } finally {
      calloc.free(out);
    }
  }

  // Resolve optional ABI 1 additions only after the identity and capability
  // checks, keeping the original editing path usable on earlier libraries.
  void _requireFeature(String id) {
    if (!capabilities().contains(id)) {
      throw ImageSdkError(code: ImageFailure.unsupported, operation: id,
          message: 'This library does not provide $id', detail: 'capability.missing',
          status: qwiEUnsupported, statusName: 'unsupported');
    }
  }

  (Pointer<QwiPreview>, int) openPreview(Uint8List bytes, int budget) {
    final context = _requireContext();
    _requireFeature('preview.indexed');
    final open = _library.lookupFunction<
        Int32 Function(Pointer<QwiContext>, Pointer<Uint8>, UintPtr, Uint64,
            Pointer<Pointer<QwiPreview>>, Pointer<UintPtr>),
        int Function(Pointer<QwiContext>, Pointer<Uint8>, int, int,
            Pointer<Pointer<QwiPreview>>, Pointer<UintPtr>)>('qwi_preview_open');
    final out = calloc<Pointer<QwiPreview>>();
    final count = calloc<UintPtr>();
    try {
      return _withNativeBytes(bytes, (data, length) {
        if (open(context, data, length, budget, out, count) != qwiOk) {
          _throwNativeError();
        }
        return (out.value, count.value);
      });
    } finally {
      calloc.free(out);
      calloc.free(count);
    }
  }

  void releasePreview(Pointer<QwiPreview> preview) {
    _library.lookupFunction<Void Function(Pointer<QwiPreview>),
        void Function(Pointer<QwiPreview>)>('qwi_preview_release')(preview);
  }

  ({int delayMs, int? loops}) previewTiming(Pointer<QwiPreview> preview, int index) {
    final timing = _library.lookupFunction<
        Int32 Function(Pointer<QwiPreview>, UintPtr, Pointer<Uint32>,
            Pointer<Uint32>, Pointer<Int32>),
        int Function(Pointer<QwiPreview>, int, Pointer<Uint32>,
            Pointer<Uint32>, Pointer<Int32>)>('qwi_preview_timing');
    final delay = calloc<Uint32>();
    final loops = calloc<Uint32>();
    final present = calloc<Int32>();
    try {
      if (timing(preview, index, delay, loops, present) != qwiOk) {
        _throwNativeError();
      }
      return (delayMs: delay.value, loops: present.value == 0 ? null : loops.value);
    } finally {
      calloc.free(delay);
      calloc.free(loops);
      calloc.free(present);
    }
  }

  ({int width, int height, Uint8List rgba}) previewRead(
      Pointer<QwiPreview> preview, int index, int x, int y, int width, int height) {
    final read = _library.lookupFunction<
        Int32 Function(Pointer<QwiPreview>, UintPtr, Uint32, Uint32, Uint32,
            Uint32, Pointer<Pointer<QwiBuffer>>),
        int Function(Pointer<QwiPreview>, int, int, int, int, int,
            Pointer<Pointer<QwiBuffer>>)>('qwi_preview_read');
    return _readRaster((out) => read(preview, index, x, y, width, height, out));
  }

  ({int width, int height, Uint8List rgba}) renderRegion(
      Pointer<QwiSnapshot> snapshot, int x, int y, int width, int height) {
    _requireFeature('render.region');
    final render = _library.lookupFunction<
        Int32 Function(Pointer<QwiSnapshot>, Uint32, Uint32, Uint32,
            Uint32, Pointer<Uint64>, Pointer<Pointer<QwiBuffer>>),
        int Function(Pointer<QwiSnapshot>, int, int, int, int,
            Pointer<Uint64>, Pointer<Pointer<QwiBuffer>>)>('qwi_render_region');
    return _readRaster((out) => render(snapshot, x, y, width, height, nullptr, out));
  }

  Pointer<QwiProject> openBytes(Uint8List encoded) {
    final Pointer<QwiContext> context = _requireContext();
    final Pointer<Pointer<QwiProject>> out = calloc<Pointer<QwiProject>>();
    try {
      return _withNativeBytes<Pointer<QwiProject>>(encoded, (data, length) {
        final int status = _openBytesFn(context, data, length, out);
        if (status != qwiOk) {
          _throwNativeError();
        }
        final Pointer<QwiProject> project = out.value;
        if (project.address == 0) {
          throw ImageSdkError(
            code: ImageFailure.internal,
            operation: 'qwi_open_bytes',
            message: 'native openBytes reported success without publishing a project',
            detail: 'internal.state',
            status: qwiEInternal,
            statusName: 'internal',
          );
        }
        return project;
      });
    } finally {
      calloc.free(out);
    }
  }

  Pointer<QwiProject> openIr(Uint8List bytes, int encoding) {
    final Pointer<QwiContext> context = _requireContext();
    final Pointer<Pointer<QwiProject>> out = calloc<Pointer<QwiProject>>();
    try {
      return _withNativeBytes<Pointer<QwiProject>>(bytes, (data, length) {
        final int status = _openIrFn(context, data, length, encoding, out);
        if (status != qwiOk) {
          _throwNativeError();
        }
        final Pointer<QwiProject> project = out.value;
        if (project.address == 0) {
          throw ImageSdkError(
            code: ImageFailure.internal,
            operation: 'qwi_open_ir',
            message: 'native openIr reported success without publishing a project',
            detail: 'internal.state',
            status: qwiEInternal,
            statusName: 'internal',
          );
        }
        return project;
      });
    } finally {
      calloc.free(out);
    }
  }

  void projectRelease(Pointer<QwiProject> project) {
    if (project.address == 0) {
      return;
    }
    _projectReleaseFn(project);
  }

  // -- Snapshots and editing -------------------------------------------------

  Pointer<QwiSnapshot> snapshot(Pointer<QwiProject> project) {
    final Pointer<Pointer<QwiSnapshot>> out = calloc<Pointer<QwiSnapshot>>();
    try {
      final int status = _snapshotFn(project, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final Pointer<QwiSnapshot> snapshot = out.value;
      if (snapshot.address == 0) {
        throw ImageSdkError(
          code: ImageFailure.internal,
          operation: 'qwi_snapshot',
          message: 'native snapshot reported success without publishing a snapshot',
          detail: 'internal.state',
          status: qwiEInternal,
          statusName: 'internal',
        );
      }
      return snapshot;
    } finally {
      calloc.free(out);
    }
  }

  void snapshotRelease(Pointer<QwiSnapshot> snapshot) {
    if (snapshot.address == 0) {
      return;
    }
    _snapshotReleaseFn(snapshot);
  }

  String _fixedString(Pointer<QwiInstanceInfo> pointer, int offset) {
    final List<int> bytes =
        pointer.cast<Uint8>().asTypedList(sizeOf<QwiInstanceInfo>());
    int end = offset;
    while (end < offset + qwiIdMax && bytes[end] != 0) {
      end++;
    }
    return utf8.decode(bytes.sublist(offset, end), allowMalformed: true);
  }

  NativeInstance _readInstance(Pointer<QwiInstanceInfo> pointer) {
    final QwiInstanceInfo info = pointer.ref;
    return (
      id: _fixedString(pointer, 8),
      resource: _fixedString(pointer, 264),
      x: info.x,
      y: info.y,
      order: info.order,
    );
  }

  List<NativeInstance> listInstances(Pointer<QwiSnapshot> snapshot) {
    final Pointer<UintPtr> countPointer = calloc<UintPtr>();
    try {
      int status = _listInstancesFn(snapshot, nullptr, 0, countPointer);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final int count = countPointer.value;
      if (count <= 0) {
        return List<NativeInstance>.unmodifiable(<NativeInstance>[]);
      }
      final Pointer<QwiInstanceInfo> entries = calloc<QwiInstanceInfo>(count);
      try {
        status = _listInstancesFn(snapshot, entries, count, countPointer);
        if (status != qwiOk) {
          _throwNativeError();
        }
        final int reported = countPointer.value;
        final List<NativeInstance> result = <NativeInstance>[];
        for (int index = 0; index < reported && index < count; index++) {
          result.add(_readInstance(entries + index));
        }
        return List<NativeInstance>.unmodifiable(result);
      } finally {
        calloc.free(entries);
      }
    } finally {
      calloc.free(countPointer);
    }
  }

  NativeInstance duplicate(
      Pointer<QwiProject> project, String instanceId, int x, int y) {
    final Pointer<QwiInstanceInfo> out = calloc<QwiInstanceInfo>();
    final Pointer<Utf8> idPointer = instanceId.toNativeUtf8();
    try {
      final int status = _duplicateFn(project, idPointer, x, y, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      return _readInstance(out);
    } finally {
      malloc.free(idPointer);
      calloc.free(out);
    }
  }

  void apply(Pointer<QwiProject> project, String instanceId, int operation) {
    final Pointer<Utf8> idPointer = instanceId.toNativeUtf8();
    try {
      final int status = _applyFn(project, idPointer, operation);
      if (status != qwiOk) {
        _throwNativeError();
      }
    } finally {
      malloc.free(idPointer);
    }
  }

  void undo(Pointer<QwiProject> project) {
    final int status = _undoFn(project);
    if (status != qwiOk) {
      _throwNativeError();
    }
  }

  // -- Outputs ---------------------------------------------------------------

  /// Reads a native buffer, copies its bytes to a Dart-owned Uint8List and
  /// releases the native buffer (ownership is transferred to this method).
  ({int format, int width, int height, Uint8List bytes}) _takeBuffer(
      Pointer<QwiBuffer> buffer) {
    final Pointer<QwiBufferInfo> info = calloc<QwiBufferInfo>();
    try {
      final int status = _bufferInfoFn(buffer, info);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final Pointer<UintPtr> sizePointer = calloc<UintPtr>();
      try {
        final Pointer<Uint8> data = _bufferDataFn(buffer, sizePointer);
        final int length = sizePointer.value;
        if (data.address == 0 && length != 0) {
          throw ImageSdkError(
            code: ImageFailure.internal,
            operation: 'qwi_buffer_data',
            message: 'native buffer has a non-zero size but a NULL data pointer',
            detail: 'internal.state',
            status: qwiEInternal,
            statusName: 'internal',
          );
        }
        final Uint8List bytes = (data.address == 0 || length == 0)
            ? Uint8List(0)
            : Uint8List.fromList(data.asTypedList(length));
        final QwiBufferInfo details = info.ref;
        return (
          format: details.format,
          width: details.width,
          height: details.height,
          bytes: bytes,
        );
      } finally {
        calloc.free(sizePointer);
      }
    } finally {
      calloc.free(info);
      _bufferReleaseFn(buffer);
    }
  }

  ({int width, int height, Uint8List rgba}) renderRaster(
      Pointer<QwiSnapshot> snapshot) => _readRaster((out) => _renderFn(snapshot, out));

  ({int width, int height, Uint8List rgba}) _readRaster(
      int Function(Pointer<Pointer<QwiBuffer>>) read) {
    final Pointer<Pointer<QwiBuffer>> out = calloc<Pointer<QwiBuffer>>();
    try {
      final int status = read(out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final Pointer<QwiBuffer> buffer = out.value;
      if (buffer.address == 0) {
        throw ImageSdkError(
          code: ImageFailure.internal,
          operation: 'qwi_render',
          message: 'native render reported success without publishing a buffer',
          detail: 'internal.state',
          status: qwiEInternal,
          statusName: 'internal',
        );
      }
      final ({int format, int width, int height, Uint8List bytes}) result =
          _takeBuffer(buffer);
      if (result.format != qwiBufferRgba8) {
        throw ImageSdkError(
          code: ImageFailure.internal,
          operation: 'qwi_render',
          message: 'native render returned buffer format ${result.format}, expected RGBA8',
          detail: 'internal.state',
          status: qwiEInternal,
          statusName: 'internal',
        );
      }
      return (width: result.width, height: result.height, rgba: result.bytes);
    } finally {
      calloc.free(out);
    }
  }

  Uint8List encode(Pointer<QwiSnapshot> snapshot, int target) {
    final Pointer<Pointer<QwiBuffer>> out = calloc<Pointer<QwiBuffer>>();
    try {
      final int status = _encodeFn(snapshot, target, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final Pointer<QwiBuffer> buffer = out.value;
      if (buffer.address == 0) {
        throw ImageSdkError(
          code: ImageFailure.internal,
          operation: 'qwi_encode',
          message: 'native encode reported success without publishing a buffer',
          detail: 'internal.state',
          status: qwiEInternal,
          statusName: 'internal',
        );
      }
      return _takeBuffer(buffer).bytes;
    } finally {
      calloc.free(out);
    }
  }

  Uint8List saveIr(Pointer<QwiSnapshot> snapshot, int encoding) {
    final Pointer<Pointer<QwiBuffer>> out = calloc<Pointer<QwiBuffer>>();
    try {
      final int status = _saveIrFn(snapshot, encoding, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final Pointer<QwiBuffer> buffer = out.value;
      if (buffer.address == 0) {
        throw ImageSdkError(
          code: ImageFailure.internal,
          operation: 'qwi_save_ir',
          message: 'native saveIr reported success without publishing a buffer',
          detail: 'internal.state',
          status: qwiEInternal,
          statusName: 'internal',
        );
      }
      return _takeBuffer(buffer).bytes;
    } finally {
      calloc.free(out);
    }
  }

  // -- M3 transforms and diagnostics ----------------------------------------

  void crop(Pointer<QwiProject> project, int x, int y, int width, int height) {
    final int status = _cropFn(project, x, y, width, height);
    if (status != qwiOk) {
      _throwNativeError();
    }
  }

  void rotate(Pointer<QwiProject> project, int quarterTurns) {
    final int status = _rotateFn(project, quarterTurns);
    if (status != qwiOk) {
      _throwNativeError();
    }
  }

  void scale(Pointer<QwiProject> project, int numerator, int denominator) {
    final int status = _scaleFn(project, numerator, denominator);
    if (status != qwiOk) {
      _throwNativeError();
    }
  }

  ({int flags, int sourceFormat, int exifOrientation}) snapshotDiagnostics(
      Pointer<QwiSnapshot> snapshot) {
    final Pointer<QwiSnapshotDiagnostics> out = calloc<QwiSnapshotDiagnostics>();
    try {
      final int status = _snapshotDiagnosticsFn(snapshot, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final QwiSnapshotDiagnostics d = out.ref;
      if (d.structSize != sizeOf<QwiSnapshotDiagnostics>()) {
        throw ImageSdkError(
          code: ImageFailure.internal,
          operation: 'qwi_snapshot_diagnostics',
          message: 'native snapshot diagnostics reported struct_size ${d.structSize}',
          detail: 'internal.state',
          status: qwiEInternal,
          statusName: 'internal',
        );
      }
      return (
        flags: d.flags,
        sourceFormat: d.sourceFormat,
        exifOrientation: d.exifOrientation,
      );
    } finally {
      calloc.free(out);
    }
  }

  ({int format, int flags}) encodeDiagnostics(int target) {
    final Pointer<QwiEncodeDiagnostics> out = calloc<QwiEncodeDiagnostics>();
    try {
      final int status = _encodeDiagnosticsFn(target, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final QwiEncodeDiagnostics d = out.ref;
      if (d.structSize != sizeOf<QwiEncodeDiagnostics>()) {
        throw ImageSdkError(
          code: ImageFailure.internal,
          operation: 'qwi_encode_diagnostics',
          message: 'native encode diagnostics reported struct_size ${d.structSize}',
          detail: 'internal.state',
          status: qwiEInternal,
          statusName: 'internal',
        );
      }
      return (format: d.format, flags: d.flags);
    } finally {
      calloc.free(out);
    }
  }
}
