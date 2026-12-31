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
const String qwiPackageVersion = '0.5.0';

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
// M6 appended statuses (same ABI major 1).
const int qwiEStale = 15;
const int qwiETimeout = 16;

// M6 browse API version (QWI_BROWSE_API_VERSION, independent of the ABI major).
const int qwiBrowseApiVersion = 1;

// QwiDetect: content classification of qwi_probe_bytes()/QwiSourceInfo.detect.
const int qwiDetectUnknown = 0;
const int qwiDetectSupported = 1;
const int qwiDetectKnownUnsupported = 2;
const int qwiDetectCorrupt = 3;

// QwiSequenceKind.
const int qwiSequenceSingle = 0;
const int qwiSequenceAnimation = 1;
const int qwiSequencePages = 2;
const int qwiSequenceLayers = 3;

// QwiDefaultRole.
const int qwiDefaultOnly = 0;
const int qwiDefaultAnimationFrame0 = 1;
const int qwiDefaultCoverOutsideAnimation = 2;
const int qwiDefaultComposite = 3;
const int qwiDefaultPage0 = 4;
const int qwiDefaultLayer = 5;

// QwiFrameKind.
const int qwiFrameDefault = 0;
const int qwiFrameCover = 1;
const int qwiFrameAnimation = 2;
const int qwiFramePage = 3;
const int qwiFrameLayer = 4;
const int qwiFrameComposite = 5;

// QwiAlphaKind.
const int qwiAlphaNone = 0;
const int qwiAlphaStraight = 1;
const int qwiAlphaAssociated = 2;
const int qwiAlphaUnknown = 3;
const int qwiAlphaLost = 4;

// QwiOrientationPolicy.
const int qwiOrientationStored = 0;
const int qwiOrientationApply = 1;

// QwiColourPolicy.
const int qwiColourCodecRgba8 = 1;

// QwiThumbnailInterpolation.
const int qwiThumbNearest = 1;

// QwiThumbSource.
const int qwiThumbFullDecodeSampled = 1;
const int qwiThumbReducedDecode = 2;
const int qwiThumbEmbedded = 3;

// QwiSourceInfo.operations (QWI_OP_*).
const int qwiOpDecodeFull = 1 << 0;
const int qwiOpDecodeFrame = 1 << 1;
const int qwiOpTiming = 1 << 2;
const int qwiOpThumbnail = 1 << 3;
const int qwiOpOrientation = 1 << 4;
const int qwiOpReducedScale = 1 << 5;
const int qwiOpEmbeddedThumb = 1 << 6;
const int qwiOpRegionNative = 1 << 7;

// QwiSourceInfo.flags (QWI_SOURCE_FLAG_*).
const int qwiSourceFlagAnimated = 1 << 0;
const int qwiSourceFlagMultiPage = 1 << 1;
const int qwiSourceFlagLayered = 1 << 2;
const int qwiSourceFlagHasCover = 1 << 3;
const int qwiSourceFlagHasEmbeddedThumbnail = 1 << 4;
const int qwiSourceFlagOrientationApplied = 1 << 5;
const int qwiSourceFlagOrientationWillApply = 1 << 6;
const int qwiSourceFlagContentTagKnown = 1 << 7;
const int qwiSourceFlagReaderBacked = 1 << 8;
const int qwiSourceFlagBorrowedBytes = 1 << 9;

// QWI_LIMIT_*.
const int qwiLimitAlphaNotPreserved = 1 << 0;
const int qwiLimitColourUnmanaged = 1 << 1;
const int qwiLimitBitDepthReduced = 1 << 2;

// QwiThumbnailOptions.flags (QWI_THUMB_OPTION_*).
const int qwiThumbOptionRequireAlphaExact = 1 << 0;

// QwiViewResult.flags / QwiViewCost.flags (QWI_VIEW_FLAG_*, M6-2).
const int qwiViewFlagNativeRegion = 1 << 0;
const int qwiViewFlagPostCrop = 1 << 1;
const int qwiViewFlagFromCache = 1 << 2;
const int qwiViewFlagOrientationApplied = 1 << 3;
const int qwiViewFlagScaled = 1 << 4;

// M7 decode paths reported by qwi_view_path (QwiViewPath.path).
const int qwiViewPathFullDecode = 1;
const int qwiViewPathNativeRegion = 2;
const int qwiViewPathSequentialScan = 3;

// M7 QwiViewOptions.flags bit: do not create the native default internal
// cache for a reader-backed view when no explicit cache is attached.
const int qwiViewOptionNoDefaultCache = 1 << 0;

// QwiViewRequest.flags (M6-3): only accepted by qwi_executor_submit with
// prefetch enabled.  0 means a current request.
const int qwiViewRequestPrefetch = 1 << 0;

// qwi_job_wait / executor_drain / context_shutdown timeout_ms: wait forever.
const int qwiWaitInfinite = 0xffffffff;

// QwiAccounting.flags.
const int qwiAccountingFlagScratchUnknown = 1 << 0;

/// One Q32.32 unit: the native view origin is a signed Q32.32 fixed-point
/// coordinate in scaled-display pixels.
const int qwiQ32One = 1 << 32;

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

/// qwi_rotate_angle() sampling modes (QwiRotateSampleMode).
const int qwiRotateSampleNearest = 1;
const int qwiRotateSampleBilinear = 2;
const int qwiRotateSampleArea = 3;

/// Size of the QwiCapability struct (two pointers).
const int qwiCapabilitySize = 16;
