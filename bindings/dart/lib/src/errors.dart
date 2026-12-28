// Stable failure classification and error types for the Dart FFI binding.
//
// The enum mirrors the public Dart contract's ImageFailure names for the first eleven
// values and adds four C-specific values (invalidArgument, memory, state,
// notFound) for native cases the proposal did not name.  Errors thrown by
// this package implement [ImageSdkException]; loader errors additionally
// carry path/identity details.
import 'constants.dart';

/// Stable failure family.  The public Dart contract names are preserved; the
/// final four values extend the set for C statuses not represented there.
enum ImageFailure {
  incompatibleLibrary,
  malformed,
  unsupported,
  outOfRange,
  tooLarge,
  cancelled,
  closed,
  missingDialect,
  fidelityLoss,
  io,
  internal,
  invalidArgument,
  memory,
  state,
  notFound,
  // M6 appended statuses (QWI_E_STALE = 15, QWI_E_TIMEOUT = 16).  The native
  // error category still names the family; these two values preserve the
  // distinct appended statuses so callers can tell "superseded by a newer
  // generation" and "wait timed out" from a generic state/cancel error.
  stale,
  timeout,
}

/// Base error interface matching the public Dart contract: stable [code], [operation]
/// and human-readable [message].  Every failure thrown by this package
/// implements this interface.
abstract interface class ImageSdkException implements Exception {
  ImageFailure get code;
  String get operation;
  String get message;

  /// Stable native machine token (e.g. "png.bit_depth", "limit.dimension") when
  /// the failure came from a native call; empty for loader/Dart-side errors.
  String get detail;
}

/// A native call returned a non-OK QwiStatus.  [detail] is the native stable
/// machine token (for example "png.bit_depth", "limit.dimension",
/// "instance.not_found"); [status]/[statusName] are the native QwiStatus
/// code and token.  [message] is the native message followed by the detail.
class ImageSdkError implements ImageSdkException {
  ImageSdkError({
    required this.code,
    required this.operation,
    required this.message,
    this.detail = '',
    this.status = 0,
    this.statusName = '',
  });

  /// Error for an operation on a Dart-side closed project/snapshot/runtime.
  factory ImageSdkError.closed(String operation, String what) => ImageSdkError(
        code: ImageFailure.closed,
        operation: operation,
        message: '$what has been closed; no operation was performed',
        detail: 'closed.handle',
        status: qwiEClosed,
        statusName: 'closed',
      );

  @override
  final ImageFailure code;

  /// Stable entry point name from the native API (e.g. "qwi_open_bytes") or
  /// the high-level operation for Dart-side failures (e.g. "project.apply").
  @override
  final String operation;

  @override
  final String message;

  /// Stable native machine token, or '' for Dart-side failures.
  @override
  final String detail;

  /// Native QwiStatus value, or 0 when not produced by a native call.
  final int status;

  /// Stable native status token, or '' when not produced by a native call.
  final String statusName;

  @override
  String toString() => 'ImageSdkError(${code.name}, $operation, status=$statusName/$status, '
      'detail=$detail): $message';
}

/// The library file could not be opened or read.  The loader never falls back
/// to another path, environment variable or ABI.
class QuirewiseLibraryLoadException implements ImageSdkException {
  QuirewiseLibraryLoadException({required this.path, required this.cause});

  final String path;
  final Object cause;

  @override
  ImageFailure get code => ImageFailure.io;

  @override
  String get operation => 'load';

  @override
  String get detail => '';

  @override
  String get message => 'cannot load Quirewise Image SDK native library $path: $cause';

  @override
  String toString() => 'QuirewiseLibraryLoadException($path): $message';
}

/// A file was loaded but is not this library at this ABI major, or its public
/// structure layout does not match this binding.  There is no fallback: no
/// other library is probed and no further entry point is resolved.
class QuirewiseIncompatibleLibraryException implements ImageSdkException {
  QuirewiseIncompatibleLibraryException({
    required this.path,
    required this.reason,
    this.reportedAbi,
    this.expectedAbi,
  });

  final String path;

  /// Human-readable diagnosis naming the rejected identity/ABI/layout/symbol.
  final String reason;

  /// ABI major reported by qwi_abi_version(), when the version probe ran.
  final int? reportedAbi;

  /// ABI major required by this binding.
  final int? expectedAbi;

  @override
  ImageFailure get code => ImageFailure.incompatibleLibrary;

  @override
  String get operation => 'load';

  @override
  String get detail => '';

  @override
  String get message => 'incompatible native library $path: $reason';

  @override
  String toString() => 'QuirewiseIncompatibleLibraryException($path): $message';
}

/// Maps a native QwiErrorCategory to [ImageFailure].
ImageFailure failureFromNativeCategory(int category) {
  switch (category) {
    case qwiErrorIncompatibleLibrary:
      return ImageFailure.incompatibleLibrary;
    case qwiErrorMalformed:
      return ImageFailure.malformed;
    case qwiErrorUnsupported:
      return ImageFailure.unsupported;
    case qwiErrorOutOfRange:
      return ImageFailure.outOfRange;
    case qwiErrorTooLarge:
      return ImageFailure.tooLarge;
    case qwiErrorCancelled:
      return ImageFailure.cancelled;
    case qwiErrorClosed:
      return ImageFailure.closed;
    case qwiErrorMissingDialect:
      return ImageFailure.missingDialect;
    case qwiErrorFidelityLoss:
      return ImageFailure.fidelityLoss;
    case qwiErrorIo:
      return ImageFailure.io;
    case qwiErrorInternal:
      return ImageFailure.internal;
    case qwiErrorInvalidArgument:
      return ImageFailure.invalidArgument;
    case qwiErrorMemory:
      return ImageFailure.memory;
    case qwiErrorState:
      return ImageFailure.state;
    case qwiErrorNotFound:
      return ImageFailure.notFound;
    default:
      return ImageFailure.internal;
  }
}

/// Maps a native [QwiStatus] and category to the public failure family.
///
/// The appended M6 statuses `QWI_E_STALE` (15) and `QWI_E_TIMEOUT` (16) keep
/// distinct [ImageFailure] values even though their coarse native category is
/// an existing one.  Every other status uses the category mapping.
ImageFailure failureFromNativeStatus(int status, int category) {
  if (status == qwiEStale) return ImageFailure.stale;
  if (status == qwiETimeout) return ImageFailure.timeout;
  return failureFromNativeCategory(category);
}
