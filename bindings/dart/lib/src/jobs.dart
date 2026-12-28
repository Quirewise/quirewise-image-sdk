/// M6-3 value types: job state, cache stats and per-context accounting.
library;

/// Lifecycle state of one asynchronous view job (`QwiJobState`).
enum ImageJobState {
  /// Waiting for a worker slot.
  queued,

  /// A worker is decoding / mapping the request.
  running,

  /// The worker finished successfully.  Whether the pixels may be delivered
  /// is decided by `ImageJob.result()` (generation check → stale).
  succeeded,

  /// The worker finished with an error; `result()` reports the failure.
  failed,

  /// Cancelled (queued, running or by context shutdown).
  cancelled,

  /// A value this binding does not know (newer library).
  unknown;

  /// True for a terminal state (succeeded / failed / cancelled).
  bool get isTerminal =>
      this == ImageJobState.succeeded ||
      this == ImageJobState.failed ||
      this == ImageJobState.cancelled;
}

/// One `QwiCacheStats` record: LRU output-cache limits, retained state and
/// cumulative counters.
final class ImageCacheStats {
  const ImageCacheStats({
    required this.hits,
    required this.misses,
    required this.evictions,
    required this.entries,
    required this.bytes,
    required this.peakBytes,
    required this.stores,
    required this.rejectedTooLarge,
    required this.invalidations,
    required this.maxBytes,
    required this.maxEntries,
    required this.maxEntryBytes,
  });

  final int hits;
  final int misses;
  final int evictions;
  final int entries;
  final int bytes;
  final int peakBytes;
  final int stores;
  final int rejectedTooLarge;
  final int invalidations;
  final int maxBytes;
  final int maxEntries;
  final int maxEntryBytes;

  @override
  String toString() =>
      'ImageCacheStats(entries: $entries, bytes: $bytes, '
      'hits: $hits, misses: $misses, evictions: $evictions)';
}

/// One `QwiAccounting` record: per-context live/peak byte categories,
/// counters and the `SCRATCH_UNKNOWN` flag.
///
/// The native accounting excludes Dart-side copies; the async session keeps
/// its own copy counters separately.  `scratchUnknown` is always true in
/// this revision (codec scratch is not observable without an allocator
/// hook); `scratchPeakBytes` is then `UINT64_MAX` (reported as -1 by the
/// 64-bit Dart FFI int).
final class ImageAccounting {
  const ImageAccounting({
    required this.flags,
    required this.sourceLive,
    required this.sourcePeak,
    required this.decodedLive,
    required this.decodedPeak,
    required this.workingLive,
    required this.workingPeak,
    required this.cacheLive,
    required this.cachePeak,
    required this.outputLive,
    required this.outputPeak,
    required this.jobMetadataLive,
    required this.jobMetadataPeak,
    required this.cacheHits,
    required this.cacheMisses,
    required this.cacheEvictions,
    required this.decodeCalls,
    required this.copyCalls,
    required this.scratchPeakBytes,
  });

  /// Raw `QWI_ACCOUNTING_FLAG_*` bits.
  final int flags;

  /// Codec scratch is not observable (always set in this revision).
  bool get scratchUnknown => (flags & 1) != 0;

  final int sourceLive;
  final int sourcePeak;
  final int decodedLive;
  final int decodedPeak;
  final int workingLive;
  final int workingPeak;
  final int cacheLive;
  final int cachePeak;
  final int outputLive;
  final int outputPeak;
  final int jobMetadataLive;
  final int jobMetadataPeak;

  final int cacheHits;
  final int cacheMisses;
  final int cacheEvictions;
  final int decodeCalls;
  final int copyCalls;

  /// `UINT64_MAX` (the 64-bit Dart int -1) while [scratchUnknown] is set.
  final int scratchPeakBytes;

  @override
  String toString() =>
      'ImageAccounting(source: $sourceLive/$sourcePeak, '
      'decoded: $decodedLive/$decodedPeak, working: $workingLive/$workingPeak, '
      'cache: $cacheLive/$cachePeak, output: $outputLive/$outputPeak, '
      'jobMeta: $jobMetadataLive/$jobMetadataPeak, decodes: $decodeCalls)';
}
