/// Dart FFI binding and value API for the Quirewise Image SDK (native ABI 1,
/// package 0.2.0 / M3 slice).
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
/// Still outside ABI 1: animation editing, colour management, blending/interpolation
/// filters and redo. Dart previews run on the calling isolate. Concurrent
/// cancellation of a running read is available in native C only.
library;

export 'src/contract_check.dart' show verifySharedImage;
export 'src/errors.dart'
    show
        ImageFailure,
        ImageSdkError,
        ImageSdkException,
        QuirewiseIncompatibleLibraryException,
        QuirewiseLibraryLoadException;
export 'src/limits.dart' show QuirewiseImageLimits;
export 'src/runtime.dart'
    show
        EncodeDiagnostics,
        ImageInstance,
        ImageOperation,
        ImageOutput,
        ImagePreview,
        ImageProject,
        ImageSnapshot,
        ImageSource,
        Instance,
        IrEncoding,
        QuirewiseImage,
        QuirewiseImageRuntime,
        Raster,
        SnapshotDiagnostics;
