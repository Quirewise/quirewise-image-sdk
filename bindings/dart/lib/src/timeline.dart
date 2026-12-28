// M6-4 animation timeline value types (host-owned clock).
//
// An ImageTimeline (see runtime.dart) is a read-only timing plan over an
// animated source (APNG, GIF, animated WebP).  It never runs a clock or a
// timer: the caller passes elapsed playback time in milliseconds to
// ImageTimeline.positionAt().  Timeline frame indexes count only real
// animation frames; a separate APNG cover is excluded.
library;

/// Timing plan facts of an animated source (`QwiTimelineInfo`).
final class ImageTimelineInfo {
  const ImageTimelineInfo({
    required this.frameCount,
    required this.hasLoop,
    required this.loops,
    required this.totalDurationMs,
  });

  /// Animation frames only (cover excluded); always >= 1.
  final int frameCount;

  /// True when loop metadata is present: [loops] is meaningful.
  final bool hasLoop;

  /// Loop count; `hasLoop && loops == 0` means infinite.
  final int loops;

  /// Sum of all animation frame delays: the duration of one iteration.
  final int totalDurationMs;

  /// True for `hasLoop && loops == 0`.
  bool get isInfinite => hasLoop && loops == 0;

  /// Number of allowed iterations, or null when infinite.
  ///
  /// A source without loop metadata ([hasLoop] false) is one play only.
  int? get iterationCount => isInfinite ? null : (hasLoop ? loops : 1);
}

/// Timing facts for one animation frame (`QwiTimelineFrame`).
final class ImageTimelineFrame {
  const ImageTimelineFrame({
    required this.frameIndex,
    required this.delayMs,
    required this.viewFrameIndex,
    required this.startMs,
  });

  /// Animation frame index `0 .. frameCount-1` (cover excluded).
  final int frameIndex;

  /// Frame duration in milliseconds.
  final int delayMs;

  /// Index for [ImageViewRequest.frame] / [ImageInput.frameInfo].
  ///
  /// For a source with a separate cover (APNG with a default image) this is
  /// `frameIndex + 1`; otherwise it equals [frameIndex].
  final int viewFrameIndex;

  /// Frame start offset within one iteration (milliseconds).
  final int startMs;
}

/// Where an absolute playback time lands (`QwiTimelinePosition`).
final class ImageTimelinePosition {
  const ImageTimelinePosition({
    required this.frameIndex,
    required this.frameDelayMs,
    required this.iteration,
    required this.localMs,
    required this.frameStartMs,
    required this.iterationStartMs,
    required this.frameLocalMs,
  });

  /// Animation frame index `0 .. frameCount-1` (cover excluded).
  final int frameIndex;

  /// Duration of that animation frame in milliseconds.
  final int frameDelayMs;

  /// Zero-based loop iteration.
  final int iteration;

  /// Time since the start of this ITERATION: `0 .. totalDurationMs-1`.
  /// For example, at t=2249 on the 750 ms APNG, iteration 2 starts at 1500
  /// so `localMs == 749`.
  final int localMs;

  /// Frame start offset within one iteration.
  final int frameStartMs;

  /// Absolute time at which this iteration started.
  final int iterationStartMs;

  /// Time since this frame's start: `localMs - frameStartMs`,
  /// `0 .. frameDelayMs-1`.  At t=2249 on the 750 ms APNG it is 49.
  final int frameLocalMs;

  /// Convenience alias for [frameIndex] (animation index).
  int get animationFrame => frameIndex;

  @override
  String toString() =>
      'ImageTimelinePosition(frame=$frameIndex, iteration=$iteration, localMs=$localMs, '
      'frameLocalMs=$frameLocalMs)';
}
