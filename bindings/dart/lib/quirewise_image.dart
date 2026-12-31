/// Dart FFI binding and value API for the Quirewise Image SDK (native ABI 1,
/// package 0.5.0 / M7 streaming).
///
/// Load a native library from an explicit path with
/// [QuirewiseImageRuntime.load] (for example
/// `QuirewiseImageRuntime.load(libraryPath: '/path/to/libquirewise_image_sdk.so')`).
/// The loader validates the library identity, ABI major and every public
/// structure size/alignment through `qwi_abi_check` before any use; it never
/// falls back to environment variables, search paths or another library.
///
/// The public value API follows
/// the public Dart contract:
/// [QuirewiseImage], [ImageProject], [ImageSnapshot], [IrEncoding],
/// [ImageOutput], [ImageOperation], [Instance], [Raster] and
/// [ImageSdkException].  [ImageFailure] is a strict superset of the proposal's
/// enum: the first eleven values have identical names and order, and four
/// additional values (`invalidArgument`, `memory`, `state`, `notFound`) name
/// native C statuses the proposal did not list.  [ImageInstance] and
/// [ImageSnapshot.instanceDetails] add the native paint `order` without
/// changing the public Dart contract records.
///
/// M2 scope: straight RGBA8 in memory, static 8-bit PNG open, QWIR text/QWB
/// binary project open/save, immutable snapshots, duplicate, grayscale, undo,
/// render and lossless PNG encode.
///
/// M3 additions (ABI major still 1):
///  * JPEG import via [QuirewiseImage.openBytes] (opaque RGB/grey expanded to
///    straight RGBA8, A=255; EXIF orientation never applied; metadata
///    discarded) and opaque-only JPEG export via [ImageSnapshot.encode] with
///    [ImageOutput.jpeg] (non-opaque pixels fail with
///    [ImageFailure.fidelityLoss]; never dropped/flattened/premultiplied);
///  * whole-canvas transforms [ImageProject.crop], [ImageProject.rotate]
///    (right-angle clockwise) and [ImageProject.scale] (rational,
///    nearest-neighbour), all atomic and undoable;
///  * loss/metadata/orientation/opacity diagnostics:
///    [ImageSnapshot.diagnostics] returns [SnapshotDiagnostics];
///    [QuirewiseImageRuntime.encodeDiagnostics] returns [EncodeDiagnostics].
///
/// M6-1 browse additions (same ABI major 1, appended `qwi_browse.h`):
///  * [QuirewiseImageRuntime.probe] classifies encoded content without
///    decoding pixels and returns [ImageSourceInfo] parse-only facts;
///  * [QuirewiseImageRuntime.openInput] / `openInputReadAt` open a read-only
///    [ImageInput] with `info()`, `frameInfo(index)`, `thumbnail(...)` and
///    `shareTo(runtime)`;
///  * [ImageThumbnail] carries a Dart-owned RGBA8 thumbnail plus truthful
///    source/orientation/limitation flags; [ImageFormatCapabilities] is the
///    static per-format record.
/// The browse symbols are resolved lazily: an older library still loads and
/// only browse calls fail (`capability.missing`). See docs/DART_INTEGRATION.md.
///
/// M6-2 view additions (same ABI major 1, same `qwi_browse.h`):
///  * [ImageInput.createView] returns an [ImageView] with
///    `estimate(ImageViewRequest)` / `render(ImageViewRequest)` — a viewport or
///    tile at a positive rational scale, a signed Q32.32 origin in scaled
///    display pixels and a frame/page index; the result is a Dart-owned RGBA8
///    raster plus flags and byte counters, [ImageViewCost] the same geometry and
///    bytes without allocating;
///  * [QuirewiseImageRuntime.setBudget] applies [ImageBudget] caps that are
///    checked before any full-frame decode (refusal: tooLarge / budget.*).
/// Every render reports POST_CROP only: there is no native region decoder and
/// no cache yet. The view/budget symbols are resolved lazily like browse.
///
/// M6-4 timeline additions (same ABI major 1, same `qwi_browse.h`):
/// [ImageInput.timeline] returns an [ImageTimeline] over an animated
/// APNG/GIF/WebP source: [ImageTimeline.info] (animation frame count, delays,
/// total loop duration, loops/hasLoop), [ImageTimeline.frame] and
/// [ImageTimeline.seekIndex] (animation index → frame start), and
/// [ImageTimeline.positionAt] (absolute milliseconds → animation frame,
/// iteration, local ms).  The host owns the clock; [ImagePlayback] is a small
/// deterministic helper.  Render a timeline frame through a view with
/// `ImageTimelineFrame.viewFrameIndex` (animation index + 1 for a separate
/// APNG cover, otherwise equal).  Static/TIFF sources throw
/// `unsupported` / `timeline.not_animated`.
///
/// Still outside ABI 1: animation editing, colour management, blending/interpolation
/// filters and redo. Dart previews run on the calling isolate. Concurrent
/// cancellation of a running read is available in native C only.
library;

export 'src/browse.dart';
export 'src/async.dart';
export 'src/contract_check.dart' show verifySharedImage;
export 'src/jobs.dart';
export 'src/timeline.dart';
export 'src/view.dart';
export 'src/precision.dart';
export 'src/owned.dart';
export 'src/errors.dart'
    show
        ImageFailure,
        ImageSdkError,
        ImageSdkException,
        QuirewiseIncompatibleLibraryException,
        QuirewiseLibraryLoadException;
export 'src/limits.dart' show QuirewiseImageLimits;
export 'src/constants.dart'
    show
        qwiRotateSampleNearest,
        qwiRotateSampleBilinear,
        qwiRotateSampleArea;
export 'src/runtime.dart'
    show
        EncodeDiagnostics,
        ImageCache,
        ImageExecutor,
        ImageInput,
        ImageInstance,
        ImageJob,
        ImageView,
        ImageOperation,
        ImageOutput,
        ImagePlayback,
        ImagePreview,
        ImageProject,
        ImageSnapshot,
        ImageSource,
        ImageTimeline,
        Instance,
        IrEncoding,
        QuirewiseImage,
        QuirewiseImageRuntime,
        Raster,
        SnapshotDiagnostics;
