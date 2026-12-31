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

import 'browse.dart';
import 'constants.dart';
import 'errors.dart';
import 'jobs.dart';
import 'limits.dart';
import 'sha256.dart';
import 'timeline.dart';
import 'view.dart';

// ---------------------------------------------------------------------------
// Opaque native handles
// ---------------------------------------------------------------------------

final class QwiContext extends Opaque {}

final class QwiProject extends Opaque {}
final class QwiPreview extends Opaque {}

/// M6 read-only source handle (qwi_source_*), context-owned.
final class QwiSource extends Opaque {}

/// M6-2 read-only view handle (qwi_view_*), context-owned; keeps its source
/// content alive independently of the source handle.
final class QwiView extends Opaque {}

/// M6-3 opaque context-owned handles (qwi_executor_*, qwi_job_*, qwi_cache_*).
final class QwiExecutor extends Opaque {}
final class QwiJob extends Opaque {}

/// Owned raster handle (qwi_job_result_owned / qwi_raster_data /
/// qwi_raster_release; additive ABI 1 symbols, optionally present).
final class QwiOwnedRaster extends Opaque {}
final class QwiCache extends Opaque {}

/// M6-4 opaque timeline handle (qwi_timeline_*); context-owned, keeps its
/// source content alive.
final class QwiTimeline extends Opaque {}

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

final class QwiRotateAngleParams extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int sampleMode;

  @Double()
  external double angleDegrees;

  @Uint32()
  external int reserved0;

  @Uint32()
  external int reserved1;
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
// M6 browse structures (quirewise/image_sdk/qwi_browse.h, QWI_BROWSE_API_VERSION 1)
// Every structure starts with uint32 struct_size; uint32 version and carries
// reserved fields that must be zero.  The 64-bit sizes below are checked by
// _requireBrowse() before qwi_browse_abi_check() is called; a mismatch is an
// incompatible-library error, never a silent re-interpretation.
// ---------------------------------------------------------------------------

/// QwiSourceOptions (24 bytes): NULL selects the defaults (copy the bytes).
final class QwiSourceOptions extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int version;

  @Uint32()
  external int flags;

  @Uint32()
  external int reserved0;

  @Uint32()
  external int reserved1;

  @Uint32()
  external int reserved2;
}

/// QwiSourceInfo (152 bytes): parse-only facts about a source.
final class QwiSourceInfo extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int version;

  @Uint32()
  external int detect;

  @Uint32()
  external int sequenceKind;

  @Uint32()
  external int defaultRole;

  @Uint32()
  external int alpha;

  @Uint32()
  external int colourPolicy;

  @Uint32()
  external int storedWidth;

  @Uint32()
  external int storedHeight;

  @Uint32()
  external int displayWidth;

  @Uint32()
  external int displayHeight;

  @Uint32()
  external int orientation;

  @Uint32()
  external int bitDepth;

  @Uint32()
  external int channels;

  @Uint32()
  external int frameCount;

  @Uint32()
  external int animationFrameCount;

  @Uint32()
  external int pageCount;

  @Uint32()
  external int layerCount;

  @Uint32()
  external int hasCover;

  @Uint32()
  external int hasEmbeddedThumbnail;

  @Uint32()
  external int flags;

  @Uint32()
  external int operations;

  @Uint32()
  external int limitations;

  @Uint32()
  external int reserved0;

  @Uint32()
  external int reserved1;

  @Uint64()
  external int totalBytes;

  @Uint64()
  external int contentTag;

  @Uint64()
  external int requestedBytes;

  @Uint64()
  external int readBytes;

  @Array(16)
  external Array<Uint8> format;
}

/// QwiFrameInfo (60 bytes): per-index sequence facts, no pixel decoding.
final class QwiFrameInfo extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int version;

  @Uint32()
  external int index;

  @Uint32()
  external int kind;

  @Uint32()
  external int x;

  @Uint32()
  external int y;

  @Uint32()
  external int width;

  @Uint32()
  external int height;

  @Uint32()
  external int displayWidth;

  @Uint32()
  external int displayHeight;

  @Uint32()
  external int delayMs;

  @Uint32()
  external int loops;

  @Uint32()
  external int hasLoop;

  @Uint32()
  external int reserved0;

  @Uint32()
  external int reserved1;
}

/// QwiThumbnailOptions (44 bytes).
final class QwiThumbnailOptions extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int version;

  @Uint32()
  external int boxWidth;

  @Uint32()
  external int boxHeight;

  @Uint32()
  external int frame;

  @Uint32()
  external int orientation;

  @Uint32()
  external int interpolation;

  @Uint32()
  external int colourPolicy;

  @Uint32()
  external int flags;

  @Uint32()
  external int reserved0;

  @Uint32()
  external int reserved1;
}

/// QwiThumbnailInfo (64 bytes).
final class QwiThumbnailInfo extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int version;

  @Uint32()
  external int width;

  @Uint32()
  external int height;

  @Uint32()
  external int frame;

  @Uint32()
  external int source;

  @Uint32()
  external int orientationApplied;

  @Uint32()
  external int interpolation;

  @Uint32()
  external int colourPolicy;

  @Uint32()
  external int limitations;

  @Uint32()
  external int reserved0;

  @Uint32()
  external int reserved1;

  @Uint64()
  external int decodedBytes;

  @Uint64()
  external int outputBytes;
}

/// QwiFormatCaps (48 bytes): static per-format capability record.
final class QwiFormatCaps extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int version;

  @Uint32()
  external int flags;

  @Uint32()
  external int operations;

  @Uint32()
  external int limitations;

  @Uint32()
  external int colourPolicy;

  @Uint32()
  external int reserved0;

  @Uint32()
  external int reserved1;

  @Array(16)
  external Array<Uint8> format;
}

/// QwiBrowseAbiCheck with the nested QwiBrowseLayout flattened into 14
/// uint32 fields (the nested struct starts at offset 16 and is 56 bytes with
/// 4-byte alignment, so the flattened offsets are identical).  The gate
/// compares them with the library's compiled sizeof/_Alignof values.
final class QwiBrowseAbiCheck extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int version;

  @Uint32()
  external int baseAbiVersion;

  @Uint32()
  external int reserved;

  @Uint32()
  external int sourceOptionsSize;

  @Uint32()
  external int sourceOptionsAlign;

  @Uint32()
  external int sourceInfoSize;

  @Uint32()
  external int sourceInfoAlign;

  @Uint32()
  external int frameInfoSize;

  @Uint32()
  external int frameInfoAlign;

  @Uint32()
  external int thumbnailOptionsSize;

  @Uint32()
  external int thumbnailOptionsAlign;

  @Uint32()
  external int thumbnailInfoSize;

  @Uint32()
  external int thumbnailInfoAlign;

  @Uint32()
  external int formatCapsSize;

  @Uint32()
  external int formatCapsAlign;

  @Uint32()
  external int browseAbiCheckSize;

  @Uint32()
  external int browseAbiCheckAlign;
}

// ---------------------------------------------------------------------------
// M6-2 view structures (qwi_browse.h).  They are NOT part of the seven-struct
// qwi_browse_abi_check layout gate; the Dart-side size gate in _requireView()
// and each struct's own struct_size/version header validate them.
// ---------------------------------------------------------------------------

/// QwiViewOptions (40 bytes, M6-3): orientation/colour policy plus the
/// optional output cache and caller revision/token (cache@24, revision@32).
final class QwiViewOptions extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int version;

  @Uint32()
  external int orientation;

  @Uint32()
  external int colourPolicy;

  @Uint32()
  external int flags;

  @Uint32()
  external int reserved0;

  /// M6-3: optional output cache; NULL = no cache.  (Offsets 0..19 are the
  /// unchanged M6-2 layout; the old reserved area is reused here.)
  external Pointer<QwiCache> cache;

  /// M6-3: caller revision/token in the cache key (0 default).
  @Uint64()
  external int revision;
}

/// QwiViewRequest (72 bytes): viewport, tile, rational scale, signed Q32.32
/// origin (int64), frame index and flags.
final class QwiViewRequest extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int version;

  @Uint32()
  external int viewportWidth;

  @Uint32()
  external int viewportHeight;

  @Uint32()
  external int tileX;

  @Uint32()
  external int tileY;

  @Uint32()
  external int tileWidth;

  @Uint32()
  external int tileHeight;

  @Uint32()
  external int scaleNum;

  @Uint32()
  external int scaleDen;

  @Int64()
  external int originXQ32;

  @Int64()
  external int originYQ32;

  @Uint32()
  external int frame;

  @Uint32()
  external int flags;

  @Uint32()
  external int reserved0;

  @Uint32()
  external int reserved1;
}

/// QwiViewResult (72 bytes): resolved dims, flags, generation and the byte
/// counters of one render.
final class QwiViewResult extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int version;

  @Uint32()
  external int width;

  @Uint32()
  external int height;

  @Uint32()
  external int frame;

  @Uint32()
  external int flags;

  @Uint32()
  external int reserved0;

  @Uint32()
  external int reserved1;

  @Uint64()
  external int generation;

  @Uint64()
  external int decodedBytes;

  @Uint64()
  external int workingBytes;

  @Uint64()
  external int outputBytes;

  @Uint64()
  external int cacheBytes;
}

/// QwiViewCost (88 bytes): required bytes and geometry of a request, reported
/// by qwi_view_estimate without allocating pixels or decoding.
final class QwiViewCost extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int version;

  @Uint32()
  external int frame;

  @Uint32()
  external int flags;

  @Uint32()
  external int decodedWidth;

  @Uint32()
  external int decodedHeight;

  @Uint32()
  external int displayWidth;

  @Uint32()
  external int displayHeight;

  @Uint32()
  external int scaledWidth;

  @Uint32()
  external int scaledHeight;

  @Uint32()
  external int outputWidth;

  @Uint32()
  external int outputHeight;

  @Uint32()
  external int reserved0;

  @Uint32()
  external int reserved1;

  @Uint64()
  external int decodedBytes;

  @Uint64()
  external int workingBytes;

  @Uint64()
  external int outputBytes;

  @Uint64()
  external int cacheBytes;
}

/// QwiBudget (64 bytes): context budget caps passed to qwi_context_set_budget.
final class QwiBudget extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int version;

  @Uint64()
  external int maxSourceBytes;

  @Uint64()
  external int maxDecodedBytes;

  @Uint64()
  external int maxWorkingBytes;

  @Uint64()
  external int maxOutputBytes;

  @Uint64()
  external int maxCacheBytes;

  @Uint64()
  external int maxLiveJobs;

  @Uint32()
  external int reserved0;

  @Uint32()
  external int reserved1;
}

// ---------------------------------------------------------------------------
// M7 streaming-view structures (qwi_browse.h).  Not part of the seven-struct
// qwi_browse_abi_check gate: Dart-size-gated in _requireStreaming() and
// header-validated per call.
// ---------------------------------------------------------------------------

/// QwiViewPath (80 bytes): decode path a view request would take, reported by
/// qwi_view_path without allocating pixels.  [path] is 1 full decode then
/// crop, 2 random native region, 3 sequential scan retaining only the target;
/// [fallback] is 0 when the path is available, otherwise a reason code.
final class QwiViewPath extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int version;

  @Uint32()
  external int path;

  @Uint32()
  external int fallback;

  @Uint32()
  external int nativeRegion;

  @Uint32()
  external int reserved0;

  @Uint64()
  external int workingBytes;

  @Uint64()
  external int outputBytes;

  @Uint64()
  external int scanRows;

  @Uint64()
  external int reserved64a;

  @Uint64()
  external int reserved64b;

  @Uint64()
  external int reserved64c;

  @Uint64()
  external int reserved64d;
}

/// QwiMemoryBudget (24 bytes): total simultaneously-live native-byte budget.
/// Zero selects the native default (256 MiB); a non-zero value tightens it.
final class QwiMemoryBudget extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int version;

  @Uint64()
  external int maxTotalBytes;

  @Uint32()
  external int reserved0;

  @Uint32()
  external int reserved1;
}

/// QwiMemoryUsage (192 bytes): total session budget, live/peak admitted bytes,
/// live/peak in-flight reservations, the per-category live/peak bytes and the
/// codec scratch high-water mark.  The first 72 bytes are the original M7
/// prefix (also accepted as a legacy struct_size by the native library); the
/// appended per-category fields are read by the extended accessors.
final class QwiMemoryUsage extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int version;

  @Uint32()
  external int flags;

  @Uint32()
  external int reserved0;

  @Uint64()
  external int budgetBytes;

  @Uint64()
  external int totalLive;

  @Uint64()
  external int totalPeak;

  @Uint64()
  external int reservedLive;

  @Uint64()
  external int reservedPeak;

  @Uint64()
  external int reserved64a;

  @Uint64()
  external int reserved64b;

  @Uint64()
  external int sourceLive;

  @Uint64()
  external int decodedLive;

  @Uint64()
  external int workingLive;

  @Uint64()
  external int cacheLive;

  @Uint64()
  external int outputLive;

  @Uint64()
  external int jobLive;

  @Uint64()
  external int sourcePeak;

  @Uint64()
  external int decodedPeak;

  @Uint64()
  external int workingPeak;

  @Uint64()
  external int cachePeak;

  @Uint64()
  external int outputPeak;

  @Uint64()
  external int jobPeak;

  @Uint64()
  external int scratchPeakBytes;

  @Uint64()
  external int reservedA;

  @Uint64()
  external int reservedB;
}

/// QwiReaderStats (104 bytes): handle-local positional-reader counters
/// reported by qwi_source_reader_stats.  min_offset is UINT64_MAX when no
/// read happened; use [ImageReaderStats.minOffset] (-1 in that case) instead
/// of this raw field.
final class QwiReaderStats extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int version;

  @Uint32()
  external int flags;

  @Uint32()
  external int reserved0;

  @Uint64()
  external int calls;

  @Uint64()
  external int bytesRequested;

  @Uint64()
  external int bytesRead;

  @Uint64()
  external int maxRequest;

  @Uint64()
  external int minOffset;

  @Uint64()
  external int maxEnd;

  @Uint64()
  external int shortReads;

  @Uint64()
  external int reservedA;

  @Uint64()
  external int reservedB;

  @Uint64()
  external int reservedC;

  @Uint64()
  external int reservedD;
}

// ---------------------------------------------------------------------------
// M6-3 async/cache/accounting structures (qwi_browse.h).  Not part of the
// seven-structure qwi_browse_abi_check gate: Dart-size-gated in _requireAsync()
// and header-validated per call.
// ---------------------------------------------------------------------------

/// QwiExecutorOptions (32 bytes).
final class QwiExecutorOptions extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int version;

  @Uint32()
  external int workerCount;

  @Uint32()
  external int queueDepth;

  @Uint32()
  external int prefetchEnabled;

  @Uint32()
  external int maxLiveJobs;

  @Uint32()
  external int reserved0;

  @Uint32()
  external int reserved1;
}

/// QwiCacheOptions (40 bytes).
final class QwiCacheOptions extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int version;

  @Uint64()
  external int maxBytes;

  @Uint32()
  external int maxEntries;

  @Uint32()
  external int maxEntryBytes;

  @Uint64()
  external int reserved0;

  @Uint64()
  external int reserved1;
}

/// QwiCacheStats (120 bytes).
final class QwiCacheStats extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int version;

  @Uint64()
  external int hits;

  @Uint64()
  external int misses;

  @Uint64()
  external int evictions;

  @Uint64()
  external int entries;

  @Uint64()
  external int bytes;

  @Uint64()
  external int peakBytes;

  @Uint64()
  external int stores;

  @Uint64()
  external int rejectedTooLarge;

  @Uint64()
  external int invalidations;

  @Uint64()
  external int maxBytes;

  @Uint64()
  external int maxEntries;

  @Uint64()
  external int maxEntryBytes;

  @Uint64()
  external int reserved0;

  @Uint64()
  external int reserved1;
}

/// QwiAccounting (192 bytes): per-context live/peak byte categories, counters
/// and the always-set SCRATCH_UNKNOWN flag.
final class QwiAccounting extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int version;

  @Uint32()
  external int flags;

  @Uint32()
  external int reserved0;

  @Uint64()
  external int sourceLive;

  @Uint64()
  external int sourcePeak;

  @Uint64()
  external int decodedLive;

  @Uint64()
  external int decodedPeak;

  @Uint64()
  external int workingLive;

  @Uint64()
  external int workingPeak;

  @Uint64()
  external int cacheLive;

  @Uint64()
  external int cachePeak;

  @Uint64()
  external int outputLive;

  @Uint64()
  external int outputPeak;

  @Uint64()
  external int jobMetadataLive;

  @Uint64()
  external int jobMetadataPeak;

  @Uint64()
  external int cacheHits;

  @Uint64()
  external int cacheMisses;

  @Uint64()
  external int cacheEvictions;

  @Uint64()
  external int decodeCalls;

  @Uint64()
  external int copyCalls;

  @Uint64()
  external int scratchPeakBytes;

  @Uint64()
  external int reserved1;

  @Uint64()
  external int reserved2;

  @Uint64()
  external int reserved3;

  @Uint64()
  external int reserved4;
}

/// M6-4 `QwiTimelineInfo` (48 bytes): timing plan facts.
final class QwiTimelineInfo extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int version;

  @Uint32()
  external int frameCount;

  @Uint32()
  external int hasLoop;

  @Uint32()
  external int loops;

  @Uint32()
  external int reserved0;

  @Uint64()
  external int totalDurationMs;

  @Uint64()
  external int reserved1;

  @Uint64()
  external int reserved2;
}

/// M6-4 `QwiTimelineFrame` (48 bytes): one animation frame's timing.
final class QwiTimelineFrame extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int version;

  @Uint32()
  external int frameIndex;

  @Uint32()
  external int delayMs;

  @Uint32()
  external int viewFrameIndex;

  @Uint32()
  external int reserved0;

  @Uint64()
  external int startMs;

  @Uint64()
  external int reserved1;

  @Uint64()
  external int reserved2;
}

/// M6-4 `QwiTimelinePosition` (64 bytes): where an absolute time lands.
final class QwiTimelinePosition extends Struct {
  @Uint32()
  external int structSize;

  @Uint32()
  external int version;

  @Uint32()
  external int frameIndex;

  @Uint32()
  external int frameDelayMs;

  @Uint64()
  external int iteration;

  @Uint64()
  external int localMs;

  @Uint64()
  external int frameStartMs;

  @Uint64()
  external int iterationStartMs;

  @Uint64()
  external int frameLocalMs;

  @Uint64()
  external int reserved0;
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
typedef _RotateAngleParamsInitC = Void Function(Pointer<QwiRotateAngleParams>);
typedef _RotateAngleParamsInitD = void Function(Pointer<QwiRotateAngleParams>);
typedef _RotateAngleC = Int32 Function(
    Pointer<QwiProject>, Pointer<QwiRotateAngleParams>);
typedef _RotateAngleD = int Function(
    Pointer<QwiProject>, Pointer<QwiRotateAngleParams>);
typedef _ScaleC = Int32 Function(Pointer<QwiProject>, Uint32, Uint32);
typedef _ScaleD = int Function(Pointer<QwiProject>, int, int);
typedef _SnapshotDiagnosticsC = Int32 Function(
    Pointer<QwiSnapshot>, Pointer<QwiSnapshotDiagnostics>);
typedef _SnapshotDiagnosticsD = int Function(
    Pointer<QwiSnapshot>, Pointer<QwiSnapshotDiagnostics>);
typedef _EncodeDiagnosticsC = Int32 Function(Int32, Pointer<QwiEncodeDiagnostics>);
typedef _EncodeDiagnosticsD = int Function(int, Pointer<QwiEncodeDiagnostics>);

// M6 browse API (qwi_browse.h): appended symbols, resolved lazily so that
// libraries predating them still load and keep their pre-M6 behaviour.
typedef _BrowseAbiCheckC = Int32 Function(Pointer<QwiBrowseAbiCheck>);
typedef _BrowseAbiCheckD = int Function(Pointer<QwiBrowseAbiCheck>);
typedef _ProbeBytesC = Int32 Function(Pointer<Uint8>, UintPtr, Pointer<QwiSourceInfo>);
typedef _ProbeBytesD = int Function(Pointer<Uint8>, int, Pointer<QwiSourceInfo>);
typedef _SourceOpenBytesC = Int32 Function(Pointer<QwiContext>, Pointer<Uint8>,
    UintPtr, Pointer<QwiSourceOptions>, Pointer<Pointer<QwiSource>>);
typedef _SourceOpenBytesD = int Function(Pointer<QwiContext>, Pointer<Uint8>, int,
    Pointer<QwiSourceOptions>, Pointer<Pointer<QwiSource>>);

/// Native positional-reader callback: `size_t (*)(void*, uint64_t, uint8_t*, size_t)`.
typedef QwiReadAtC = UintPtr Function(Pointer<Void>, Uint64, Pointer<Uint8>, UintPtr);
typedef QwiReadAtD = int Function(Pointer<Void>, int, Pointer<Uint8>, int);

typedef _SourceOpenReadAtC = Int32 Function(
    Pointer<QwiContext>,
    Uint64,
    Pointer<NativeFunction<QwiReadAtC>>,
    Pointer<Void>,
    Pointer<QwiSourceOptions>,
    Pointer<Pointer<QwiSource>>);
typedef _SourceOpenReadAtD = int Function(
    Pointer<QwiContext>,
    int,
    Pointer<NativeFunction<QwiReadAtC>>,
    Pointer<Void>,
    Pointer<QwiSourceOptions>,
    Pointer<Pointer<QwiSource>>);
typedef _SourceReleaseC = Void Function(Pointer<QwiSource>);
typedef _SourceReleaseD = void Function(Pointer<QwiSource>);
typedef _SourceInfoC = Int32 Function(Pointer<QwiSource>, Pointer<QwiSourceInfo>);
typedef _SourceInfoD = int Function(Pointer<QwiSource>, Pointer<QwiSourceInfo>);
typedef _SourceFrameInfoC = Int32 Function(Pointer<QwiSource>, Uint32, Pointer<QwiFrameInfo>);
typedef _SourceFrameInfoD = int Function(Pointer<QwiSource>, int, Pointer<QwiFrameInfo>);
typedef _SourceShareC = Int32 Function(
    Pointer<QwiSource>, Pointer<QwiContext>, Pointer<Pointer<QwiSource>>);
typedef _SourceShareD = int Function(
    Pointer<QwiSource>, Pointer<QwiContext>, Pointer<Pointer<QwiSource>>);
typedef _SourceThumbnailC = Int32 Function(Pointer<QwiSource>, Pointer<QwiThumbnailOptions>,
    Pointer<Pointer<QwiBuffer>>, Pointer<QwiThumbnailInfo>);
typedef _SourceThumbnailD = int Function(Pointer<QwiSource>, Pointer<QwiThumbnailOptions>,
    Pointer<Pointer<QwiBuffer>>, Pointer<QwiThumbnailInfo>);
typedef _FormatCapabilitiesC = Int32 Function(Pointer<Utf8>, Pointer<QwiFormatCaps>);
typedef _FormatCapabilitiesD = int Function(Pointer<Utf8>, Pointer<QwiFormatCaps>);

// M6-2 view API (qwi_browse.h): appended symbols, resolved lazily on first
// use.  A library with the M6-1 browse surface but without these symbols
// still serves probe/info/thumbnail; only view/budget calls fail with
// ImageFailure.unsupported / detail capability.missing.
typedef _ViewCreateC = Int32 Function(Pointer<QwiContext>, Pointer<QwiSource>,
    Pointer<QwiViewOptions>, Pointer<Pointer<QwiView>>);
typedef _ViewCreateD = int Function(Pointer<QwiContext>, Pointer<QwiSource>,
    Pointer<QwiViewOptions>, Pointer<Pointer<QwiView>>);
typedef _ViewReleaseC = Void Function(Pointer<QwiView>);
typedef _ViewReleaseD = void Function(Pointer<QwiView>);
typedef _ViewRenderC = Int32 Function(Pointer<QwiView>, Pointer<QwiViewRequest>,
    Pointer<Pointer<QwiBuffer>>, Pointer<QwiViewResult>);
typedef _ViewRenderD = int Function(Pointer<QwiView>, Pointer<QwiViewRequest>,
    Pointer<Pointer<QwiBuffer>>, Pointer<QwiViewResult>);
typedef _ViewEstimateC = Int32 Function(
    Pointer<QwiView>, Pointer<QwiViewRequest>, Pointer<QwiViewCost>);
typedef _ViewEstimateD = int Function(
    Pointer<QwiView>, Pointer<QwiViewRequest>, Pointer<QwiViewCost>);
typedef _ContextSetBudgetC = Int32 Function(Pointer<QwiContext>, Pointer<QwiBudget>);
typedef _ContextSetBudgetD = int Function(Pointer<QwiContext>, Pointer<QwiBudget>);

// M7 streaming views (qwi_browse.h): appended after the M6 view gate; resolved
// lazily on first use so an M6 library still works for everything else.
typedef _ViewPathC = Int32 Function(
    Pointer<QwiView>, Pointer<QwiViewRequest>, Pointer<QwiViewPath>);
typedef _ViewPathD = int Function(
    Pointer<QwiView>, Pointer<QwiViewRequest>, Pointer<QwiViewPath>);
typedef _ContextSetMemoryBudgetC = Int32 Function(
    Pointer<QwiContext>, Pointer<QwiMemoryBudget>);
typedef _ContextSetMemoryBudgetD = int Function(
    Pointer<QwiContext>, Pointer<QwiMemoryBudget>);
typedef _ContextMemoryUsageC = Int32 Function(
    Pointer<QwiContext>, Pointer<QwiMemoryUsage>);
typedef _ContextMemoryUsageD = int Function(
    Pointer<QwiContext>, Pointer<QwiMemoryUsage>);
typedef _SourceOpenPathC = Int32 Function(Pointer<QwiContext>, Pointer<Utf8>,
    Pointer<QwiSourceOptions>, Pointer<Pointer<QwiSource>>);
typedef _SourceOpenPathD = int Function(Pointer<QwiContext>, Pointer<Utf8>,
    Pointer<QwiSourceOptions>, Pointer<Pointer<QwiSource>>);
typedef _SourceReaderStatsC = Int32 Function(
    Pointer<QwiSource>, Pointer<QwiReaderStats>, Int32);
typedef _SourceReaderStatsD = int Function(
    Pointer<QwiSource>, Pointer<QwiReaderStats>, int);

// M6-3 async job / cache / accounting API (qwi_browse.h): appended symbols,
// resolved lazily after the view gate so an M6-1/M6-2 library keeps working.
typedef _ExecutorCreateC = Int32 Function(Pointer<QwiContext>, Pointer<QwiExecutorOptions>,
    Pointer<Pointer<QwiExecutor>>);
typedef _ExecutorCreateD = int Function(Pointer<QwiContext>, Pointer<QwiExecutorOptions>,
    Pointer<Pointer<QwiExecutor>>);
typedef _ExecutorReleaseC = Void Function(Pointer<QwiExecutor>);
typedef _ExecutorReleaseD = void Function(Pointer<QwiExecutor>);
typedef _ExecutorSubmitC = Int32 Function(Pointer<QwiExecutor>, Pointer<QwiView>,
    Pointer<QwiViewRequest>, Pointer<Pointer<QwiJob>>);
typedef _ExecutorSubmitD = int Function(Pointer<QwiExecutor>, Pointer<QwiView>,
    Pointer<QwiViewRequest>, Pointer<Pointer<QwiJob>>);
typedef _ExecutorDrainC = Int32 Function(Pointer<QwiExecutor>, Uint32);
typedef _ExecutorDrainD = int Function(Pointer<QwiExecutor>, int);
typedef _ExecutorSetPrefetchC = Int32 Function(Pointer<QwiExecutor>, Int32);
typedef _ExecutorSetPrefetchD = int Function(Pointer<QwiExecutor>, int);
typedef _JobPollC = Int32 Function(Pointer<QwiJob>, Pointer<Uint32>);
typedef _JobPollD = int Function(Pointer<QwiJob>, Pointer<Uint32>);
typedef _JobWaitC = Int32 Function(Pointer<QwiJob>, Uint32, Pointer<Uint32>);
typedef _JobWaitD = int Function(Pointer<QwiJob>, int, Pointer<Uint32>);
typedef _JobResultC = Int32 Function(
    Pointer<QwiJob>, Pointer<Pointer<QwiBuffer>>, Pointer<QwiViewResult>);
typedef _JobResultD = int Function(
    Pointer<QwiJob>, Pointer<Pointer<QwiBuffer>>, Pointer<QwiViewResult>);
typedef _JobResultOwnedC = Int32 Function(
    Pointer<QwiJob>, Pointer<Pointer<QwiOwnedRaster>>, Pointer<QwiViewResult>);
typedef _JobResultOwnedD = int Function(
    Pointer<QwiJob>, Pointer<Pointer<QwiOwnedRaster>>, Pointer<QwiViewResult>);
typedef _RasterDataC = Pointer<Uint8> Function(
    Pointer<QwiOwnedRaster>, Pointer<UintPtr>);
typedef _RasterDataD = Pointer<Uint8> Function(
    Pointer<QwiOwnedRaster>, Pointer<UintPtr>);
typedef _RasterReleaseC = Void Function(Pointer<QwiOwnedRaster>);
typedef _RasterReleaseD = void Function(Pointer<QwiOwnedRaster>);
typedef _JobCancelC = Int32 Function(Pointer<QwiJob>);
typedef _JobCancelD = int Function(Pointer<QwiJob>);
typedef _JobReleaseC = Void Function(Pointer<QwiJob>);
typedef _JobReleaseD = void Function(Pointer<QwiJob>);
typedef _ContextShutdownC = Int32 Function(Pointer<QwiContext>, Uint32);
typedef _ContextShutdownD = int Function(Pointer<QwiContext>, int);
typedef _ContextAccountingC = Int32 Function(Pointer<QwiContext>, Pointer<QwiAccounting>);
typedef _ContextAccountingD = int Function(Pointer<QwiContext>, Pointer<QwiAccounting>);
typedef _CacheCreateC = Int32 Function(Pointer<QwiContext>, Pointer<QwiCacheOptions>,
    Pointer<Pointer<QwiCache>>);
typedef _CacheCreateD = int Function(Pointer<QwiContext>, Pointer<QwiCacheOptions>,
    Pointer<Pointer<QwiCache>>);
typedef _CacheReleaseC = Void Function(Pointer<QwiCache>);
typedef _CacheReleaseD = void Function(Pointer<QwiCache>);
typedef _CacheStatsC = Int32 Function(Pointer<QwiCache>, Pointer<QwiCacheStats>);
typedef _CacheStatsD = int Function(Pointer<QwiCache>, Pointer<QwiCacheStats>);
typedef _CacheClearC = Int32 Function(Pointer<QwiCache>);
typedef _CacheClearD = int Function(Pointer<QwiCache>);
typedef _CacheSetBudgetC = Int32 Function(Pointer<QwiCache>, Uint64);
typedef _CacheSetBudgetD = int Function(Pointer<QwiCache>, int);
typedef _CacheInvalidateSourceC = Int32 Function(Pointer<QwiCache>, Uint64);
typedef _CacheInvalidateSourceD = int Function(Pointer<QwiCache>, int);
typedef _CacheInvalidateGenerationC = Int32 Function(Pointer<QwiCache>, Uint64);
typedef _CacheInvalidateGenerationD = int Function(Pointer<QwiCache>, int);

// M6-4 animation timeline (qwi_browse.h): appended after the M6-3 async gate.
typedef _TimelineCreateC = Int32 Function(
    Pointer<QwiSource>, Pointer<Pointer<QwiTimeline>>);
typedef _TimelineCreateD = int Function(
    Pointer<QwiSource>, Pointer<Pointer<QwiTimeline>>);
typedef _TimelineReleaseC = Void Function(Pointer<QwiTimeline>);
typedef _TimelineReleaseD = void Function(Pointer<QwiTimeline>);
typedef _TimelineInfoC = Int32 Function(
    Pointer<QwiTimeline>, Pointer<QwiTimelineInfo>);
typedef _TimelineInfoD = int Function(
    Pointer<QwiTimeline>, Pointer<QwiTimelineInfo>);
typedef _TimelineFrameC = Int32 Function(
    Pointer<QwiTimeline>, Uint32, Pointer<QwiTimelineFrame>);
typedef _TimelineFrameD = int Function(
    Pointer<QwiTimeline>, int, Pointer<QwiTimelineFrame>);
typedef _TimelineAtC = Int32 Function(
    Pointer<QwiTimeline>, Uint64, Pointer<QwiTimelinePosition>);
typedef _TimelineAtD = int Function(
    Pointer<QwiTimeline>, int, Pointer<QwiTimelinePosition>);
typedef _TimelineSeekIndexC = Int32 Function(
    Pointer<QwiTimeline>, Uint32, Pointer<QwiTimelinePosition>);
typedef _TimelineSeekIndexD = int Function(
    Pointer<QwiTimeline>, int, Pointer<QwiTimelinePosition>);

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
    case qwiEStale:
      return 'stale';
    case qwiETimeout:
      return 'timeout';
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
    required _RotateAngleParamsInitD rotateAngleParamsInitFn,
    required _RotateAngleD rotateAngleFn,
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
        _rotateAngleParamsInitFn = rotateAngleParamsInitFn,
        _rotateAngleFn = rotateAngleFn,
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
  final _RotateAngleParamsInitD _rotateAngleParamsInitFn;
  final _RotateAngleD _rotateAngleFn;
  final _ScaleD _scaleFn;
  final _SnapshotDiagnosticsD _snapshotDiagnosticsFn;
  final _EncodeDiagnosticsD _encodeDiagnosticsFn;

  // M6 browse: appended symbols, resolved lazily on first use so libraries
  // that predate the browse header still load and keep their pre-M6 behaviour.
  bool _browseResolved = false;
  bool _browseAvailable = false;
  String _browseUnavailableReason = '';
  late final _BrowseAbiCheckD _browseAbiCheckFn;
  late final _ProbeBytesD _probeBytesFn;
  late final _SourceOpenBytesD _sourceOpenBytesFn;
  late final _SourceOpenReadAtD _sourceOpenReadAtFn;
  late final _SourceReleaseD _sourceReleaseFn;
  late final _SourceInfoD _sourceInfoFn;
  late final _SourceFrameInfoD _sourceFrameInfoFn;
  late final _SourceShareD _sourceShareFn;
  late final _SourceThumbnailD _sourceThumbnailFn;
  late final _FormatCapabilitiesD _formatCapabilitiesFn;

  // M6-2 view: appended symbols, resolved lazily after the browse gate.
  bool _viewResolved = false;
  bool _viewAvailable = false;
  String _viewUnavailableReason = '';
  late final _ViewCreateD _viewCreateFn;
  late final _ViewReleaseD _viewReleaseFn;
  late final _ViewRenderD _viewRenderFn;
  late final _ViewEstimateD _viewEstimateFn;
  late final _ContextSetBudgetD _contextSetBudgetFn;

  // M7 streaming views: appended symbols, resolved lazily after the view gate.
  // An M6 library still serves every pre-M7 call.
  bool _streamingResolved = false;
  bool _streamingAvailable = false;
  String _streamingUnavailableReason = '';
  late final _ViewPathD _viewPathFn;
  late final _ContextSetMemoryBudgetD _contextSetMemoryBudgetFn;
  late final _ContextMemoryUsageD _contextMemoryUsageFn;

  // M7 native path source (qwi_source_open_path) and its reader counters.
  bool _pathSourceResolved = false;
  bool _pathSourceAvailable = false;
  String _pathSourceUnavailableReason = '';
  late final _SourceOpenPathD _sourceOpenPathFn;
  late final _SourceReaderStatsD _sourceReaderStatsFn;

  // M6-3 async/cache/accounting: appended symbols, resolved lazily after the
  // view gate.  An M6-2 library still serves every probe/source/view call.
  bool _asyncResolved = false;
  bool _asyncAvailable = false;
  String _asyncUnavailableReason = '';
  late final _ExecutorCreateD _executorCreateFn;
  late final _ExecutorReleaseD _executorReleaseFn;
  late final _ExecutorSubmitD _executorSubmitFn;
  late final _ExecutorDrainD _executorDrainFn;
  late final _ExecutorSetPrefetchD _executorSetPrefetchFn;
  late final _JobPollD _jobPollFn;
  late final _JobWaitD _jobWaitFn;
  late final _JobResultD _jobResultFn;
  late final _JobCancelD _jobCancelFn;
  late final _JobReleaseD _jobReleaseFn;
  late final _ContextShutdownD _contextShutdownFn;
  late final _ContextAccountingD _contextAccountingFn;
  late final _CacheCreateD _cacheCreateFn;
  late final _CacheReleaseD _cacheReleaseFn;
  late final _CacheStatsD _cacheStatsFn;
  late final _CacheClearD _cacheClearFn;
  late final _CacheSetBudgetD _cacheSetBudgetFn;
  late final _CacheInvalidateSourceD _cacheInvalidateSourceFn;
  late final _CacheInvalidateGenerationD _cacheInvalidateGenerationFn;

  // M6-4 timeline: appended symbols, resolved lazily after the async gate.
  bool _timelineResolved = false;
  bool _timelineAvailable = false;
  String _timelineUnavailableReason = '';
  late final _TimelineCreateD _timelineCreateFn;
  late final _TimelineReleaseD _timelineReleaseFn;
  late final _TimelineInfoD _timelineInfoFn;
  late final _TimelineFrameD _timelineFrameFn;
  late final _TimelineAtD _timelineAtFn;
  late final _TimelineSeekIndexD _timelineSeekIndexFn;

  Pointer<QwiContext>? _context;
  bool _closed = false;
  String _reportedVersion = '';

  /// Native context pointer for the additive precision bindings.  The runtime
  /// owns the context lifetime; callers must not release it.
  Pointer<QwiContext>? get precisionContext => _context;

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
      rotateAngleParamsInitFn: bind<_RotateAngleParamsInitD>(
          'qwi_rotate_angle_params_init',
          () => library.lookupFunction<_RotateAngleParamsInitC,
                  _RotateAngleParamsInitD>('qwi_rotate_angle_params_init')),
      rotateAngleFn: bind<_RotateAngleD>('qwi_rotate_angle',
          () => library.lookupFunction<_RotateAngleC, _RotateAngleD>(
              'qwi_rotate_angle')),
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
        code: failureFromNativeStatus(e.status, e.category),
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

  void rotateAngle(Pointer<QwiProject> project, double angleDegrees, int sampleMode) {
    final Pointer<QwiRotateAngleParams> params = calloc<QwiRotateAngleParams>();
    try {
      _rotateAngleParamsInitFn(params);
      params.ref.sampleMode = sampleMode;
      params.ref.angleDegrees = angleDegrees;
      final int status = _rotateAngleFn(project, params);
      if (status != qwiOk) {
        _throwNativeError();
      }
    } finally {
      calloc.free(params);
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

  // -- M6 browse: probe / source / frame info / thumbnail ---------------------

  /// Lazily resolves the appended browse symbols and validates their layout.
  ///
  /// A library without the browse symbols (for example the 0.2.0 baseline)
  /// still loads and serves every pre-M6 function.  Only browse calls fail, as
  /// `ImageFailure.unsupported` with detail `capability.missing`: symbol
  /// absence is a capability gap, not a reason to reject the whole library.
  void _requireBrowse() {
    if (_browseResolved) {
      if (_browseAvailable) {
        return;
      }
      throw ImageSdkError(
        code: ImageFailure.unsupported,
        operation: 'browse',
        message: 'This library does not provide the M6 browse API: '
            '${_browseUnavailableReason.isEmpty ? 'appended symbols are missing' : _browseUnavailableReason}',
        detail: 'capability.missing',
        status: qwiEUnsupported,
        statusName: 'unsupported',
      );
    }
    _browseResolved = true;

    // 1. Dart-side layout facts for the appended 64-bit structures.
    final List<int> actualSizes = <int>[
      sizeOf<QwiSourceOptions>(),
      sizeOf<QwiSourceInfo>(),
      sizeOf<QwiFrameInfo>(),
      sizeOf<QwiThumbnailOptions>(),
      sizeOf<QwiThumbnailInfo>(),
      sizeOf<QwiFormatCaps>(),
      sizeOf<QwiBrowseAbiCheck>(),
    ];
    const List<int> expectedSizes = <int>[24, 152, 60, 44, 64, 48, 72];
    for (int i = 0; i < expectedSizes.length; i++) {
      if (actualSizes[i] != expectedSizes[i]) {
        _browseUnavailableReason = 'Dart FFI browse structure layout mismatch';
        throw QuirewiseIncompatibleLibraryException(
          path: libraryPath,
          reportedAbi: abiVersion,
          expectedAbi: qwiAbiVersion,
          reason: 'Dart FFI browse structure sizes are $actualSizes; expected '
              '$expectedSizes (64-bit ABI 1 browse structures)',
        );
      }
    }

    // 2. Every appended browse symbol must be exported.
    try {
      _browseAbiCheckFn = _library.lookupFunction<_BrowseAbiCheckC, _BrowseAbiCheckD>(
          'qwi_browse_abi_check');
      _probeBytesFn = _library.lookupFunction<_ProbeBytesC, _ProbeBytesD>('qwi_probe_bytes');
      _sourceOpenBytesFn = _library.lookupFunction<_SourceOpenBytesC, _SourceOpenBytesD>(
          'qwi_source_open_bytes');
      _sourceOpenReadAtFn = _library.lookupFunction<_SourceOpenReadAtC, _SourceOpenReadAtD>(
          'qwi_source_open_readat');
      _sourceReleaseFn = _library.lookupFunction<_SourceReleaseC, _SourceReleaseD>(
          'qwi_source_release');
      _sourceInfoFn =
          _library.lookupFunction<_SourceInfoC, _SourceInfoD>('qwi_source_info');
      _sourceFrameInfoFn = _library.lookupFunction<_SourceFrameInfoC, _SourceFrameInfoD>(
          'qwi_source_frame_info');
      _sourceShareFn =
          _library.lookupFunction<_SourceShareC, _SourceShareD>('qwi_source_share');
      _sourceThumbnailFn = _library.lookupFunction<_SourceThumbnailC, _SourceThumbnailD>(
          'qwi_source_thumbnail');
      _formatCapabilitiesFn = _library.lookupFunction<_FormatCapabilitiesC,
          _FormatCapabilitiesD>('qwi_format_capabilities');
    } on ArgumentError catch (error) {
      _browseUnavailableReason = 'missing appended symbol: $error';
      throw ImageSdkError(
        code: ImageFailure.unsupported,
        operation: 'browse',
        message: 'This library does not provide the complete M6 browse API '
            '(missing appended symbol: $error)',
        detail: 'capability.missing',
        status: qwiEUnsupported,
        statusName: 'unsupported',
      );
    }

    // 3. Native layout gate (QWI_BROWSE_API_VERSION and every structure size).
    final Pointer<QwiBrowseAbiCheck> check = calloc<QwiBrowseAbiCheck>();
    try {
      check.ref
        ..structSize = sizeOf<QwiBrowseAbiCheck>()
        ..version = qwiBrowseApiVersion
        ..baseAbiVersion = qwiAbiVersion
        ..reserved = 0
        ..sourceOptionsSize = sizeOf<QwiSourceOptions>()
        ..sourceOptionsAlign = 4
        ..sourceInfoSize = sizeOf<QwiSourceInfo>()
        ..sourceInfoAlign = 8
        ..frameInfoSize = sizeOf<QwiFrameInfo>()
        ..frameInfoAlign = 4
        ..thumbnailOptionsSize = sizeOf<QwiThumbnailOptions>()
        ..thumbnailOptionsAlign = 4
        ..thumbnailInfoSize = sizeOf<QwiThumbnailInfo>()
        ..thumbnailInfoAlign = 8
        ..formatCapsSize = sizeOf<QwiFormatCaps>()
        ..formatCapsAlign = 4
        ..browseAbiCheckSize = sizeOf<QwiBrowseAbiCheck>()
        ..browseAbiCheckAlign = 4;
      final int status = _browseAbiCheckFn(check);
      if (status != qwiOk) {
        final String detail = _readNativeErrorText();
        _browseUnavailableReason = 'qwi_browse_abi_check() rejected the library';
        throw QuirewiseIncompatibleLibraryException(
          path: libraryPath,
          reportedAbi: abiVersion,
          expectedAbi: qwiAbiVersion,
          reason: 'qwi_browse_abi_check() rejected the library: $detail',
        );
      }
    } finally {
      calloc.free(check);
    }
    _browseAvailable = true;
  }

  /// Parse-only content classification of [encoded] (no pixel decode).
  ImageSourceInfo probeBytes(Uint8List encoded) {
    _requireBrowse();
    final Pointer<QwiSourceInfo> out = calloc<QwiSourceInfo>();
    try {
      out.ref
        ..structSize = sizeOf<QwiSourceInfo>()
        ..version = qwiBrowseApiVersion;
      final int status = _withNativeBytes(encoded,
          (Pointer<Uint8> data, int length) => _probeBytesFn(data, length, out));
      if (status != qwiOk) {
        _throwNativeError();
      }
      return _readSourceInfo(out);
    } finally {
      calloc.free(out);
    }
  }

  /// Opens a copied-bytes browse source (context-owned QwiSource).
  Pointer<QwiSource> openSourceBytes(Uint8List encoded) {
    _requireBrowse();
    final Pointer<QwiContext> context = _requireContext();
    final Pointer<Pointer<QwiSource>> out = calloc<Pointer<QwiSource>>();
    try {
      return _withNativeBytes<Pointer<QwiSource>>(encoded, (data, length) {
        // options == NULL selects the defaults: copy the bytes.
        final int status = _sourceOpenBytesFn(context, data, length, nullptr, out);
        if (status != qwiOk) {
          _throwNativeError();
        }
        final Pointer<QwiSource> source = out.value;
        if (source.address == 0) {
          throw ImageSdkError(
            code: ImageFailure.internal,
            operation: 'qwi_source_open_bytes',
            message: 'native open reported success without publishing a source',
            detail: 'internal.state',
            status: qwiEInternal,
            statusName: 'internal',
          );
        }
        return source;
      });
    } finally {
      calloc.free(out);
    }
  }

  /// Opens a positional-reader source.  [readAt] is a `NativeCallable` that
  /// must stay alive until the source is released.
  Pointer<QwiSource> openSourceReadAt(
      int totalSize, Pointer<NativeFunction<QwiReadAtC>> readAt, Pointer<Void> user) {
    _requireBrowse();
    final Pointer<QwiContext> context = _requireContext();
    final Pointer<Pointer<QwiSource>> out = calloc<Pointer<QwiSource>>();
    try {
      final int status = _sourceOpenReadAtFn(context, totalSize, readAt, user, nullptr, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final Pointer<QwiSource> source = out.value;
      if (source.address == 0) {
        throw ImageSdkError(
          code: ImageFailure.internal,
          operation: 'qwi_source_open_readat',
          message: 'native open reported success without publishing a source',
          detail: 'internal.state',
          status: qwiEInternal,
          statusName: 'internal',
        );
      }
      return source;
    } finally {
      calloc.free(out);
    }
  }

  void sourceRelease(Pointer<QwiSource> source) {
    if (source.address != 0) {
      _sourceReleaseFn(source);
    }
  }

  /// Parse-only source facts (includes handle-local read counters).
  ImageSourceInfo sourceInfo(Pointer<QwiSource> source) {
    final Pointer<QwiSourceInfo> out = calloc<QwiSourceInfo>();
    try {
      out.ref
        ..structSize = sizeOf<QwiSourceInfo>()
        ..version = qwiBrowseApiVersion;
      final int status = _sourceInfoFn(source, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      return _readSourceInfo(out);
    } finally {
      calloc.free(out);
    }
  }

  /// Per-index sequence facts; never decodes pixels.
  ImageFrameInfo sourceFrameInfo(Pointer<QwiSource> source, int index) {
    final Pointer<QwiFrameInfo> out = calloc<QwiFrameInfo>();
    try {
      out.ref
        ..structSize = sizeOf<QwiFrameInfo>()
        ..version = qwiBrowseApiVersion;
      final int status = _sourceFrameInfoFn(source, index, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final QwiFrameInfo f = out.ref;
      return ImageFrameInfo(
        index: f.index,
        kind: _imageFrameKind(f.kind),
        x: f.x,
        y: f.y,
        width: f.width,
        height: f.height,
        displayWidth: f.displayWidth,
        displayHeight: f.displayHeight,
        delayMs: f.delayMs,
        loops: f.loops,
        hasLoop: f.hasLoop != 0,
      );
    } finally {
      calloc.free(out);
    }
  }

  /// Shares a copied-bytes source into [target]'s context.
  Pointer<QwiSource> sourceShare(Pointer<QwiSource> source, Pointer<QwiContext> target) {
    final Pointer<Pointer<QwiSource>> out = calloc<Pointer<QwiSource>>();
    try {
      final int status = _sourceShareFn(source, target, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final Pointer<QwiSource> shared = out.value;
      if (shared.address == 0) {
        throw ImageSdkError(
          code: ImageFailure.internal,
          operation: 'qwi_source_share',
          message: 'native share reported success without publishing a source',
          detail: 'internal.state',
          status: qwiEInternal,
          statusName: 'internal',
        );
      }
      return shared;
    } finally {
      calloc.free(out);
    }
  }

  /// Shares [source] into [target]'s context (target must be open).
  Pointer<QwiSource> sourceShareTo(
      Pointer<QwiSource> source, QuirewiseNativeLibrary target) {
    target._requireBrowse(); // the target resolves its own browse symbols
    return sourceShare(source, target._requireContext());
  }

  /// Produces one thumbnail: Dart-owned RGBA8 copy plus the native facts.
  ImageThumbnail sourceThumbnail(
    Pointer<QwiSource> source, {
    required int boxWidth,
    required int boxHeight,
    required int frame,
    required int orientation,
    required int interpolation,
    required int colourPolicy,
    required bool requireAlphaExact,
  }) {
    final Pointer<QwiThumbnailOptions> options = calloc<QwiThumbnailOptions>();
    final Pointer<QwiThumbnailInfo> info = calloc<QwiThumbnailInfo>();
    final Pointer<Pointer<QwiBuffer>> out = calloc<Pointer<QwiBuffer>>();
    try {
      options.ref
        ..structSize = sizeOf<QwiThumbnailOptions>()
        ..version = qwiBrowseApiVersion
        ..boxWidth = boxWidth
        ..boxHeight = boxHeight
        ..frame = frame
        ..orientation = orientation
        ..interpolation = interpolation
        ..colourPolicy = colourPolicy
        ..flags = requireAlphaExact ? qwiThumbOptionRequireAlphaExact : 0
        ..reserved0 = 0
        ..reserved1 = 0;
      info.ref
        ..structSize = sizeOf<QwiThumbnailInfo>()
        ..version = qwiBrowseApiVersion;
      final int status = _sourceThumbnailFn(source, options, out, info);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final Pointer<QwiBuffer> buffer = out.value;
      if (buffer.address == 0) {
        throw ImageSdkError(
          code: ImageFailure.internal,
          operation: 'qwi_source_thumbnail',
          message: 'native thumbnail reported success without publishing a buffer',
          detail: 'internal.state',
          status: qwiEInternal,
          statusName: 'internal',
        );
      }
      final ({int format, int width, int height, Uint8List bytes}) taken =
          _takeBuffer(buffer);
      if (taken.format != qwiBufferRgba8 ||
          taken.bytes.length != taken.width * taken.height * 4) {
        throw ImageSdkError(
          code: ImageFailure.internal,
          operation: 'qwi_source_thumbnail',
          message: 'native thumbnail returned format ${taken.format} / '
              '${taken.bytes.length} bytes for ${taken.width}x${taken.height}',
          detail: 'internal.state',
          status: qwiEInternal,
          statusName: 'internal',
        );
      }
      final QwiThumbnailInfo i = info.ref;
      return ImageThumbnail(
        raster: (width: taken.width, height: taken.height, rgba: taken.bytes),
        frame: i.frame,
        source: _imageThumbnailSource(i.source),
        orientationApplied: i.orientationApplied != 0,
        interpolation: _imageThumbnailInterpolation(i.interpolation),
        colourPolicy: _imageColourPolicy(i.colourPolicy),
        limitations: i.limitations,
        decodedBytes: i.decodedBytes,
        outputBytes: i.outputBytes,
      );
    } finally {
      calloc.free(options);
      calloc.free(info);
      calloc.free(out);
    }
  }

  /// Static per-format capability record (canonical format id, e.g. "png").
  ImageFormatCapabilities formatCapabilities(String format) {
    _requireBrowse();
    final Pointer<QwiFormatCaps> out = calloc<QwiFormatCaps>();
    final Pointer<Utf8> name = format.toNativeUtf8();
    try {
      out.ref
        ..structSize = sizeOf<QwiFormatCaps>()
        ..version = qwiBrowseApiVersion;
      final int status = _formatCapabilitiesFn(name, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final QwiFormatCaps c = out.ref;
      return ImageFormatCapabilities(
        format: _fixedCharString(c.format, 16),
        flags: c.flags,
        operations: c.operations,
        limitations: c.limitations,
        colourPolicy: _imageColourPolicy(c.colourPolicy),
      );
    } finally {
      malloc.free(name);
      calloc.free(out);
    }
  }

  // -- M6-2 views ----------------------------------------------------------

  /// Lazily resolves the appended M6-2 view/budget symbols and checks the
  /// Dart-side sizes of the five new structures.  A library with the M6-1
  /// browse surface but without the view symbols still works for probe /
  /// source / thumbnail; only view and budget calls fail with
  /// [ImageFailure.unsupported] and detail `capability.missing`.
  void _requireView() {
    _requireBrowse();
    if (_viewResolved) {
      if (_viewAvailable) {
        return;
      }
      throw ImageSdkError(
        code: ImageFailure.unsupported,
        operation: 'view',
        message: 'This library does not provide the M6-2 view API: '
            '${_viewUnavailableReason.isEmpty ? 'appended symbols are missing' : _viewUnavailableReason}',
        detail: 'capability.missing',
        status: qwiEUnsupported,
        statusName: 'unsupported',
      );
    }
    _viewResolved = true;

    // The five view/budget structures are not part of the seven-struct
    // qwi_browse_abi_check layout gate.  The native calls validate their
    // struct_size/version headers; the Dart-side size gate below guards the
    // FFI declarations (64-bit ABI 1 numbers).
    final List<int> actualSizes = <int>[
      sizeOf<QwiViewOptions>(),
      sizeOf<QwiViewRequest>(),
      sizeOf<QwiViewResult>(),
      sizeOf<QwiViewCost>(),
      sizeOf<QwiBudget>(),
    ];
    const List<int> expectedSizes = <int>[40, 72, 72, 88, 64]; // M6-3 view options size
    for (int i = 0; i < expectedSizes.length; i++) {
      if (actualSizes[i] != expectedSizes[i]) {
        _viewUnavailableReason = 'Dart FFI view structure layout mismatch';
        throw QuirewiseIncompatibleLibraryException(
          path: libraryPath,
          reportedAbi: abiVersion,
          expectedAbi: qwiAbiVersion,
          reason: 'Dart FFI view structure sizes are $actualSizes; expected '
              '$expectedSizes (64-bit ABI 1 M6-2 view structures)',
        );
      }
    }

    try {
      _viewCreateFn = _library.lookupFunction<_ViewCreateC, _ViewCreateD>('qwi_view_create');
      _viewReleaseFn =
          _library.lookupFunction<_ViewReleaseC, _ViewReleaseD>('qwi_view_release');
      _viewRenderFn = _library.lookupFunction<_ViewRenderC, _ViewRenderD>('qwi_view_render');
      _viewEstimateFn =
          _library.lookupFunction<_ViewEstimateC, _ViewEstimateD>('qwi_view_estimate');
      _contextSetBudgetFn = _library
          .lookupFunction<_ContextSetBudgetC, _ContextSetBudgetD>('qwi_context_set_budget');
    } on ArgumentError catch (error) {
      _viewUnavailableReason = 'missing appended view symbol: $error';
      throw ImageSdkError(
        code: ImageFailure.unsupported,
        operation: 'view',
        message: 'This library does not provide the complete M6-2 view API '
            '(missing appended symbol: $error)',
        detail: 'capability.missing',
        status: qwiEUnsupported,
        statusName: 'unsupported',
      );
    }
    _viewAvailable = true;
  }

  /// Creates a read-only view over [source].  The view keeps the immutable
  /// source content alive, so releasing the source does not invalidate it.
  Pointer<QwiView> viewCreate(Pointer<QwiSource> source,
      {required int orientation,
      Pointer<QwiCache>? cache,
      int revision = 0,
      int flags = 0}) {
    _requireView();
    final Pointer<QwiContext> context = _requireContext();
    final Pointer<QwiViewOptions> options = calloc<QwiViewOptions>();
    final Pointer<Pointer<QwiView>> out = calloc<Pointer<QwiView>>();
    try {
      options.ref
        ..structSize = sizeOf<QwiViewOptions>()
        ..version = qwiBrowseApiVersion
        ..orientation = orientation
        ..colourPolicy = qwiColourCodecRgba8
        ..flags = flags
        ..reserved0 = 0
        ..cache = cache ?? nullptr
        ..revision = revision;
      final int status = _viewCreateFn(context, source, options, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final Pointer<QwiView> view = out.value;
      if (view.address == 0) {
        throw ImageSdkError(
          code: ImageFailure.internal,
          operation: 'qwi_view_create',
          message: 'native view create reported success without publishing a view',
          detail: 'internal.state',
          status: qwiEInternal,
          statusName: 'internal',
        );
      }
      return view;
    } finally {
      calloc.free(options);
      calloc.free(out);
    }
  }

  /// Releases a view (NULL is a no-op).
  void viewRelease(Pointer<QwiView> view) {
    if (view.address != 0) {
      _requireView();
      _viewReleaseFn(view);
    }
  }

  void _fillViewRequest(Pointer<QwiViewRequest> pointer, ImageViewRequest request,
      {int flags = 0}) {
    pointer.ref
      ..structSize = sizeOf<QwiViewRequest>()
      ..version = qwiBrowseApiVersion
      ..viewportWidth = request.viewportWidth
      ..viewportHeight = request.viewportHeight
      ..tileX = request.tileX
      ..tileY = request.tileY
      ..tileWidth = request.tileWidth
      ..tileHeight = request.tileHeight
      ..scaleNum = request.scaleNumerator
      ..scaleDen = request.scaleDenominator
      ..originXQ32 = request.originXQ32
      ..originYQ32 = request.originYQ32
      ..frame = request.frame
      ..flags = flags
      ..reserved0 = 0
      ..reserved1 = 0;
  }

  /// Reports what a render of [request] would need, without decoding pixels
  /// or allocating output.  Same validation and budget pre-check as
  /// [viewRender].
  ImageViewCost viewEstimate(Pointer<QwiView> view, ImageViewRequest request) {
    final Pointer<QwiViewRequest> nativeRequest = calloc<QwiViewRequest>();
    final Pointer<QwiViewCost> out = calloc<QwiViewCost>();
    try {
      _fillViewRequest(nativeRequest, request);
      out.ref
        ..structSize = sizeOf<QwiViewCost>()
        ..version = qwiBrowseApiVersion;
      final int status = _viewEstimateFn(view, nativeRequest, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final QwiViewCost c = out.ref;
      return ImageViewCost(
        frame: c.frame,
        flags: c.flags,
        decodedWidth: c.decodedWidth,
        decodedHeight: c.decodedHeight,
        displayWidth: c.displayWidth,
        displayHeight: c.displayHeight,
        scaledWidth: c.scaledWidth,
        scaledHeight: c.scaledHeight,
        outputWidth: c.outputWidth,
        outputHeight: c.outputHeight,
        decodedBytes: c.decodedBytes,
        workingBytes: c.workingBytes,
        outputBytes: c.outputBytes,
        cacheBytes: c.cacheBytes,
      );
    } finally {
      calloc.free(nativeRequest);
      calloc.free(out);
    }
  }

  /// Renders one viewport tile to a Dart-owned RGBA8 copy.  A successful
  /// call takes ownership of the returned QwiBuffer and releases it.
  ImageViewResult viewRender(Pointer<QwiView> view, ImageViewRequest request) {
    final Pointer<QwiViewRequest> nativeRequest = calloc<QwiViewRequest>();
    final Pointer<Pointer<QwiBuffer>> out = calloc<Pointer<QwiBuffer>>();
    final Pointer<QwiViewResult> result = calloc<QwiViewResult>();
    try {
      _fillViewRequest(nativeRequest, request);
      result.ref
        ..structSize = sizeOf<QwiViewResult>()
        ..version = qwiBrowseApiVersion;
      final int status = _viewRenderFn(view, nativeRequest, out, result);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final Pointer<QwiBuffer> buffer = out.value;
      if (buffer.address == 0) {
        throw ImageSdkError(
          code: ImageFailure.internal,
          operation: 'qwi_view_render',
          message: 'native view render reported success without publishing a buffer',
          detail: 'internal.state',
          status: qwiEInternal,
          statusName: 'internal',
        );
      }
      final ({int format, int width, int height, Uint8List bytes}) taken =
          _takeBuffer(buffer);
      final QwiViewResult r = result.ref;
      if (taken.format != qwiBufferRgba8 ||
          taken.width != r.width ||
          taken.height != r.height ||
          taken.bytes.length != r.width * r.height * 4) {
        throw ImageSdkError(
          code: ImageFailure.internal,
          operation: 'qwi_view_render',
          message: 'native view render returned format ${taken.format} / '
              '${taken.bytes.length} bytes for ${taken.width}x${taken.height}, '
              'expected RGBA8 ${r.width}x${r.height}',
          detail: 'internal.state',
          status: qwiEInternal,
          statusName: 'internal',
        );
      }
      return ImageViewResult(
        raster: (width: taken.width, height: taken.height, rgba: taken.bytes),
        frame: r.frame,
        flags: r.flags,
        generation: r.generation,
        decodedBytes: r.decodedBytes,
        workingBytes: r.workingBytes,
        outputBytes: r.outputBytes,
        cacheBytes: r.cacheBytes,
      );
    } finally {
      calloc.free(nativeRequest);
      calloc.free(out);
      calloc.free(result);
    }
  }

  /// Sets the context budget caps (`qwi_context_set_budget`).  See
  /// [ImageBudget]; a zero field restores the default/inherited cap.
  void contextSetBudget(ImageBudget budget) {
    _requireView();
    final Pointer<QwiBudget> b = calloc<QwiBudget>();
    try {
      b.ref
        ..structSize = sizeOf<QwiBudget>()
        ..version = qwiBrowseApiVersion
        ..maxSourceBytes = budget.maxSourceBytes
        ..maxDecodedBytes = budget.maxDecodedBytes
        ..maxWorkingBytes = budget.maxWorkingBytes
        ..maxOutputBytes = budget.maxOutputBytes
        ..maxCacheBytes = budget.maxCacheBytes
        ..maxLiveJobs = budget.maxLiveJobs
        ..reserved0 = 0
        ..reserved1 = 0;
      final int status = _contextSetBudgetFn(_requireContext(), b);
      if (status != qwiOk) {
        _throwNativeError();
      }
    } finally {
      calloc.free(b);
    }
  }

  // -- M7 streaming views / total session budget ---------------------------

  /// Lazily resolves the appended M7 streaming-view symbols and checks the
  /// Dart-side sizes of the three new value structures.  A library with the
  /// M6 surface but without the M7 symbols keeps every pre-M7 call working;
  /// only view-path / memory-budget calls fail with [ImageFailure.unsupported]
  /// and detail `capability.missing`.
  void _requireStreaming() {
    _requireView();
    if (_streamingResolved) {
      if (_streamingAvailable) {
        return;
      }
      throw ImageSdkError(
        code: ImageFailure.unsupported,
        operation: 'streaming',
        message: 'This library does not provide the M7 streaming-view API: '
            '${_streamingUnavailableReason.isEmpty ? 'appended symbols are missing' : _streamingUnavailableReason}',
        detail: 'capability.missing',
        status: qwiEUnsupported,
        statusName: 'unsupported',
      );
    }
    _streamingResolved = true;
    final List<int> actualSizes = <int>[
      sizeOf<QwiViewPath>(),
      sizeOf<QwiMemoryBudget>(),
      sizeOf<QwiMemoryUsage>(),
    ];
    const List<int> expectedSizes = <int>[80, 24, 192];
    for (int i = 0; i < expectedSizes.length; i++) {
      if (actualSizes[i] != expectedSizes[i]) {
        _streamingUnavailableReason = 'Dart FFI streaming structure layout mismatch';
        throw QuirewiseIncompatibleLibraryException(
          path: libraryPath,
          reportedAbi: abiVersion,
          expectedAbi: qwiAbiVersion,
          reason: 'Dart FFI streaming structure sizes are $actualSizes; expected '
              '$expectedSizes (64-bit ABI 1 M7 structures)',
        );
      }
    }
    try {
      _viewPathFn =
          _library.lookupFunction<_ViewPathC, _ViewPathD>('qwi_view_path');
      _contextSetMemoryBudgetFn = _library.lookupFunction<
          _ContextSetMemoryBudgetC,
          _ContextSetMemoryBudgetD>('qwi_context_set_memory_budget');
      _contextMemoryUsageFn = _library.lookupFunction<
          _ContextMemoryUsageC,
          _ContextMemoryUsageD>('qwi_context_memory_usage');
    } on ArgumentError catch (error) {
      _streamingUnavailableReason = 'missing appended M7 symbol: $error';
      throw ImageSdkError(
        code: ImageFailure.unsupported,
        operation: 'streaming',
        message: 'This library does not provide the complete M7 streaming-view '
            'API (missing appended symbol: $error)',
        detail: 'capability.missing',
        status: qwiEUnsupported,
        statusName: 'unsupported',
      );
    }
    _streamingAvailable = true;
  }

  /// Reports the decode path a render of [request] would take without
  /// decoding or allocating pixels (`qwi_view_path`, M7).  Unlike
  /// [viewEstimate] this is a planning query only: it never renders and does
  /// not perform the budget pre-check of a render.
  ImageViewPath viewPath(Pointer<QwiView> view, ImageViewRequest request) {
    _requireStreaming();
    final Pointer<QwiViewRequest> nativeRequest = calloc<QwiViewRequest>();
    final Pointer<QwiViewPath> out = calloc<QwiViewPath>();
    try {
      _fillViewRequest(nativeRequest, request);
      out.ref
        ..structSize = sizeOf<QwiViewPath>()
        ..version = qwiBrowseApiVersion;
      final int status = _viewPathFn(view, nativeRequest, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final QwiViewPath p = out.ref;
      return ImageViewPath(
        path: p.path,
        fallback: p.fallback,
        nativeRegion: p.nativeRegion,
        workingBytes: p.workingBytes,
        outputBytes: p.outputBytes,
        scanRows: p.scanRows,
      );
    } finally {
      calloc.free(nativeRequest);
      calloc.free(out);
    }
  }

  /// Sets the total simultaneously-live native-byte budget of this context
  /// (`qwi_context_set_memory_budget`, M7).  0 selects the native default
  /// (256 MiB); a non-zero value tightens it, for example 128 MiB for the
  /// 324 MB PNG replay.  Values above the native hard ceiling are rejected by
  /// the library before anything changes.
  void contextSetMemoryBudget(int maxTotalBytes) {
    _requireStreaming();
    if (maxTotalBytes < 0) {
      throw ArgumentError.value(
        maxTotalBytes,
        'maxTotalBytes',
        'must be non-negative (0 selects the native default)',
      );
    }
    final Pointer<QwiMemoryBudget> b = calloc<QwiMemoryBudget>();
    try {
      b.ref
        ..structSize = sizeOf<QwiMemoryBudget>()
        ..version = qwiBrowseApiVersion
        ..maxTotalBytes = maxTotalBytes
        ..reserved0 = 0
        ..reserved1 = 0;
      final int status = _contextSetMemoryBudgetFn(_requireContext(), b);
      if (status != qwiOk) {
        _throwNativeError();
      }
    } finally {
      calloc.free(b);
    }
  }

  /// Reports the context's total session budget, live/peak admitted bytes and
  /// live/peak in-flight reservations (`qwi_context_memory_usage`, M7).
  ImageMemoryUsage contextMemoryUsage() {
    _requireStreaming();
    final Pointer<QwiMemoryUsage> out = calloc<QwiMemoryUsage>();
    try {
      out.ref
        ..structSize = sizeOf<QwiMemoryUsage>()
        ..version = qwiBrowseApiVersion;
      final int status = _contextMemoryUsageFn(_requireContext(), out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final QwiMemoryUsage u = out.ref;
      return ImageMemoryUsage(
        flags: u.flags,
        budgetBytes: u.budgetBytes,
        totalLive: u.totalLive,
        totalPeak: u.totalPeak,
        reservedLive: u.reservedLive,
        reservedPeak: u.reservedPeak,
        sourceLive: u.sourceLive,
        decodedLive: u.decodedLive,
        workingLive: u.workingLive,
        cacheLive: u.cacheLive,
        outputLive: u.outputLive,
        jobLive: u.jobLive,
        sourcePeak: u.sourcePeak,
        decodedPeak: u.decodedPeak,
        workingPeak: u.workingPeak,
        cachePeak: u.cachePeak,
        outputPeak: u.outputPeak,
        jobPeak: u.jobPeak,
        scratchPeakBytes: u.scratchPeakBytes,
      );
    } finally {
      calloc.free(out);
    }
  }

  /// Lazily resolves the appended M7 native-path source symbols
  /// (`qwi_source_open_path`, `qwi_source_reader_stats`) and checks the
  /// Dart-side reader-stats structure size.  A library without them keeps
  /// every pre-M7 call working; only path opens fail with
  /// [ImageFailure.unsupported] / `capability.missing`.
  void _requirePathSource() {
    _requireBrowse();
    if (_pathSourceResolved) {
      if (_pathSourceAvailable) {
        return;
      }
      throw ImageSdkError(
        code: ImageFailure.unsupported,
        operation: 'source.openPath',
        message: 'This library does not provide the M7 native path source: '
            '${_pathSourceUnavailableReason.isEmpty ? 'appended symbols are missing' : _pathSourceUnavailableReason}',
        detail: 'capability.missing',
        status: qwiEUnsupported,
        statusName: 'unsupported',
      );
    }
    _pathSourceResolved = true;
    if (sizeOf<QwiReaderStats>() != 104) {
      throw QuirewiseIncompatibleLibraryException(
        path: libraryPath,
        reportedAbi: abiVersion,
        expectedAbi: qwiAbiVersion,
        reason: 'Dart FFI QwiReaderStats size is ${sizeOf<QwiReaderStats>()}; '
            'expected 104 (64-bit ABI 1 M7 reader stats)',
      );
    }
    try {
      _sourceOpenPathFn = _library
          .lookupFunction<_SourceOpenPathC, _SourceOpenPathD>(
              'qwi_source_open_path');
      _sourceReaderStatsFn = _library
          .lookupFunction<_SourceReaderStatsC, _SourceReaderStatsD>(
              'qwi_source_reader_stats');
    } on ArgumentError catch (error) {
      _pathSourceUnavailableReason = 'missing appended M7 symbol: $error';
      throw ImageSdkError(
        code: ImageFailure.unsupported,
        operation: 'source.openPath',
        message: 'This library does not provide the M7 native path source '
            '(missing appended symbol: $error)',
        detail: 'capability.missing',
        status: qwiEUnsupported,
        statusName: 'unsupported',
      );
    }
    _pathSourceAvailable = true;
  }

  /// Opens a read-only browse source from a UTF-8 file path
  /// (`qwi_source_open_path`, M7).  The native library opens and reads the
  /// file itself (Windows CreateFileW/OVERLAPPED, Linux pread), so the source
  /// is safe to render from executor worker threads and never involves a Dart
  /// callback.  A missing/unopenable path fails with [ImageFailure.notFound]
  /// and detail `input.open_file`; an empty file with [ImageFailure.malformed]
  /// / `input.empty`; a file above the browse source cap with
  /// [ImageFailure.tooLarge] / `budget.source`.
  Pointer<QwiSource> sourceOpenPath(String path) {
    _requirePathSource();
    final Pointer<QwiContext> context = _requireContext();
    final Pointer<QwiSourceOptions> options = calloc<QwiSourceOptions>();
    final Pointer<Pointer<QwiSource>> out = calloc<Pointer<QwiSource>>();
    final Pointer<Utf8> nativePath = path.toNativeUtf8();
    try {
      // Same defaults as openInput/openInputReadAt: copy mode, OR do not
      // borrow a native path source; options may be NULL per the native
      // contract, so pass NULL and let the library apply QWI_SOURCE_OPTIONS_INIT.
      final int status =
          _sourceOpenPathFn(context, nativePath, nullptr, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final Pointer<QwiSource> source = out.value;
      if (source.address == 0) {
        throw ImageSdkError(
          code: ImageFailure.internal,
          operation: 'qwi_source_open_path',
          message: 'native path source open reported success without '
              'publishing a source',
          detail: 'internal.state',
          status: qwiEInternal,
          statusName: 'internal',
        );
      }
      return source;
    } finally {
      malloc.free(nativePath);
      calloc.free(options);
      calloc.free(out);
    }
  }

  /// Handle-local positional-reader counters (`qwi_source_reader_stats`, M7).
  /// With [reset] true the native counters are snapshotted and then cleared
  /// (the source's requested/read byte counters are cleared too).
  ImageReaderStats sourceReaderStats(Pointer<QwiSource> source,
      {bool reset = false}) {
    _requirePathSource();
    final Pointer<QwiReaderStats> out = calloc<QwiReaderStats>();
    try {
      out.ref
        ..structSize = sizeOf<QwiReaderStats>()
        ..version = qwiBrowseApiVersion;
      final int status = _sourceReaderStatsFn(source, out, reset ? 1 : 0);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final QwiReaderStats s = out.ref;
      final bool none = s.minOffset == 0xffffffffffffffff;
      return ImageReaderStats(
        calls: s.calls,
        requestedBytes: s.bytesRequested,
        bytes: s.bytesRead,
        maxRequest: s.maxRequest,
        minOffset: none ? -1 : s.minOffset,
        maxEnd: s.maxEnd,
        shortReads: s.shortReads,
      );
    } finally {
      calloc.free(out);
    }
  }

  // -- M6-3 async / cache / accounting -------------------------------------

  /// Lazily resolves the appended M6-3 async/cache/accounting symbols and
  /// checks the Dart-side sizes of the four new value structures.  An M6-2
  /// library (view symbols, no async symbols) keeps every probe/source/view
  /// call working; only executor/job/cache/accounting/shutdown calls fail with
  /// unsupported / capability.missing.
  void _requireAsync() {
    _requireView();
    if (_asyncResolved) {
      if (_asyncAvailable) {
        return;
      }
      throw ImageSdkError(
        code: ImageFailure.unsupported,
        operation: 'async',
        message: 'This library does not provide the M6-3 async API: '
            '${_asyncUnavailableReason.isEmpty ? 'appended symbols are missing' : _asyncUnavailableReason}',
        detail: 'capability.missing',
        status: qwiEUnsupported,
        statusName: 'unsupported',
      );
    }
    _asyncResolved = true;

    final List<int> actualSizes = <int>[
      sizeOf<QwiExecutorOptions>(),
      sizeOf<QwiCacheOptions>(),
      sizeOf<QwiCacheStats>(),
      sizeOf<QwiAccounting>(),
    ];
    const List<int> expectedSizes = <int>[32, 40, 120, 192];
    for (int i = 0; i < expectedSizes.length; i++) {
      if (actualSizes[i] != expectedSizes[i]) {
        _asyncUnavailableReason = 'Dart FFI async structure layout mismatch';
        throw QuirewiseIncompatibleLibraryException(
          path: libraryPath,
          reportedAbi: abiVersion,
          expectedAbi: qwiAbiVersion,
          reason: 'Dart FFI M6-3 structure sizes are $actualSizes; expected '
              '$expectedSizes (64-bit ABI 1 async/cache/accounting structures)',
        );
      }
    }

    try {
      _executorCreateFn = _library
          .lookupFunction<_ExecutorCreateC, _ExecutorCreateD>('qwi_executor_create');
      _executorReleaseFn = _library
          .lookupFunction<_ExecutorReleaseC, _ExecutorReleaseD>('qwi_executor_release');
      _executorSubmitFn = _library
          .lookupFunction<_ExecutorSubmitC, _ExecutorSubmitD>('qwi_executor_submit');
      _executorDrainFn =
          _library.lookupFunction<_ExecutorDrainC, _ExecutorDrainD>('qwi_executor_drain');
      _executorSetPrefetchFn = _library
          .lookupFunction<_ExecutorSetPrefetchC, _ExecutorSetPrefetchD>(
              'qwi_executor_set_prefetch');
      _jobPollFn = _library.lookupFunction<_JobPollC, _JobPollD>('qwi_job_poll');
      _jobWaitFn = _library.lookupFunction<_JobWaitC, _JobWaitD>('qwi_job_wait');
      _jobResultFn = _library.lookupFunction<_JobResultC, _JobResultD>('qwi_job_result');
      _jobCancelFn = _library.lookupFunction<_JobCancelC, _JobCancelD>('qwi_job_cancel');
      _jobReleaseFn = _library.lookupFunction<_JobReleaseC, _JobReleaseD>('qwi_job_release');
      _contextShutdownFn = _library
          .lookupFunction<_ContextShutdownC, _ContextShutdownD>('qwi_context_shutdown');
      _contextAccountingFn = _library
          .lookupFunction<_ContextAccountingC, _ContextAccountingD>('qwi_context_accounting');
      _cacheCreateFn =
          _library.lookupFunction<_CacheCreateC, _CacheCreateD>('qwi_cache_create');
      _cacheReleaseFn =
          _library.lookupFunction<_CacheReleaseC, _CacheReleaseD>('qwi_cache_release');
      _cacheStatsFn = _library.lookupFunction<_CacheStatsC, _CacheStatsD>('qwi_cache_stats');
      _cacheClearFn = _library.lookupFunction<_CacheClearC, _CacheClearD>('qwi_cache_clear');
      _cacheSetBudgetFn = _library
          .lookupFunction<_CacheSetBudgetC, _CacheSetBudgetD>('qwi_cache_set_budget');
      _cacheInvalidateSourceFn = _library
          .lookupFunction<_CacheInvalidateSourceC, _CacheInvalidateSourceD>(
              'qwi_cache_invalidate_source');
      _cacheInvalidateGenerationFn = _library
          .lookupFunction<_CacheInvalidateGenerationC, _CacheInvalidateGenerationD>(
              'qwi_cache_invalidate_generation');
    } on ArgumentError catch (error) {
      _asyncUnavailableReason = 'missing appended async symbol: $error';
      throw ImageSdkError(
        code: ImageFailure.unsupported,
        operation: 'async',
        message: 'This library does not provide the complete M6-3 async API '
            '(missing appended symbol: $error)',
        detail: 'capability.missing',
        status: qwiEUnsupported,
        statusName: 'unsupported',
      );
    }
    _asyncAvailable = true;
  }

  /// Lazily resolves the appended M6-4 timeline symbols and checks the
  /// Dart-side sizes of the three new value structures.  An M6-3 library keeps
  /// every earlier call working; only timeline calls fail with unsupported /
  /// capability.missing.
  void _requireTimeline() {
    _requireAsync();
    if (_timelineResolved) {
      if (_timelineAvailable) {
        return;
      }
      throw ImageSdkError(
        code: ImageFailure.unsupported,
        operation: 'timeline',
        message: 'This library does not provide the M6-4 timeline API: '
            '${_timelineUnavailableReason.isEmpty ? 'appended symbols are missing' : _timelineUnavailableReason}',
        detail: 'capability.missing',
        status: qwiEUnsupported,
        statusName: 'unsupported',
      );
    }
    _timelineResolved = true;

    final List<int> actualSizes = <int>[
      sizeOf<QwiTimelineInfo>(),
      sizeOf<QwiTimelineFrame>(),
      sizeOf<QwiTimelinePosition>(),
    ];
    const List<int> expectedSizes = <int>[48, 48, 64];
    for (int i = 0; i < expectedSizes.length; i++) {
      if (actualSizes[i] != expectedSizes[i]) {
        _timelineUnavailableReason = 'Dart FFI timeline structure layout mismatch';
        throw QuirewiseIncompatibleLibraryException(
          path: libraryPath,
          reportedAbi: abiVersion,
          expectedAbi: qwiAbiVersion,
          reason: 'Dart FFI M6-4 timeline structure sizes are $actualSizes; '
              'expected $expectedSizes (64-bit ABI 1 timeline structures)',
        );
      }
    }

    try {
      _timelineCreateFn = _library.lookupFunction<_TimelineCreateC, _TimelineCreateD>(
          'qwi_timeline_create');
      _timelineReleaseFn =
          _library.lookupFunction<_TimelineReleaseC, _TimelineReleaseD>('qwi_timeline_release');
      _timelineInfoFn =
          _library.lookupFunction<_TimelineInfoC, _TimelineInfoD>('qwi_timeline_info');
      _timelineFrameFn =
          _library.lookupFunction<_TimelineFrameC, _TimelineFrameD>('qwi_timeline_frame');
      _timelineAtFn = _library.lookupFunction<_TimelineAtC, _TimelineAtD>('qwi_timeline_at');
      _timelineSeekIndexFn = _library
          .lookupFunction<_TimelineSeekIndexC, _TimelineSeekIndexD>('qwi_timeline_seek_index');
    } on ArgumentError catch (error) {
      _timelineUnavailableReason = 'missing appended timeline symbol: $error';
      throw ImageSdkError(
        code: ImageFailure.unsupported,
        operation: 'timeline',
        message: 'This library does not provide the complete M6-4 timeline API '
            '(missing appended symbol: $error)',
        detail: 'capability.missing',
        status: qwiEUnsupported,
        statusName: 'unsupported',
      );
    }
    _timelineAvailable = true;
  }

  /// M6-4: creates a timeline over an animated source (static/TIFF →
  /// unsupported / timeline.not_animated).
  Pointer<QwiTimeline> timelineCreate(Pointer<QwiSource> source) {
    _requireTimeline();
    final Pointer<Pointer<QwiTimeline>> out = calloc<Pointer<QwiTimeline>>();
    try {
      final int status = _timelineCreateFn(source, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final Pointer<QwiTimeline> timeline = out.value;
      if (timeline.address == 0) {
        throw ImageSdkError(
          code: ImageFailure.internal,
          operation: 'qwi_timeline_create',
          message: 'native timeline create reported success without publishing a timeline',
          detail: 'internal.state',
          status: qwiEInternal,
          statusName: 'internal',
        );
      }
      return timeline;
    } finally {
      calloc.free(out);
    }
  }

  /// M6-4: release a timeline (NULL is a no-op).
  void timelineRelease(Pointer<QwiTimeline> timeline) {
    if (timeline.address != 0) {
      _timelineReleaseFn(timeline);
    }
  }

  /// M6-4: timing plan facts (animation frames only; cover excluded).
  ImageTimelineInfo timelineInfo(Pointer<QwiTimeline> timeline) {
    _requireTimeline();
    final Pointer<QwiTimelineInfo> out = calloc<QwiTimelineInfo>();
    try {
      out.ref
        ..structSize = sizeOf<QwiTimelineInfo>()
        ..version = qwiBrowseApiVersion;
      final int status = _timelineInfoFn(timeline, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final QwiTimelineInfo i = out.ref;
      return ImageTimelineInfo(
        frameCount: i.frameCount,
        hasLoop: i.hasLoop != 0,
        loops: i.loops,
        totalDurationMs: i.totalDurationMs,
      );
    } finally {
      calloc.free(out);
    }
  }

  /// M6-4: timing facts of animation frame [frameIndex].
  ImageTimelineFrame timelineFrame(Pointer<QwiTimeline> timeline, int frameIndex) {
    _requireTimeline();
    final Pointer<QwiTimelineFrame> out = calloc<QwiTimelineFrame>();
    try {
      out.ref
        ..structSize = sizeOf<QwiTimelineFrame>()
        ..version = qwiBrowseApiVersion;
      final int status = _timelineFrameFn(timeline, frameIndex, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final QwiTimelineFrame f = out.ref;
      return ImageTimelineFrame(
        frameIndex: f.frameIndex,
        delayMs: f.delayMs,
        viewFrameIndex: f.viewFrameIndex,
        startMs: f.startMs,
      );
    } finally {
      calloc.free(out);
    }
  }

  /// M6-4: map an absolute playback time (ms) to a timeline position.
  ImageTimelinePosition timelineAt(Pointer<QwiTimeline> timeline, int timeMs) {
    _requireTimeline();
    final Pointer<QwiTimelinePosition> out = calloc<QwiTimelinePosition>();
    try {
      out.ref
        ..structSize = sizeOf<QwiTimelinePosition>()
        ..version = qwiBrowseApiVersion;
      final int status = _timelineAtFn(timeline, timeMs, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      return _readTimelinePosition(out.ref);
    } finally {
      calloc.free(out);
    }
  }

  /// M6-4: position at the start of animation frame [frameIndex], iteration 0.
  ImageTimelinePosition timelineSeekIndex(Pointer<QwiTimeline> timeline, int frameIndex) {
    _requireTimeline();
    final Pointer<QwiTimelinePosition> out = calloc<QwiTimelinePosition>();
    try {
      out.ref
        ..structSize = sizeOf<QwiTimelinePosition>()
        ..version = qwiBrowseApiVersion;
      final int status = _timelineSeekIndexFn(timeline, frameIndex, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      return _readTimelinePosition(out.ref);
    } finally {
      calloc.free(out);
    }
  }

  ImageTimelinePosition _readTimelinePosition(QwiTimelinePosition p) => ImageTimelinePosition(
        frameIndex: p.frameIndex,
        frameDelayMs: p.frameDelayMs,
        iteration: p.iteration,
        localMs: p.localMs,
        frameStartMs: p.frameStartMs,
        iterationStartMs: p.iterationStartMs,
        frameLocalMs: p.frameLocalMs,
      );

  Pointer<QwiCache> cacheCreate(
      {required int maxBytes, int maxEntries = 0, int maxEntryBytes = 0}) {
    _requireAsync();
    final Pointer<QwiCacheOptions> options = calloc<QwiCacheOptions>();
    final Pointer<Pointer<QwiCache>> out = calloc<Pointer<QwiCache>>();
    try {
      options.ref
        ..structSize = sizeOf<QwiCacheOptions>()
        ..version = qwiBrowseApiVersion
        ..maxBytes = maxBytes
        ..maxEntries = maxEntries
        ..maxEntryBytes = maxEntryBytes
        ..reserved0 = 0
        ..reserved1 = 0;
      final int status = _cacheCreateFn(_requireContext(), options, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final Pointer<QwiCache> cache = out.value;
      if (cache.address == 0) {
        throw ImageSdkError(
          code: ImageFailure.internal,
          operation: 'qwi_cache_create',
          message: 'native cache create reported success without publishing a cache',
          detail: 'internal.state',
          status: qwiEInternal,
          statusName: 'internal',
        );
      }
      return cache;
    } finally {
      calloc.free(options);
      calloc.free(out);
    }
  }

  void cacheRelease(Pointer<QwiCache> cache) {
    if (cache.address != 0) {
      _requireAsync();
      _cacheReleaseFn(cache);
    }
  }

  ImageCacheStats cacheStats(Pointer<QwiCache> cache) {
    _requireAsync();
    final Pointer<QwiCacheStats> out = calloc<QwiCacheStats>();
    try {
      out.ref
        ..structSize = sizeOf<QwiCacheStats>()
        ..version = qwiBrowseApiVersion;
      final int status = _cacheStatsFn(cache, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final QwiCacheStats s = out.ref;
      return ImageCacheStats(
        hits: s.hits,
        misses: s.misses,
        evictions: s.evictions,
        entries: s.entries,
        bytes: s.bytes,
        peakBytes: s.peakBytes,
        stores: s.stores,
        rejectedTooLarge: s.rejectedTooLarge,
        invalidations: s.invalidations,
        maxBytes: s.maxBytes,
        maxEntries: s.maxEntries,
        maxEntryBytes: s.maxEntryBytes,
      );
    } finally {
      calloc.free(out);
    }
  }

  void cacheClear(Pointer<QwiCache> cache) {
    final int status = _cacheClearFn(cache);
    if (status != qwiOk) {
      _throwNativeError();
    }
  }

  void cacheSetBudget(Pointer<QwiCache> cache, int maxBytes) {
    final int status = _cacheSetBudgetFn(cache, maxBytes);
    if (status != qwiOk) {
      _throwNativeError();
    }
  }

  void cacheInvalidateSource(Pointer<QwiCache> cache, int contentTag) {
    final int status = _cacheInvalidateSourceFn(cache, contentTag);
    if (status != qwiOk) {
      _throwNativeError();
    }
  }

  void cacheInvalidateGeneration(Pointer<QwiCache> cache, int generation) {
    final int status = _cacheInvalidateGenerationFn(cache, generation);
    if (status != qwiOk) {
      _throwNativeError();
    }
  }

  Pointer<QwiExecutor> executorCreate(
      {required int workerCount,
      required int queueDepth,
      required bool prefetchEnabled,
      required int maxLiveJobs}) {
    _requireAsync();
    final Pointer<QwiExecutorOptions> options = calloc<QwiExecutorOptions>();
    final Pointer<Pointer<QwiExecutor>> out = calloc<Pointer<QwiExecutor>>();
    try {
      options.ref
        ..structSize = sizeOf<QwiExecutorOptions>()
        ..version = qwiBrowseApiVersion
        ..workerCount = workerCount
        ..queueDepth = queueDepth
        ..prefetchEnabled = prefetchEnabled ? 1 : 0
        ..maxLiveJobs = maxLiveJobs
        ..reserved0 = 0
        ..reserved1 = 0;
      final int status = _executorCreateFn(_requireContext(), options, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final Pointer<QwiExecutor> executor = out.value;
      if (executor.address == 0) {
        throw ImageSdkError(
          code: ImageFailure.internal,
          operation: 'qwi_executor_create',
          message: 'native executor create reported success without publishing an executor',
          detail: 'internal.state',
          status: qwiEInternal,
          statusName: 'internal',
        );
      }
      return executor;
    } finally {
      calloc.free(options);
      calloc.free(out);
    }
  }

  void executorRelease(Pointer<QwiExecutor> executor) {
    if (executor.address != 0) {
      _requireAsync();
      _executorReleaseFn(executor);
    }
  }

  Pointer<QwiJob> executorSubmit(Pointer<QwiExecutor> executor, Pointer<QwiView> view,
      ImageViewRequest request, {required bool prefetch}) {
    final Pointer<QwiViewRequest> nativeRequest = calloc<QwiViewRequest>();
    final Pointer<Pointer<QwiJob>> out = calloc<Pointer<QwiJob>>();
    try {
      _fillViewRequest(nativeRequest, request,
          flags: prefetch ? qwiViewRequestPrefetch : 0);
      final int status = _executorSubmitFn(executor, view, nativeRequest, out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final Pointer<QwiJob> job = out.value;
      if (job.address == 0) {
        throw ImageSdkError(
          code: ImageFailure.internal,
          operation: 'qwi_executor_submit',
          message: 'native executor submit reported success without publishing a job',
          detail: 'internal.state',
          status: qwiEInternal,
          statusName: 'internal',
        );
      }
      return job;
    } finally {
      calloc.free(nativeRequest);
      calloc.free(out);
    }
  }

  /// Returns true when drained, false on timeout (QWI_E_TIMEOUT).
  bool executorDrain(Pointer<QwiExecutor> executor, int timeoutMs) {
    final int status = _executorDrainFn(executor, timeoutMs);
    if (status == qwiOk) {
      return true;
    }
    if (status == qwiETimeout) {
      return false;
    }
    _throwNativeError();
  }

  void executorSetPrefetch(Pointer<QwiExecutor> executor, bool enabled) {
    final int status = _executorSetPrefetchFn(executor, enabled ? 1 : 0);
    if (status != qwiOk) {
      _throwNativeError();
    }
  }

  ImageJobState jobPoll(Pointer<QwiJob> job) {
    _requireAsync();
    final Pointer<Uint32> state = calloc<Uint32>();
    try {
      final int status = _jobPollFn(job, state);
      if (status != qwiOk) {
        _throwNativeError();
      }
      return _imageJobState(state.value);
    } finally {
      calloc.free(state);
    }
  }

  /// Returns the terminal state, or null when the timeout expired.
  ImageJobState? jobWait(Pointer<QwiJob> job, int timeoutMs) {
    _requireAsync();
    final Pointer<Uint32> state = calloc<Uint32>();
    try {
      final int status = _jobWaitFn(job, timeoutMs, state);
      if (status == qwiOk) {
        return _imageJobState(state.value);
      }
      if (status == qwiETimeout) {
        return null;
      }
      _throwNativeError();
    } finally {
      calloc.free(state);
    }
  }

  ImageViewResult jobResult(Pointer<QwiJob> job) {
    _requireAsync();
    final Pointer<Pointer<QwiBuffer>> out = calloc<Pointer<QwiBuffer>>();
    final Pointer<QwiViewResult> result = calloc<QwiViewResult>();
    try {
      result.ref
        ..structSize = sizeOf<QwiViewResult>()
        ..version = qwiBrowseApiVersion;
      final int status = _jobResultFn(job, out, result);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final Pointer<QwiBuffer> buffer = out.value;
      if (buffer.address == 0) {
        throw ImageSdkError(
          code: ImageFailure.internal,
          operation: 'qwi_job_result',
          message: 'native job result reported success without publishing a buffer',
          detail: 'internal.state',
          status: qwiEInternal,
          statusName: 'internal',
        );
      }
      final ({int format, int width, int height, Uint8List bytes}) taken =
          _takeBuffer(buffer);
      final QwiViewResult r = result.ref;
      if (taken.format != qwiBufferRgba8 ||
          taken.width != r.width ||
          taken.height != r.height ||
          taken.bytes.length != r.width * r.height * 4) {
        throw ImageSdkError(
          code: ImageFailure.internal,
          operation: 'qwi_job_result',
          message: 'native job result returned format ${taken.format} / '
              '${taken.bytes.length} bytes for ${taken.width}x${taken.height}, '
              'expected RGBA8 ${r.width}x${r.height}',
          detail: 'internal.state',
          status: qwiEInternal,
          statusName: 'internal',
        );
      }
      return ImageViewResult(
        raster: (width: taken.width, height: taken.height, rgba: taken.bytes),
        frame: r.frame,
        flags: r.flags,
        generation: r.generation,
        decodedBytes: r.decodedBytes,
        workingBytes: r.workingBytes,
        outputBytes: r.outputBytes,
        cacheBytes: r.cacheBytes,
      );
    } finally {
      calloc.free(out);
      calloc.free(result);
    }
  }

  _JobResultOwnedD? _jobResultOwnedFn;
  _RasterDataD? _rasterDataFn;
  _RasterReleaseD? _rasterReleaseFn;
  bool? _ownedRasterSupported;

  void _ensureOwnedRasterFns() {
    if (_jobResultOwnedFn != null) return;
    _jobResultOwnedFn = _library.lookupFunction<_JobResultOwnedC, _JobResultOwnedD>(
        'qwi_job_result_owned');
    _rasterDataFn =
        _library.lookupFunction<_RasterDataC, _RasterDataD>('qwi_raster_data');
    _rasterReleaseFn = _library
        .lookupFunction<_RasterReleaseC, _RasterReleaseD>('qwi_raster_release');
  }

  /// True when the loaded native library exports the owned-raster symbols.
  /// Older libraries load normally and keep the copy-based result path.
  bool get supportsOwnedRaster {
    if (_ownedRasterSupported == null) {
      try {
        _ensureOwnedRasterFns();
        _ownedRasterSupported = true;
      } on ArgumentError {
        _ownedRasterSupported = false;
      }
    }
    return _ownedRasterSupported!;
  }

  /// Fetches the job result as an owned native raster without copying pixels
  /// into Dart.  Returns raw addresses plus the tile metadata; on success the
  /// caller owns the raster and must release it exactly once with
  /// `qwi_raster_release` (see OwnedRasterReleaser).
  ({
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
  }) jobResultOwned(Pointer<QwiJob> job) {
    _requireAsync();
    if (!supportsOwnedRaster) {
      throw ImageSdkError(
        code: ImageFailure.unsupported,
        operation: 'qwi_job_result_owned',
        message: 'the loaded native library does not provide owned raster delivery',
        detail: 'view.result.owned_unavailable',
        status: qwiEUnsupported,
        statusName: 'unsupported',
      );
    }
    final Pointer<Pointer<QwiOwnedRaster>> out = calloc<Pointer<QwiOwnedRaster>>();
    final Pointer<QwiViewResult> result = calloc<QwiViewResult>();
    try {
      result.ref
        ..structSize = sizeOf<QwiViewResult>()
        ..version = qwiBrowseApiVersion;
      final int status = _jobResultOwnedFn!(job, out, result);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final Pointer<QwiOwnedRaster> raster = out.value;
      if (raster == nullptr) {
        throw ImageSdkError(
          code: ImageFailure.internal,
          operation: 'qwi_job_result_owned',
          message: 'native owned job result reported success without publishing a raster',
          detail: 'internal.state',
          status: qwiEInternal,
          statusName: 'internal',
        );
      }
      final Pointer<UintPtr> sizeOut = calloc<UintPtr>();
      try {
        final Pointer<Uint8> data = _rasterDataFn!(raster, sizeOut);
        final QwiViewResult r = result.ref;
        final int size = sizeOut.value;
        if (data == nullptr || size != r.width * r.height * 4) {
          _rasterReleaseFn!(raster);
          throw ImageSdkError(
            code: ImageFailure.internal,
            operation: 'qwi_job_result_owned',
            message: 'native owned job result returned $size bytes for '
                '${r.width}x${r.height}, expected RGBA8',
            detail: 'internal.state',
            status: qwiEInternal,
            statusName: 'internal',
          );
        }
        return (
          raster: raster,
          data: data,
          size: size,
          info: (
            width: r.width,
            height: r.height,
            frame: r.frame,
            flags: r.flags,
            generation: r.generation,
            decodedBytes: r.decodedBytes,
            workingBytes: r.workingBytes,
            outputBytes: r.outputBytes,
            cacheBytes: r.cacheBytes,
          ),
        );
      } finally {
        calloc.free(sizeOut);
      }
    } finally {
      calloc.free(out);
      calloc.free(result);
    }
  }

  void rasterRelease(Pointer<QwiOwnedRaster> raster) {
    if (raster == nullptr) return;
    _ensureOwnedRasterFns();
    _rasterReleaseFn!(raster);
  }

  void jobCancel(Pointer<QwiJob> job) {
    _requireAsync();
    final int status = _jobCancelFn(job);
    if (status != qwiOk) {
      _throwNativeError();
    }
  }

  void jobRelease(Pointer<QwiJob> job) {
    if (job.address != 0) {
      _jobReleaseFn(job);
    }
  }

  /// Returns true when drained, false on timeout (QWI_E_TIMEOUT).
  bool contextShutdown(int timeoutMs) {
    _requireAsync();
    final int status = _contextShutdownFn(_requireContext(), timeoutMs);
    if (status == qwiOk) {
      return true;
    }
    if (status == qwiETimeout) {
      return false;
    }
    _throwNativeError();
  }

  ImageAccounting contextAccounting() {
    _requireAsync();
    final Pointer<QwiAccounting> out = calloc<QwiAccounting>();
    try {
      out.ref
        ..structSize = sizeOf<QwiAccounting>()
        ..version = qwiBrowseApiVersion;
      final int status = _contextAccountingFn(_requireContext(), out);
      if (status != qwiOk) {
        _throwNativeError();
      }
      final QwiAccounting a = out.ref;
      return ImageAccounting(
        flags: a.flags,
        sourceLive: a.sourceLive,
        sourcePeak: a.sourcePeak,
        decodedLive: a.decodedLive,
        decodedPeak: a.decodedPeak,
        workingLive: a.workingLive,
        workingPeak: a.workingPeak,
        cacheLive: a.cacheLive,
        cachePeak: a.cachePeak,
        outputLive: a.outputLive,
        outputPeak: a.outputPeak,
        jobMetadataLive: a.jobMetadataLive,
        jobMetadataPeak: a.jobMetadataPeak,
        cacheHits: a.cacheHits,
        cacheMisses: a.cacheMisses,
        cacheEvictions: a.cacheEvictions,
        decodeCalls: a.decodeCalls,
        copyCalls: a.copyCalls,
        scratchPeakBytes: a.scratchPeakBytes,
      );
    } finally {
      calloc.free(out);
    }
  }

  ImageSourceInfo _readSourceInfo(Pointer<QwiSourceInfo> pointer) {
    final QwiSourceInfo s = pointer.ref;
    return ImageSourceInfo(
      detect: _imageDetection(s.detect),
      sequenceKind: _imageSequenceKind(s.sequenceKind),
      defaultRole: _imageDefaultRole(s.defaultRole),
      alpha: _imageAlphaKind(s.alpha),
      colourPolicy: _imageColourPolicy(s.colourPolicy),
      storedWidth: s.storedWidth,
      storedHeight: s.storedHeight,
      displayWidth: s.displayWidth,
      displayHeight: s.displayHeight,
      orientation: s.orientation,
      bitDepth: s.bitDepth,
      channels: s.channels,
      frameCount: s.frameCount,
      animationFrameCount: s.animationFrameCount,
      pageCount: s.pageCount,
      layerCount: s.layerCount,
      hasCover: s.hasCover != 0,
      hasEmbeddedThumbnail: s.hasEmbeddedThumbnail != 0,
      flags: s.flags,
      operations: s.operations,
      limitations: s.limitations,
      totalBytes: s.totalBytes,
      contentTag: s.contentTag,
      requestedBytes: s.requestedBytes,
      readBytes: s.readBytes,
      format: _fixedCharString(s.format, 16),
    );
  }
}

/// Decodes a fixed-size NUL-terminated byte array into a Dart string.
String _fixedCharString(Array<Uint8> array, int length) {
  final List<int> bytes = <int>[];
  for (int i = 0; i < length; i++) {
    final int b = array[i];
    if (b == 0) {
      break;
    }
    bytes.add(b);
  }
  return utf8.decode(bytes, allowMalformed: true);
}

ImageDetection _imageDetection(int value) => switch (value) {
      qwiDetectSupported => ImageDetection.supported,
      qwiDetectKnownUnsupported => ImageDetection.knownUnsupported,
      qwiDetectCorrupt => ImageDetection.corrupt,
      _ => ImageDetection.unknown,
    };

ImageSequenceKind _imageSequenceKind(int value) => switch (value) {
      qwiSequenceSingle => ImageSequenceKind.single,
      qwiSequenceAnimation => ImageSequenceKind.animation,
      qwiSequencePages => ImageSequenceKind.pages,
      qwiSequenceLayers => ImageSequenceKind.layers,
      _ => ImageSequenceKind.unknown,
    };

ImageDefaultRole _imageDefaultRole(int value) => switch (value) {
      qwiDefaultOnly => ImageDefaultRole.only,
      qwiDefaultAnimationFrame0 => ImageDefaultRole.animationFrame0,
      qwiDefaultCoverOutsideAnimation => ImageDefaultRole.coverOutsideAnimation,
      qwiDefaultComposite => ImageDefaultRole.composite,
      qwiDefaultPage0 => ImageDefaultRole.page0,
      qwiDefaultLayer => ImageDefaultRole.layer,
      _ => ImageDefaultRole.unknown,
    };

ImageFrameKind _imageFrameKind(int value) => switch (value) {
      qwiFrameDefault => ImageFrameKind.defaultImage,
      qwiFrameCover => ImageFrameKind.cover,
      qwiFrameAnimation => ImageFrameKind.animation,
      qwiFramePage => ImageFrameKind.page,
      qwiFrameLayer => ImageFrameKind.layer,
      qwiFrameComposite => ImageFrameKind.composite,
      _ => ImageFrameKind.unknown,
    };

ImageAlphaKind _imageAlphaKind(int value) => switch (value) {
      qwiAlphaNone => ImageAlphaKind.none,
      qwiAlphaStraight => ImageAlphaKind.straight,
      qwiAlphaAssociated => ImageAlphaKind.associated,
      qwiAlphaLost => ImageAlphaKind.lost,
      _ => ImageAlphaKind.unknown,
    };

ImageColourPolicy _imageColourPolicy(int value) => switch (value) {
      qwiColourCodecRgba8 => ImageColourPolicy.codecRgba8,
      _ => ImageColourPolicy.unknown,
    };

ImageThumbnailInterpolation _imageThumbnailInterpolation(int value) => switch (value) {
      qwiThumbNearest => ImageThumbnailInterpolation.nearest,
      _ => ImageThumbnailInterpolation.unknown,
    };

ImageThumbnailSource _imageThumbnailSource(int value) => switch (value) {
      qwiThumbFullDecodeSampled => ImageThumbnailSource.fullDecodeSampled,
      qwiThumbReducedDecode => ImageThumbnailSource.reducedDecode,
      qwiThumbEmbedded => ImageThumbnailSource.embedded,
      _ => ImageThumbnailSource.unknown,
    };

ImageJobState _imageJobState(int value) => switch (value) {
      0 => ImageJobState.queued,
      1 => ImageJobState.running,
      2 => ImageJobState.succeeded,
      3 => ImageJobState.failed,
      4 => ImageJobState.cancelled,
      _ => ImageJobState.unknown,
    };
