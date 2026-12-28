// Public value types for the M6 read-only browse surface: content probe,
// source facts, frame/page metadata and thumbnails.
//
// Naming note: the package already exports `ImageSource` (the provenance enum
// used by SnapshotDiagnostics).  The opened read-only browse handle is
// therefore called [ImageInput] in Dart; it corresponds to the native opaque
// `QwiSource` (qwi_source_*).  [ImageSourceInfo] is the parse-only facts
// result returned by probe(), ImageInput.info() and read from the static
// per-format table.
//
// All values are plain Dart objects: no native pointer escapes the binding.
import 'dart:typed_data';

import 'constants.dart';
import 'runtime.dart' show Raster;

/// Positional reader for `QuirewiseImageRuntime.openInputReadAt`.
///
/// Called synchronously on the calling isolate with the logical [offset] and
/// a destination buffer to fill; return the number of bytes supplied
/// (`0..destination.length`).  A short read inside the declared total size is
/// reported as a native corrupt/short-read error; short only at end of input is
/// normal EOF.  The reader must stay valid until the returned input is closed.
typedef ImageReadAt = int Function(int offset, Uint8List destination);

/// Content classification of an encoded input, decided without decoding
/// pixels (native `QwiDetect`).
enum ImageDetection {
  /// Not recognised as an image container.
  unknown,

  /// Recognised with a working browse path.
  supported,

  /// Recognised container, but no browse path is available in this build.
  knownUnsupported,

  /// Recognised header/container is invalid (truncated, zero dimension, ...).
  corrupt,
}

/// Broad container/sequence family of a browse source (native `QwiSequenceKind`).
enum ImageSequenceKind {
  /// One image.
  single,

  /// Timed animation frames.
  animation,

  /// Independent pages (for example a multi-page TIFF).
  pages,

  /// Composite plus layers (PSD/PSB).
  layers,

  /// A value this binding does not know (newer library).
  unknown,
}

/// What the default/primary image of a source is (native `QwiDefaultRole`).
enum ImageDefaultRole {
  /// The single image.
  only,

  /// The default image is animation frame 0.
  animationFrame0,

  /// A separate cover outside the animation.
  coverOutsideAnimation,

  /// PSD/PSB composite.
  composite,

  /// First page.
  page0,

  /// A layer (no separate default).
  layer,

  /// A value this binding does not know (newer library).
  unknown,
}

/// Kind of one addressable frame index (native `QwiFrameKind`).
enum ImageFrameKind {
  /// The single still image.
  defaultImage,

  /// Default image outside an animation.
  cover,

  /// One displayed animation frame.
  animation,

  /// One page of a multi-page container.
  page,

  /// One layer.
  layer,

  /// Flattened composite (index 0 of layered files).
  composite,

  /// A value this binding does not know (newer library).
  unknown,
}

/// Alpha semantics of decoded RGBA8 pixels (native `QwiAlphaKind`).
enum ImageAlphaKind {
  /// Opaque: every output alpha is 255.
  none,

  /// Straight (non-premultiplied) alpha.
  straight,

  /// Codec returns associated alpha (documented, not converted).
  associated,

  /// Not reported by the parser.
  unknown,

  /// The source carries transparency but the browse decoder flattens it
  /// (GIF transparency, RGBA TIFF in the baseline engine).  Alpha is not
  /// preserved and [ImageSourceInfo.alphaNotPreserved] is true.
  lost,
}

/// Orientation policy for browse (display-oriented) requests
/// (native `QwiOrientationPolicy`).
enum ImageOrientationPolicy {
  /// Stored pixels: never apply EXIF orientation.
  stored,

  /// Display pixels: apply orientation once unless the decoder already
  /// returned upright pixels.
  apply,

  /// A value this binding does not know (newer library).
  unknown,
}

/// Colour policy.  ABI browse revision 1 supports only codec sample values
/// expanded to RGBA8: no ICC profile, gamma or other colour management.
enum ImageColourPolicy {
  /// Decoded codec samples expanded to RGBA8 (no colour management).
  codecRgba8,

  /// A value this binding does not know (newer library).
  unknown,
}

/// Thumbnail interpolation (native `QwiThumbnailInterpolation`).
enum ImageThumbnailInterpolation {
  /// Nearest-neighbour centre sampling.
  nearest,

  /// A value this binding does not know (newer library).
  unknown,
}

/// Which path actually produced a thumbnail (native `QwiThumbSource`).
enum ImageThumbnailSource {
  /// Full frame decoded, then sampled.
  fullDecodeSampled,

  /// Codec reduced-scale decode plus sampling.
  reducedDecode,

  /// Embedded thumbnail item decoded.
  embedded,

  /// A value this binding does not know (newer library).
  unknown,
}

/// Parse-only facts about one input (native `QwiSourceInfo`).
///
/// `detect` is meaningful for [QuirewiseImageRuntime.probe] results; for an
/// opened [ImageInput] it is normally `supported`.  All limitations are
/// explicit: a flattened alpha (GIF, RGBA TIFF) sets
/// [alphaNotPreserved] / [ImageAlphaKind.lost] and is never hidden.
final class ImageSourceInfo {
  const ImageSourceInfo({
    required this.detect,
    required this.sequenceKind,
    required this.defaultRole,
    required this.alpha,
    required this.colourPolicy,
    required this.storedWidth,
    required this.storedHeight,
    required this.displayWidth,
    required this.displayHeight,
    required this.orientation,
    required this.bitDepth,
    required this.channels,
    required this.frameCount,
    required this.animationFrameCount,
    required this.pageCount,
    required this.layerCount,
    required this.hasCover,
    required this.hasEmbeddedThumbnail,
    required this.flags,
    required this.operations,
    required this.limitations,
    required this.totalBytes,
    required this.contentTag,
    required this.requestedBytes,
    required this.readBytes,
    required this.format,
  });

  /// Content classification (native [QwiDetect]).
  final ImageDetection detect;

  /// Container/sequence family.
  final ImageSequenceKind sequenceKind;

  /// What the default/primary image is.
  final ImageDefaultRole defaultRole;

  /// Alpha semantics of decoded RGBA8 pixels.
  final ImageAlphaKind alpha;

  /// Colour policy (only codec RGBA8 in this ABI revision).
  final ImageColourPolicy colourPolicy;

  /// Width in pixels before orientation (stored coordinates).
  final int storedWidth;

  /// Height in pixels before orientation (stored coordinates).
  final int storedHeight;

  /// Width in pixels after orientation (display coordinates).
  final int displayWidth;

  /// Height in pixels after orientation (display coordinates).
  final int displayHeight;

  /// Raw EXIF/TIFF orientation tag: 0 absent/unknown, 1..8.
  final int orientation;

  /// Source sample precision in bits; 0 unknown.
  final int bitDepth;

  /// Source channel count; 0 unknown.
  final int channels;

  /// Number of addressable frame indexes (`0 .. frameCount-1`).  This
  /// includes a separate cover/default image where one exists.
  final int frameCount;

  /// Real animation frames only.  A cover outside the animation is excluded.
  final int animationFrameCount;

  /// Independent pages (for example a multi-page TIFF).
  final int pageCount;

  /// Layers, excluding the composite.
  final int layerCount;

  /// True when a separate cover/default image exists outside the animation.
  final bool hasCover;

  /// True when the format carries an embedded thumbnail.
  final bool hasEmbeddedThumbnail;

  /// Raw `QWI_SOURCE_FLAG_*` bits.
  final int flags;

  /// Raw `QWI_OP_*` bits: what this source/format can do.
  final int operations;

  /// Raw `QWI_LIMIT_*` bits: facts that limit exactness.
  final int limitations;

  /// Logical encoded input size in bytes.
  final int totalBytes;

  /// Content tag of all input bytes; 0 unless [contentTagKnown].
  final int contentTag;

  /// Handle-local bytes requested from the input.
  final int requestedBytes;

  /// Handle-local bytes supplied by the input.
  final int readBytes;

  /// Canonical format id ("png", "jpg", "gif", "webp", "tiff", ...), or ""
  /// when the content is not recognised.
  final String format;

  /// True when decoded pixels carry transparency that is preserved (straight
  /// or associated alpha).
  bool get hasAlpha =>
      alpha == ImageAlphaKind.straight || alpha == ImageAlphaKind.associated;

  /// True when the source is an animation.
  bool get isAnimated => (flags & qwiSourceFlagAnimated) != 0;

  /// True when the source has multiple independent pages.
  bool get isMultiPage => (flags & qwiSourceFlagMultiPage) != 0;

  /// True when the source is layered (PSD/PSB).
  bool get isLayered => (flags & qwiSourceFlagLayered) != 0;

  /// True when the decoded pixels are already upright.
  bool get orientationApplied => (flags & qwiSourceFlagOrientationApplied) != 0;

  /// True when browse applies the raw orientation tag.
  bool get orientationWillApply =>
      (flags & qwiSourceFlagOrientationWillApply) != 0;

  /// True when [contentTag] is computed from all input bytes.
  bool get contentTagKnown => (flags & qwiSourceFlagContentTagKnown) != 0;

  /// True for a positional-reader (qwi_source_open_readat) source.
  bool get readerBacked => (flags & qwiSourceFlagReaderBacked) != 0;

  /// True when the caller's bytes were borrowed (not copied).
  bool get borrowedBytes => (flags & qwiSourceFlagBorrowedBytes) != 0;

  /// Whole still/default image decode is available.
  bool get canDecodeFull => (operations & qwiOpDecodeFull) != 0;

  /// Frame/page/layer index decode is available.
  bool get canDecodeFrame => (operations & qwiOpDecodeFrame) != 0;

  /// Delay/loop timing information is available.
  bool get canTiming => (operations & qwiOpTiming) != 0;

  /// Thumbnail generation is available.
  bool get canThumbnail => (operations & qwiOpThumbnail) != 0;

  /// EXIF orientation transform is available.
  bool get canOrientation => (operations & qwiOpOrientation) != 0;

  /// Codec reduced-scale decode is available.
  bool get canReducedScale => (operations & qwiOpReducedScale) != 0;

  /// An embedded thumbnail item exists.
  bool get canEmbeddedThumbnail => (operations & qwiOpEmbeddedThumb) != 0;

  /// A native region decoder is available (never set in M6-1).
  bool get canRegionNative => (operations & qwiOpRegionNative) != 0;

  /// The decoder flattens source transparency (GIF, RGBA TIFF baseline).
  bool get alphaNotPreserved => (limitations & qwiLimitAlphaNotPreserved) != 0;

  /// No ICC/gamma/colour management was applied.
  bool get colourUnmanaged => (limitations & qwiLimitColourUnmanaged) != 0;

  /// Source precision greater than 8 was normalised to 8 bits.
  bool get bitDepthReduced => (limitations & qwiLimitBitDepthReduced) != 0;

  @override
  String toString() =>
      'ImageSourceInfo(format: "$format", '
      'detect: ${detect.name}, sequence: ${sequenceKind.name}, '
      '${storedWidth}x$storedHeight stored, ${displayWidth}x$displayHeight display, '
      'orientation: ${orientation.toRadixString(10)}, alpha: ${alpha.name}, '
      'frames: $frameCount (animation $animationFrameCount, pages $pageCount, '
      'layers $layerCount), cover: $hasCover, limitations: $limitations)';
}

/// Per-index sequence facts available without decoding pixels (native
/// `QwiFrameInfo`).  [width]/[height] are the natural raster size of this
/// frame/page/layer; [displayWidth]/[displayHeight] are the composed canvas
/// dimensions; [x]/[y] are the raster offset on the logical canvas.
final class ImageFrameInfo {
  const ImageFrameInfo({
    required this.index,
    required this.kind,
    required this.x,
    required this.y,
    required this.width,
    required this.height,
    required this.displayWidth,
    required this.displayHeight,
    required this.delayMs,
    required this.loops,
    required this.hasLoop,
  });

  /// Frame index echoed by the library.
  final int index;

  /// What this index is: default, cover, animation frame, page, layer or
  /// composite.
  final ImageFrameKind kind;

  /// Bounding rectangle offset on the logical canvas.
  final int x;
  final int y;

  /// Natural raster size of this frame/page/layer.
  final int width;
  final int height;

  /// Composed canvas dimensions.
  final int displayWidth;
  final int displayHeight;

  /// Animation delay in milliseconds; 0 when not an animation frame.
  final int delayMs;

  /// Loop count; when [hasLoop] and `loops == 0` the loop is infinite.
  final int loops;

  /// False when the source has no loop metadata or is not animated.
  final bool hasLoop;

  /// True for a displayed animation frame.
  bool get isAnimationFrame => kind == ImageFrameKind.animation;

  /// True for a page of a multi-page container.
  bool get isPage => kind == ImageFrameKind.page;

  /// True when this index is an animation frame that has timing information.
  bool get hasTiming => hasLoop || delayMs != 0;

  @override
  String toString() =>
      'ImageFrameInfo(index: $index, kind: ${kind.name}, '
      '($x,$y) ${width}x$height on ${displayWidth}x$displayHeight, '
      'delayMs: $delayMs, loops: $loops, hasLoop: $hasLoop)';
}

/// One thumbnail: the Dart-owned RGBA8 pixels plus the facts reported by the
/// native call (native `QwiThumbnailInfo`).
final class ImageThumbnail {
  const ImageThumbnail({
    required this.raster,
    required this.frame,
    required this.source,
    required this.orientationApplied,
    required this.interpolation,
    required this.colourPolicy,
    required this.limitations,
    required this.decodedBytes,
    required this.outputBytes,
  });

  /// Straight RGBA8, tight, top-down pixels (a Dart-owned copy).
  final Raster raster;

  /// Frame index used.
  final int frame;

  /// Which path actually produced the pixels.
  final ImageThumbnailSource source;

  /// True when the EXIF orientation was applied to the output.
  final bool orientationApplied;

  /// Interpolation that was used.
  final ImageThumbnailInterpolation interpolation;

  /// Colour policy that was used.
  final ImageColourPolicy colourPolicy;

  /// Raw `QWI_LIMIT_*` facts that apply to this output (for example
  /// [alphaNotPreserved] for a flattened GIF/RGBA TIFF source).
  final int limitations;

  /// Codec raster bytes produced for this thumbnail.
  final int decodedBytes;

  /// `width * height * 4`.
  final int outputBytes;

  /// Output width in pixels.
  int get width => raster.width;

  /// Output height in pixels.
  int get height => raster.height;

  /// RGBA8 pixels (the same object as `raster.rgba`).
  Uint8List get rgba => raster.rgba;

  /// The source alpha was flattened by the decoder.
  bool get alphaNotPreserved => (limitations & qwiLimitAlphaNotPreserved) != 0;

  /// No colour management was applied.
  bool get colourUnmanaged => (limitations & qwiLimitColourUnmanaged) != 0;

  /// Source precision greater than 8 was normalised to 8 bits.
  bool get bitDepthReduced => (limitations & qwiLimitBitDepthReduced) != 0;

  @override
  String toString() =>
      'ImageThumbnail(${raster.width}x${raster.height}, '
      'frame: $frame, source: ${source.name}, '
      'orientationApplied: $orientationApplied, limitations: $limitations)';
}

/// Static per-format capability record (native `QwiFormatCaps`), returned by
/// [QuirewiseImageRuntime.formatCapabilities].  Per-input facts (dimensions,
/// sequence, alpha limitation) are in [ImageSourceInfo].
final class ImageFormatCapabilities {
  const ImageFormatCapabilities({
    required this.format,
    required this.flags,
    required this.operations,
    required this.limitations,
    required this.colourPolicy,
  });

  /// Canonical format id echoed by the library.
  final String format;

  /// Raw `QWI_SOURCE_FLAG_*` bits this format family may carry.
  final int flags;

  /// Raw `QWI_OP_*` bits verified for this format in this build.
  final int operations;

  /// Raw `QWI_LIMIT_*` bits that may apply to inputs of this format.
  final int limitations;

  /// Colour policy for this format family.
  final ImageColourPolicy colourPolicy;

  /// True when the format family can be animated.
  bool get supportsAnimation => (flags & qwiSourceFlagAnimated) != 0;

  /// True when the format family supports multiple pages.
  bool get supportsPages => (flags & qwiSourceFlagMultiPage) != 0;

  /// Whole image decode is verified for this format.
  bool get canDecodeFull => (operations & qwiOpDecodeFull) != 0;

  /// Frame/page/layer index decode is verified.
  bool get canDecodeFrame => (operations & qwiOpDecodeFrame) != 0;

  /// Timing (delay/loop) information is verified.
  bool get canTiming => (operations & qwiOpTiming) != 0;

  /// Thumbnail generation is verified.
  bool get canThumbnail => (operations & qwiOpThumbnail) != 0;

  /// Orientation application is verified.
  bool get canOrientation => (operations & qwiOpOrientation) != 0;

  /// Alpha may be flattened by this format family's decoder.
  bool get alphaMayBeLost => (limitations & qwiLimitAlphaNotPreserved) != 0;

  @override
  String toString() =>
      'ImageFormatCapabilities(format: "$format", '
      'operations: $operations, limitations: $limitations)';
}

/// Handle-local positional-reader counters (`QwiReaderStats`, M7, reported by
/// `qwi_source_reader_stats` through `ImageInput.readerStats` and
/// `BrowseInput.readerStats`).
///
/// [calls] counts reader invocations, [requestedBytes] what the library asked
/// for and [bytes] what was supplied; [maxRequest] is the largest single
/// request and [minOffset]/[maxEnd] bound every read (with [minOffset] -1
/// when no read happened).  The counters include the open-time header /
/// directory reads and can be reset by passing `reset: true`.
///
/// A file opened through [QuirewiseBrowseSession.openInputFile] or
/// [QuirewiseImageRuntime.openInputPath] is read by the native library; a
/// byte-backed source has no positional reader and reports zero calls.
final class ImageReaderStats {
  const ImageReaderStats({
    required this.calls,
    required this.requestedBytes,
    required this.bytes,
    required this.maxRequest,
    required this.minOffset,
    required this.maxEnd,
    required this.shortReads,
  });

  /// Number of positional reader invocations.
  final int calls;

  /// Bytes the library requested from the input.
  final int requestedBytes;

  /// Bytes the input supplied.
  final int bytes;

  /// Largest single request in bytes.
  final int maxRequest;

  /// Lowest requested offset, or -1 when [calls] is 0.
  final int minOffset;

  /// Highest `offset + supplied` reached, or 0 when [calls] is 0.
  final int maxEnd;

  /// Reads that supplied fewer bytes than requested.
  final int shortReads;

  /// True when no reader call was made.
  bool get empty => calls == 0;

  @override
  String toString() =>
      'ImageReaderStats(calls: $calls, requestedBytes: $requestedBytes, '
      'bytes: $bytes, maxRequest: $maxRequest, range: $minOffset..$maxEnd, '
      'shortReads: $shortReads)';
}
