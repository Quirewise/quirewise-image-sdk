import 'dart:typed_data';

import 'constants.dart';
import 'errors.dart';

/// Signed Q32.32 origin helpers (native `int64_t origin_x_q32`).
///
/// A view origin is a fixed-point coordinate in scaled-display pixels with a
/// 32-bit fraction.  The frozen geometry only uses the integer part
/// (`floor(origin_q32 / 2^32)`): the fractional bits never add sub-pixel
/// interpolation.  Use [q32FromPixels] with a negative value to get a
/// negative floor (for example `q32FromPixels(-3.25)` is `-4 << 32`).
int q32FromPixels(num pixels) => (pixels * 4294967296).floor();

/// The numeric pixel value of a Q32.32 fixed-point coordinate.
double pixelsFromQ32(int q32) => q32 / 4294967296.0;

/// Validates the Dart-side representability of a view request before it is
/// packed into the native unsigned 32-bit / signed 64-bit fields.  Throws
/// [ImageSdkError] with code [ImageFailure.outOfRange] and detail
/// `view.viewport` / `view.tile` / `view.scale` / `frame.index` for values a
/// native field cannot represent (negative numbers and > 2^32-1); an origin
/// outside signed 64 bits throws [ArgumentError].  Zero / inconsistent but
/// representable values are left to the native validation.
void checkImageViewRequest(ImageViewRequest r, String operation) {
  const int maxUint32 = 0xffffffff;
  const int minInt64 = -9223372036854775808;
  const int maxInt64 = 9223372036854775807;
  ImageSdkError range(String detail, String message) => ImageSdkError(
        code: ImageFailure.outOfRange,
        operation: operation,
        message: message,
        detail: detail,
        status: qwiEOutOfRange,
        statusName: 'out_of_range',
      );
  if (r.viewportWidth < 0 ||
      r.viewportWidth > maxUint32 ||
      r.viewportHeight < 0 ||
      r.viewportHeight > maxUint32) {
    throw range('view.viewport',
        'viewport ${r.viewportWidth}x${r.viewportHeight} must fit unsigned 32-bit pixel sizes');
  }
  if (r.tileX < 0 ||
      r.tileX > maxUint32 ||
      r.tileY < 0 ||
      r.tileY > maxUint32 ||
      r.tileWidth < 0 ||
      r.tileWidth > maxUint32 ||
      r.tileHeight < 0 ||
      r.tileHeight > maxUint32) {
    throw range('view.tile',
        'tile (${r.tileX}, ${r.tileY}, ${r.tileWidth}x${r.tileHeight}) must fit unsigned 32-bit pixel values');
  }
  if (r.scaleNumerator < 0 ||
      r.scaleNumerator > maxUint32 ||
      r.scaleDenominator < 0 ||
      r.scaleDenominator > maxUint32) {
    throw range('view.scale',
        'scale ${r.scaleNumerator}/${r.scaleDenominator} must be a positive rational scale with unsigned 32-bit components');
  }
  if (r.frame < 0 || r.frame > maxUint32) {
    throw range('frame.index',
        'frame index ${r.frame} is outside the addressable range 0 .. frameCount-1');
  }
  if (r.originXQ32 < minInt64 ||
      r.originXQ32 > maxInt64 ||
      r.originYQ32 < minInt64 ||
      r.originYQ32 > maxInt64) {
    throw ArgumentError.value('(${r.originXQ32}, ${r.originYQ32})',
        'originXQ32/originYQ32', 'must fit a signed 64-bit Q32.32 integer');
  }
}

/// One M6-2 `QwiViewRequest`: a viewport, a tile inside it, a rational scale,
/// a signed Q32.32 origin in scaled-display pixels and a frame index.
///
/// Geometry (frozen, checked in 64-bit arithmetic by the native view):
/// with display dimensions `(dw, dh)` for the requested orientation policy,
///
/// ```text
/// sw = max(1, floor((dw*num + floor(den/2)) / den))     (likewise sh)
/// viewport pixel (vx, vy) -> scaled coordinate
///     sx = floor(origin_x_q32 / 2^32) + vx
///     sy = floor(origin_y_q32 / 2^32) + vy
/// if 0 <= sx < sw and 0 <= sy < sh:
///     dx = min(dw - 1, floor((2*sx + 1) * den / (2*num)))   (likewise dy)
///     pixel = display RGBA8 pixel (dx, dy)
/// else:
///     pixel = transparent black (0, 0, 0, 0)
/// ```
///
/// A tile result is byte-for-byte the matching crop of the whole-viewport
/// render.  There is no filtering beyond this nearest mapping, no gamma and no
/// colour management.
final class ImageViewRequest {
  const ImageViewRequest({
    required this.viewportWidth,
    required this.viewportHeight,
    this.tileX = 0,
    this.tileY = 0,
    this.tileWidth = 0,
    this.tileHeight = 0,
    this.scaleNumerator = 1,
    this.scaleDenominator = 1,
    this.originXQ32 = 0,
    this.originYQ32 = 0,
    this.frame = 0,
  });

  /// Viewport width in output pixels; must be > 0 (and fit an unsigned
  /// 32-bit integer).  A zero viewport fails with [ImageFailure.outOfRange]
  /// and detail `view.viewport`.
  final int viewportWidth;

  /// Viewport height in output pixels; see [viewportWidth].
  final int viewportHeight;

  /// Tile rectangle inside the viewport.  All four tile fields zero means
  /// "the whole viewport".  Otherwise the rectangle must be non-empty and
  /// inside the viewport (`tileX + tileWidth <= viewportWidth`, likewise Y);
  /// an invalid tile fails with [ImageFailure.outOfRange] / `view.tile`.
  final int tileX;
  final int tileY;
  final int tileWidth;
  final int tileHeight;

  /// Positive rational scale in output pixels per display pixel: `2/1`
  /// doubles, `3/2` enlarges by 1.5, `2/3` shrinks.  A zero numerator or
  /// denominator fails with [ImageFailure.outOfRange] / `view.scale`.
  final int scaleNumerator;
  final int scaleDenominator;

  /// Signed Q32.32 origin in scaled-display pixels (see [q32FromPixels]).
  final int originXQ32;
  final int originYQ32;

  /// Index in the SDK frame space (`0 .. frameCount-1`): a separate cover is
  /// index 0, animation frames / pages follow.  An out-of-range index fails
  /// with [ImageFailure.outOfRange] / `frame.index`.
  final int frame;

  /// True when the tile fields are all zero, i.e. the whole viewport is
  /// requested (native semantics).
  bool get isWholeViewport =>
      tileX == 0 && tileY == 0 && tileWidth == 0 && tileHeight == 0;

  /// The resolved tile width for this request: the explicit tile width, or
  /// the viewport width when all tile fields are zero.
  int get resolvedTileWidth => isWholeViewport ? viewportWidth : tileWidth;

  /// The resolved tile height for this request.
  int get resolvedTileHeight => isWholeViewport ? viewportHeight : tileHeight;

  @override
  String toString() =>
      'ImageViewRequest(viewport: ${viewportWidth}x$viewportHeight, '
      'tile: $tileX,$tileY ${resolvedTileWidth}x$resolvedTileHeight, '
      'scale: $scaleNumerator/$scaleDenominator, '
      'originQ32: $originXQ32,$originYQ32, frame: $frame)';
}

/// One rendered view tile (`QwiViewResult` plus the Dart-owned RGBA8 pixels).
final class ImageViewResult {
  const ImageViewResult({
    required this.raster,
    required this.frame,
    required this.flags,
    required this.generation,
    required this.decodedBytes,
    required this.workingBytes,
    required this.outputBytes,
    required this.cacheBytes,
  });

  /// Tight top-down straight RGBA8 pixels, a Dart-owned copy.  Its dimensions
  /// are the resolved tile dimensions (the same as [width]/[height]); the
  /// record has the same `({int width, int height, Uint8List rgba})` shape as
  /// the package's `Raster` typedef.
  final ({int width, int height, Uint8List rgba}) raster;

  /// Frame index echoed from the request.
  final int frame;

  /// Raw `QWI_VIEW_FLAG_*` bits.  Use the named getters below.
  final int flags;

  /// Per-view render counter: bumped by 1 on every `qwi_view_render` call
  /// made on the view (estimate does not bump it).  Seeded for the M6-3
  /// generation gate.
  final int generation;

  /// Full-frame codec raster bytes actually decoded by this render.
  final int decodedBytes;

  /// RGBA8 display raster bytes (`display_width * display_height * 4`)
  /// staged for the mapping.
  final int workingBytes;

  /// `width * height * 4`, the returned tile bytes.
  final int outputBytes;

  /// Bytes retained by a cache; always 0 in this revision (no cache).
  final int cacheBytes;

  /// Resolved tile width in output pixels.
  int get width => raster.width;

  /// Resolved tile height in output pixels.
  int get height => raster.height;

  /// RGBA8 pixels (the same object as `raster.rgba`).
  Uint8List get rgba => raster.rgba;

  /// True when the pixels came from a native per-codec region decoder.
  /// Always false in this revision: every format decodes the full frame
  /// first and crops (see [postCrop]).
  bool get nativeRegion => (flags & qwiViewFlagNativeRegion) != 0;

  /// True when the full frame was decoded and then cropped/scaled to the
  /// requested tile.  Always true for a successful render in this revision.
  bool get postCrop => (flags & qwiViewFlagPostCrop) != 0;

  /// True when this output was served by a cache.  Always false here (the
  /// cache/async family is M6-3).
  bool get fromCache => (flags & qwiViewFlagFromCache) != 0;

  /// True only when an EXIF orientation transform actually ran for this
  /// render (for example a JPEG with EXIF orientation 2..8 and the APPLY
  /// policy).  Identity orientation, decoders that already return upright
  /// pixels and the STORED policy leave this false.
  bool get orientationApplied => (flags & qwiViewFlagOrientationApplied) != 0;

  /// True when the scaled display dimensions differ from the display
  /// dimensions (that is, the rational scale changed the pixel geometry).
  bool get scaled => (flags & qwiViewFlagScaled) != 0;

  @override
  String toString() =>
      'ImageViewResult(${width}x$height, frame: $frame, '
      'flags: $flags, generation: $generation, outputBytes: $outputBytes)';
}

/// One `QwiViewCost`: what a render of a request would need, without
/// allocating pixels or decoding.
final class ImageViewCost {
  const ImageViewCost({
    required this.frame,
    required this.flags,
    required this.decodedWidth,
    required this.decodedHeight,
    required this.displayWidth,
    required this.displayHeight,
    required this.scaledWidth,
    required this.scaledHeight,
    required this.outputWidth,
    required this.outputHeight,
    required this.decodedBytes,
    required this.workingBytes,
    required this.outputBytes,
    required this.cacheBytes,
  });

  /// Frame index of the request.
  final int frame;

  /// Raw `QWI_VIEW_FLAG_*` bits a render would report.
  final int flags;

  /// Full-frame decode raster dimensions (the stored dimensions).
  final int decodedWidth;
  final int decodedHeight;

  /// View display dimensions after the orientation policy.
  final int displayWidth;
  final int displayHeight;

  /// Scaled display dimensions `(sw, sh)` for the requested rational scale.
  final int scaledWidth;
  final int scaledHeight;

  /// Resolved output tile dimensions `(tile_width, tile_height)`.
  final int outputWidth;
  final int outputHeight;

  /// Full-frame codec raster bytes a render would decode.  A conservative
  /// estimate for decoders whose frames actually decode less: for GIF
  /// optimized frames it is the full-frame RGBA size while
  /// [ImageViewResult.decodedBytes] reports the smaller actually-decoded
  /// raster.  `workingBytes`/`outputBytes`/`cacheBytes` match the render.
  final int decodedBytes;

  /// RGBA8 display raster bytes a render would stage (`display * 4`).
  final int workingBytes;

  /// Tile bytes a render would produce (`output * 4`).
  final int outputBytes;

  /// Cache bytes; always 0 in this revision.
  final int cacheBytes;

  /// See [ImageViewResult.nativeRegion] (always false here).
  bool get nativeRegion => (flags & qwiViewFlagNativeRegion) != 0;

  /// See [ImageViewResult.postCrop] (always true here).
  bool get postCrop => (flags & qwiViewFlagPostCrop) != 0;

  /// See [ImageViewResult.fromCache] (always false here).
  bool get fromCache => (flags & qwiViewFlagFromCache) != 0;

  /// Whether a render of this request would run an orientation transform.
  bool get orientationApplied => (flags & qwiViewFlagOrientationApplied) != 0;

  /// Whether the rational scale changes the display geometry.
  bool get scaled => (flags & qwiViewFlagScaled) != 0;

  @override
  String toString() =>
      'ImageViewCost(display: ${displayWidth}x$displayHeight, '
      'scaled: ${scaledWidth}x$scaledHeight, output: ${outputWidth}x$outputHeight, '
      'flags: $flags)';
}

/// Context budget caps for the M6-2 view API (`QwiBudget`, set through
/// [QuirewiseImageRuntime.setBudget]).
///
/// A zero field restores that category's default/inherited cap; a non-zero
/// field sets the cap.  Values above the context hard ceiling are rejected
/// with [ImageFailure.outOfRange] and detail `budget.<category>` and change
/// nothing.  A view request that would exceed an effective cap is refused
/// before any full-frame decode with [ImageFailure.tooLarge] and detail
/// `budget.<category>`; the view stays usable for a smaller request.
///
/// Categories: `source` (encoded source bytes), `decoded` (full-frame codec
/// raster bytes), `working` (RGBA8 display staging), `output` (tile bytes),
/// `cache` (retained bytes; default 0 = no retention in this revision) and
/// `live_jobs` (scheduling; no asynchronous jobs exist in M6-2, so this is a
/// forward-compatible cap only).
final class ImageBudget {
  const ImageBudget({
    this.maxSourceBytes = 0,
    this.maxDecodedBytes = 0,
    this.maxWorkingBytes = 0,
    this.maxOutputBytes = 0,
    this.maxCacheBytes = 0,
    this.maxLiveJobs = 0,
  });

  /// All zero: the context defaults (the default of `QwiBudget`).
  static const ImageBudget defaults = ImageBudget();

  final int maxSourceBytes;
  final int maxDecodedBytes;
  final int maxWorkingBytes;
  final int maxOutputBytes;
  final int maxCacheBytes;
  final int maxLiveJobs;

  @override
  String toString() =>
      'ImageBudget(source: $maxSourceBytes, decoded: $maxDecodedBytes, '
      'working: $maxWorkingBytes, output: $maxOutputBytes, cache: $maxCacheBytes, '
      'liveJobs: $maxLiveJobs)';
}

/// M7 decode-path record for one request (`QwiViewPath`, returned by
/// `qwi_view_path` through [QuirewiseImageRuntime.viewPath] and
/// `BrowseView.path`).
///
/// This is a planning query only: it reports which path a render would take
/// and its working/output/scan cost without decoding or allocating pixels.
/// [path] is one of `qwiViewPathFullDecode` (1, full decode then crop),
/// `qwiViewPathNativeRegion` (2, random native region) or
/// `qwiViewPathSequentialScan` (3, sequential scan retaining only the target);
/// [fallback] is 0 when that path is available, otherwise a reason code and
/// the render must not silently fall back to a full-frame decode.
final class ImageViewPath {
  const ImageViewPath({
    required this.path,
    required this.fallback,
    required this.nativeRegion,
    required this.workingBytes,
    required this.outputBytes,
    required this.scanRows,
  });

  /// Raw `QwiViewPath.path` value (1 full decode, 2 native region, 3 scan).
  final int path;

  /// 0 when [path] is available; otherwise a native reason code.
  final int fallback;

  /// Raw native-region flag word (0/1) reported for the request.
  final int nativeRegion;

  /// Working bytes the path would need.
  final int workingBytes;

  /// Output tile bytes the path would produce.
  final int outputBytes;

  /// Source rows the path is expected to scan (0 when not a scan path).
  final int scanRows;

  /// True when the reported path is available (no fallback reason).
  bool get available => fallback == 0;

  /// True for a full decode followed by crop/scale.
  bool get fullDecode => path == qwiViewPathFullDecode;

  /// True for a random native-region decode.
  bool get nativeRegionPath => path == qwiViewPathNativeRegion;

  /// True for a sequential scan that retains only the target rows.
  bool get sequentialScan => path == qwiViewPathSequentialScan;

  @override
  String toString() =>
      'ImageViewPath(path: $path, fallback: $fallback, '
      'workingBytes: $workingBytes, outputBytes: $outputBytes, '
      'scanRows: $scanRows)';
}

/// M7 total session memory record (`QwiMemoryUsage`, returned by
/// `qwi_context_memory_usage` through [QuirewiseImageRuntime.memoryUsage] and
/// [QuirewiseBrowseSession.memoryUsage]).
///
/// [totalLive] counts accounted native categories plus in-flight
/// reservations; it never exceeds [budgetBytes].  [reservedLive] is the part
/// admitted but not yet attached to an accounted object.  These are native
/// bytes only; Dart-side copies and process RSS are separate measurements.
final class ImageMemoryUsage {
  const ImageMemoryUsage({
    required this.flags,
    required this.budgetBytes,
    required this.totalLive,
    required this.totalPeak,
    required this.reservedLive,
    required this.reservedPeak,
    required this.sourceLive,
    required this.decodedLive,
    required this.workingLive,
    required this.cacheLive,
    required this.outputLive,
    required this.jobLive,
    required this.sourcePeak,
    required this.decodedPeak,
    required this.workingPeak,
    required this.cachePeak,
    required this.outputPeak,
    required this.jobPeak,
    required this.scratchPeakBytes,
  });

  /// Raw `QWI_MEMORY_USAGE_FLAG_*` bits.  Bit 0 (`1`) means at least one
  /// decode used a codec path whose internal scratch was not observable (the
  /// full-frame fallback); [scratchPeakBytes] is then sentinel `UINT64_MAX`
  /// (`0xffffffffffffffff`) and must not be read as a byte count.
  final int flags;

  /// Effective total session budget in bytes.
  final int budgetBytes;

  /// Currently live native bytes (accounted + reserved).
  final int totalLive;

  /// Peak live native bytes observed since the context was created.
  final int totalPeak;

  /// Admitted but not yet accounted bytes, currently live.
  final int reservedLive;

  /// Peak in-flight reservation bytes.
  final int reservedPeak;

  /// Per-category live bytes: source, decoded, working, cache, output and
  /// job metadata (they sum with [reservedLive] to [totalLive]).
  final int sourceLive;
  final int decodedLive;
  final int workingLive;
  final int cacheLive;
  final int outputLive;
  final int jobLive;

  /// Per-category peak bytes observed since the context was created.
  final int sourcePeak;
  final int decodedPeak;
  final int workingPeak;
  final int cachePeak;
  final int outputPeak;
  final int jobPeak;

  /// Largest codec working set reported by a streaming decode, or the
  /// sentinel `0xffffffffffffffff` when [scratchUnknown] is true.
  final int scratchPeakBytes;

  /// True when some decode used an unobservable full-frame scratch path; the
  /// native total is then not known to be exact (never reported as zero).
  bool get scratchUnknown => (flags & 1) != 0;

  @override
  String toString() =>
      'ImageMemoryUsage(budget: $budgetBytes, live: $totalLive, '
      'peak: $totalPeak, reservedLive: $reservedLive, '
      'reservedPeak: $reservedPeak, scratchUnknown: $scratchUnknown)';
}
