// Stable constants mirrored from native/include/quirewise/image_sdk/qwi.h.
//
// These values are frozen for native ABI 1.  The Dart package validates them
// against the library through qwi_abi_version(), qwi_abi_library_id() and
// qwi_abi_check() before any structure-taking call; there is no fallback.

/// ABI major of the native library and the Dart binding.
const int qwiAbiVersion = 1;

/// Stable native library identity reported by qwi_abi_library_id().
const String qwiLibraryId = 'quirewise_image_sdk';

/// Version of the Dart package; the native release version is read at load.
const String qwiPackageVersion = '0.2.0';

/// Public structure sizes on a 64-bit target (LP64 / LLP64).  The binding
/// refuses to load on any platform where its Dart FFI sizes differ, and passes
/// the Dart-computed sizes plus these alignments to qwi_abi_check().
const int qwiPointerSize = 8;

// Native status codes (QwiStatus).  Only QWI_OK == 0 is success.
const int qwiOk = 0;
const int qwiEInvalidArgument = 1;
const int qwiELibrary = 2;
const int qwiEAbi = 3;
const int qwiECorrupt = 4;
const int qwiEUnsupported = 5;
const int qwiELimit = 6;
const int qwiENomem = 7;
const int qwiEClosed = 8;
const int qwiEInternal = 9;
const int qwiEState = 10;
const int qwiENotFound = 11;
const int qwiEOutOfRange = 12;
const int qwiEFidelity = 13;
const int qwiECancelled = 14;

// Native error categories (QwiErrorCategory).  Values 1..11 match the
// ImageFailure names in order; 12..15 are the C-specific additions.
const int qwiErrorNone = 0;
const int qwiErrorIncompatibleLibrary = 1;
const int qwiErrorMalformed = 2;
const int qwiErrorUnsupported = 3;
const int qwiErrorOutOfRange = 4;
const int qwiErrorTooLarge = 5;
const int qwiErrorCancelled = 6;
const int qwiErrorClosed = 7;
const int qwiErrorMissingDialect = 8;
const int qwiErrorFidelityLoss = 9;
const int qwiErrorIo = 10;
const int qwiErrorInternal = 11;
const int qwiErrorInvalidArgument = 12;
const int qwiErrorMemory = 13;
const int qwiErrorState = 14;
const int qwiErrorNotFound = 15;

// QwiIrEncoding / QwiOutputFormat / QwiOperation / QwiBufferFormat.
const int qwiIrText = 1;
const int qwiIrBinary = 2;
const int qwiOutputPng = 1;
const int qwiOutputJpeg = 2;
const int qwiOperationGrayscale = 1;
const int qwiBufferRgba8 = 1;
const int qwiBufferPng = 2;
const int qwiBufferIrText = 3;
const int qwiBufferIrBinary = 4;
const int qwiBufferJpeg = 5;

// QwiSourceFormat (M3): where a project state's pixels came from.
const int qwiSourceRgba8 = 1;
const int qwiSourcePng = 2;
const int qwiSourceJpeg = 3;
const int qwiSourceIrText = 4;
const int qwiSourceIrBinary = 5;

// QwiSnapshotDiagnostics.flags (M3).
const int qwiSnapshotInfoLossySource = 1 << 0;
const int qwiSnapshotInfoExifOrientation = 1 << 1;
const int qwiSnapshotInfoMetadataDiscarded = 1 << 2;
const int qwiSnapshotInfoOpaque = 1 << 3;

// QwiEncodeDiagnostics.flags (M3).
const int qwiEncodeInfoLossy = 1 << 0;
const int qwiEncodeInfoRequiresOpaque = 1 << 1;
const int qwiEncodeInfoMetadataFree = 1 << 2;
const int qwiEncodeInfoOrientationIgnored = 1 << 3;

/// Documented native limit defaults (selected when a limits field is zero).
const int qwiDefaultMaxDimension = 8192;
const int qwiDefaultMaxPixels = 16777216;
const int qwiDefaultMaxInstances = 64;
const int qwiDefaultMaxEncodedBytes = 134217728;
const int qwiDefaultMaxUndoDepth = 32;

/// Hard ceilings accepted by qwi_context_create().
const int qwiHardMaxDimension = 32768;
const int qwiHardMaxPixels = 20000000;
const int qwiHardMaxInstances = 4096;
const int qwiHardMaxEncodedBytes = 536870912;
const int qwiHardMaxUndoDepth = 256;

/// Maximum instance/resource id length excluding the terminating NUL.
const int qwiIdMax = 256;

/// Size of the QwiCapability struct (two pointers).
const int qwiCapabilitySize = 16;
