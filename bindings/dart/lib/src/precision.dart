// Additive precision/metadata/APNG bindings over qwi_precision.h (ABI 1
// additive surface).  These functions are resolved from the same explicit
// shared library path the runtime already validated; the runtime owns the
// native context and must stay open for the duration of a call.
import 'dart:ffi';
import 'dart:typed_data';

import 'package:ffi/ffi.dart';

import 'ffi_bindings.dart';
import 'runtime.dart';

/// Failure returned by a precision/metadata/APNG entry point.
final class ImagePrecisionException implements Exception {
  ImagePrecisionException(this.status, this.operation, this.message, this.detail);
  final int status;
  final String operation;
  final String message;
  final String detail;
  @override
  String toString() =>
      'ImagePrecisionException($status, $operation): $message${detail.isEmpty ? '' : ' [$detail]'}';
}

enum ImagePixels16Format {
  gray16(1),
  grayAlpha32(2),
  rgb48(3),
  rgba64(4);

  const ImagePixels16Format(this.value);
  final int value;

  int get channels => switch (this) {
        gray16 => 1,
        grayAlpha32 => 2,
        rgb48 => 3,
        rgba64 => 4,
      };

  static ImagePixels16Format fromValue(int value) {
    for (final ImagePixels16Format f in ImagePixels16Format.values) {
      if (f.value == value) return f;
    }
    throw ArgumentError.value(value, 'format', 'unknown 16-bit pixel format');
  }
}

/// Native 16-bit raster (host-endian uint16 samples, tight rows).
final class ImagePixels16 {
  ImagePixels16({
    required this.width,
    required this.height,
    required this.format,
    required Uint16List samples,
  })  : samples = samples,
        assert(samples.length == width * height * format.channels);

  final int width;
  final int height;
  final ImagePixels16Format format;
  final Uint16List samples;

  int get stride => width * format.channels;
  int get count => samples.length;
}

/// Explicit down-conversion report for the legacy 8-bit decode.
final class ImageDecodeLoss {
  ImageDecodeLoss({
    required this.sourceWidth,
    required this.sourceHeight,
    required this.sourceBitDepth,
    required this.sourceColorType,
    required this.downconverted16To8,
    required this.metadataNotExposed,
  });

  final int sourceWidth;
  final int sourceHeight;
  final int sourceBitDepth;
  final int sourceColorType;
  final bool downconverted16To8;
  final bool metadataNotExposed;
}

final class ImageDecoded8 {
  ImageDecoded8(this.rgba, this.loss);
  final Uint8List rgba;
  final ImageDecodeLoss loss;
}

final class ImagePixels16EditInfo {
  ImagePixels16EditInfo({
    required this.width,
    required this.height,
    required this.format,
    required this.snapshotCount,
    required this.currentId,
    required this.canUndo,
    required this.hasOriginal,
  });

  final int width;
  final int height;
  final ImagePixels16Format format;
  final int snapshotCount;
  final int currentId;
  final bool canUndo;
  final bool hasOriginal;
}

/// Lossless 16-bit edit session (rotate/crop/undo, retained original PNG).
final class ImagePixels16Edit {
  ImagePixels16Edit._(this._lib, this._ptr);
  final _PrecisionLib _lib;
  Pointer<Void> _ptr;
  bool _released = false;

  void _check() {
    if (_released || _ptr == nullptr) {
      throw StateError('ImagePixels16Edit has been released');
    }
  }

  void rotate(int quarterTurns) {
    _check();
    _lib.check(_lib.editRotate(_ptr, quarterTurns), 'qwi_pixels16_edit_rotate');
  }

  void crop(int x, int y, int width, int height) {
    _check();
    _lib.check(_lib.editCrop(_ptr, x, y, width, height), 'qwi_pixels16_edit_crop');
  }

  void undo() {
    _check();
    _lib.check(_lib.editUndo(_ptr), 'qwi_pixels16_edit_undo');
  }

  ImagePixels16EditInfo get info {
    _check();
    final Pointer<_QwiPixels16EditInfo> out = calloc<_QwiPixels16EditInfo>();
    try {
      _lib.check(_lib.editInfo(_ptr, out), 'qwi_pixels16_edit_info');
      return ImagePixels16EditInfo(
        width: out.ref.width,
        height: out.ref.height,
        format: ImagePixels16Format.fromValue(out.ref.format),
        snapshotCount: out.ref.snapshotCount,
        currentId: out.ref.currentId,
        canUndo: out.ref.canUndo != 0,
        hasOriginal: out.ref.hasOriginal != 0,
      );
    } finally {
      calloc.free(out);
    }
  }

  Uint8List originalPng() {
    _check();
    final Pointer<Pointer<Void>> out = calloc<Pointer<Void>>();
    try {
      _lib.check(_lib.editOriginalPng(_ptr, out), 'qwi_pixels16_edit_original_png');
      return _lib.takeBuffer(out.value, 'qwi_pixels16_edit_original_png');
    } finally {
      calloc.free(out);
    }
  }

  Uint8List encodePng() {
    _check();
    final Pointer<Pointer<Void>> out = calloc<Pointer<Void>>();
    try {
      _lib.check(_lib.editEncode(_ptr, out), 'qwi_pixels16_edit_encode');
      return _lib.takeBuffer(out.value, 'qwi_pixels16_edit_encode');
    } finally {
      calloc.free(out);
    }
  }

  void release() {
    if (!_released && _ptr != nullptr) {
      _lib.editRelease(_ptr);
      _released = true;
      _ptr = nullptr;
    }
  }
}

final class ImageMetadataInfo {
  ImageMetadataInfo({
    required this.width,
    required this.height,
    required this.presentMask,
    required this.bitDepth,
    required this.colorType,
    required this.hasGama,
    required this.hasChrm,
    required this.hasSrgb,
    required this.hasCicp,
    required this.hasSbit,
    required this.hasIccp,
    required this.hasMdcv,
    required this.hasClli,
    required this.gama,
    required this.iccpProfileSize,
    required this.iccpName,
  });

  final int width;
  final int height;
  final int presentMask;
  final int bitDepth;
  final int colorType;
  final bool hasGama;
  final bool hasChrm;
  final bool hasSrgb;
  final bool hasCicp;
  final bool hasSbit;
  final bool hasIccp;
  final bool hasMdcv;
  final bool hasClli;
  final int gama;
  final int iccpProfileSize;
  final String iccpName;
}

/// PNG metadata/colour chunk kind bits (QwiMetadataKind values).
abstract final class QwiMetadataKind {
  static const int chrm = 1;
  static const int gama = 2;
  static const int iccp = 3;
  static const int sbit = 4;
  static const int srgb = 5;
  static const int cicp = 6;
  static const int mdcv = 7;
  static const int clli = 8;
  static const int bkgd = 9;
  static const int hist = 10;
  static const int phys = 11;
  static const int splt = 12;
  static const int text = 13;
  static const int ztxt = 14;
  static const int itxt = 15;
  static const int exif = 16;
  static const int time = 17;

  static int bit(int kind) => 1 << kind;
}

/// Open PNG metadata handle (validation, removal, chunk-preserving embed).
final class ImageMetadataHandle {
  ImageMetadataHandle._(this._lib, this._context, this._ptr);
  final _PrecisionLib _lib;
  final Pointer<QwiContext> _context;
  Pointer<Void> _ptr;
  bool _released = false;

  void _check() {
    if (_released || _ptr == nullptr) {
      throw StateError('ImageMetadataHandle has been released');
    }
  }

  ImageMetadataInfo get info {
    _check();
    final Pointer<_QwiMetadataInfo> out = calloc<_QwiMetadataInfo>();
    try {
      _lib.check(_lib.metadataInfo(_ptr, out), 'qwi_metadata_info');
      final List<int> nameBytes = <int>[];
      for (int i = 0; i < 80; ++i) {
        final int c = out.ref.iccpName[i];
        if (c == 0) break;
        nameBytes.add(c);
      }
      final String name = String.fromCharCodes(nameBytes);
      return ImageMetadataInfo(
        width: out.ref.width,
        height: out.ref.height,
        presentMask: out.ref.presentMask,
        bitDepth: out.ref.bitDepth,
        colorType: out.ref.colorType,
        hasGama: out.ref.hasGama != 0,
        hasChrm: out.ref.hasChrm != 0,
        hasSrgb: out.ref.hasSrgb != 0,
        hasCicp: out.ref.hasCicp != 0,
        hasSbit: out.ref.hasSbit != 0,
        hasIccp: out.ref.hasIccp != 0,
        hasMdcv: out.ref.hasMdcv != 0,
        hasClli: out.ref.hasClli != 0,
        gama: out.ref.gama,
        iccpProfileSize: out.ref.iccpProfileSize,
        iccpName: name,
      );
    } finally {
      calloc.free(out);
    }
  }

  /// Inflated ICC profile bytes (throws ImagePrecisionException when the
  /// input carries no iCCP chunk).
  Uint8List iccProfile() {
    _check();
    final Pointer<Pointer<Void>> out = calloc<Pointer<Void>>();
    try {
      _lib.check(_lib.metadataIccProfile(_ptr, out), 'qwi_metadata_icc_profile');
      return _lib.takeBuffer(out.value, 'qwi_metadata_icc_profile');
    } finally {
      calloc.free(out);
    }
  }

  /// Removes the chunk kinds in both [removeMask] and [allowLossMask].
  /// Returns the kinds actually removed.
  int remove({required int removeMask, required int allowLossMask}) {
    _check();
    final Pointer<Uint32> removed = calloc<Uint32>();
    try {
      _lib.check(_lib.metadataRemove(_ptr, removeMask, allowLossMask, removed),
          'qwi_metadata_remove');
      return removed.value;
    } finally {
      calloc.free(removed);
    }
  }

  /// Embeds retained chunks into a metadata-free PNG of the same colour type
  /// and bit depth; pixels are copied unchanged.
  Uint8List embed(Uint8List png, {bool unsafeChunks = false}) {
    _check();
    final Pointer<Uint8> data = _lib.allocBytes(png);
    final Pointer<Pointer<Void>> out = calloc<Pointer<Void>>();
    try {
      final int flags = unsafeChunks ? 0x1 : 0;
      _lib.check(
          _lib.metadataEmbed(_context, data, png.length, _ptr, flags, out),
          'qwi_metadata_embed');
      return _lib.takeBuffer(out.value, 'qwi_metadata_embed');
    } finally {
      malloc.free(data);
      calloc.free(out);
    }
  }

  void release() {
    if (!_released && _ptr != nullptr) {
      _lib.metadataRelease(_ptr);
      _released = true;
      _ptr = nullptr;
    }
  }
}

final class ImageApngFrame {
  ImageApngFrame({
    required this.width,
    required this.height,
    this.xOffset = 0,
    this.yOffset = 0,
    this.delayNum = 1,
    this.delayDen = 10,
    this.disposeOp = 0,
    this.blendOp = 0,
    required this.samples,
  });

  final int width;
  final int height;
  final int xOffset;
  final int yOffset;
  final int delayNum;
  final int delayDen;
  final int disposeOp;
  final int blendOp;

  /// Tight row-major bytes: bytes per sample for bit depth 8, host-endian
  /// little-endian uint16 pairs for bit depth 16.
  final Uint8List samples;
}

final class ImageApngSpec {
  ImageApngSpec({
    required this.width,
    required this.height,
    required this.colorType,
    required this.bitDepth,
    this.loopCount = 0,
    this.defaultImageInAnimation = 1,
    this.hasTransparency = false,
    this.defaultSamples,
    required this.frames,
    this.maxFdatPayload = 0,
    this.transparentGray = 0,
    List<int>? transparentRgb,
  }) : transparentRgb = transparentRgb ?? <int>[0, 0, 0];

  final int width;
  final int height;
  final int loopCount;
  final int colorType;
  final int bitDepth;
  final int defaultImageInAnimation;
  final bool hasTransparency;
  final Uint8List? defaultSamples;
  final List<ImageApngFrame> frames;
  final int maxFdatPayload;
  final int transparentGray;
  final List<int> transparentRgb;
}

/// Entry points for the additive precision/metadata/APNG C API.
abstract final class QuirewisePrecision {
  static int probePixels16(QuirewiseImageRuntime runtime, Uint8List data) {
    final _PrecisionLib lib = _PrecisionLib.of(runtime);
    final Pointer<Uint8> ptr = lib.allocBytes(data);
    try {
      return lib.probe(ptr, data.length);
    } finally {
      malloc.free(ptr);
    }
  }

  static ImagePixels16 decodePixels16(QuirewiseImageRuntime runtime, Uint8List png) {
    final _PrecisionLib lib = _PrecisionLib.of(runtime);
    final Pointer<Uint8> data = lib.allocBytes(png);
    final Pointer<_QwiPixels16> out = calloc<_QwiPixels16>();
    try {
      lib.check(lib.pixels16Decode(runtime.nativeBindings.precisionContext!, data, png.length, out), 'qwi_pixels16_decode');
      final int count = out.ref.count;
      final Uint16List samples = Uint16List.fromList(
          out.ref.samples.asTypedList(count).toList(growable: false));
      return ImagePixels16(
        width: out.ref.width,
        height: out.ref.height,
        format: ImagePixels16Format.fromValue(out.ref.format),
        samples: samples,
      );
    } finally {
      lib.pixels16Release(out);
      calloc.free(out);
      malloc.free(data);
    }
  }

  static Uint8List encodePixels16(QuirewiseImageRuntime runtime, ImagePixels16 pixels) {
    final _PrecisionLib lib = _PrecisionLib.of(runtime);
    final Pointer<_QwiPixels16> img = calloc<_QwiPixels16>();
    Pointer<Uint16> buf = nullptr;
    final Pointer<Pointer<Void>> out = calloc<Pointer<Void>>();
    try {
      buf = calloc<Uint16>(pixels.samples.length);
      buf.asTypedList(pixels.samples.length).setAll(0, pixels.samples);
      img.ref
        ..samples = buf
        ..count = pixels.count
        ..stride = pixels.stride
        ..width = pixels.width
        ..height = pixels.height
        ..format = pixels.format.value;
      lib.check(lib.pixels16Encode(runtime.nativeBindings.precisionContext!, img, out), 'qwi_pixels16_encode');
      return lib.takeBuffer(out.value, 'qwi_pixels16_encode');
    } finally {
      calloc.free(out);
      if (buf != nullptr) calloc.free(buf);
      calloc.free(img);
    }
  }

  static ImagePixels16Edit createPixels16Edit(QuirewiseImageRuntime runtime, Uint8List png) {
    final _PrecisionLib lib = _PrecisionLib.of(runtime);
    final Pointer<Uint8> data = lib.allocBytes(png);
    final Pointer<Pointer<Void>> out = calloc<Pointer<Void>>();
    try {
      lib.check(lib.editCreate(runtime.nativeBindings.precisionContext!, data, png.length, out), 'qwi_pixels16_edit_create');
      return ImagePixels16Edit._(lib, out.value);
    } finally {
      calloc.free(out);
      malloc.free(data);
    }
  }

  static ImageDecoded8 decodeLoss(QuirewiseImageRuntime runtime, Uint8List bytes) {
    final _PrecisionLib lib = _PrecisionLib.of(runtime);
    final Pointer<Uint8> data = lib.allocBytes(bytes);
    final Pointer<_QwiDecodeLoss> loss = calloc<_QwiDecodeLoss>();
    final Pointer<Pointer<Void>> out = calloc<Pointer<Void>>();
    try {
      lib.check(lib.decodeLoss(runtime.nativeBindings.precisionContext!, data, bytes.length, out, loss), 'qwi_decode_loss');
      return ImageDecoded8(
        lib.takeBuffer(out.value, 'qwi_decode_loss'),
        ImageDecodeLoss(
          sourceWidth: loss.ref.sourceWidth,
          sourceHeight: loss.ref.sourceHeight,
          sourceBitDepth: loss.ref.sourceBitDepth,
          sourceColorType: loss.ref.sourceColorType,
          downconverted16To8: loss.ref.downconverted16To8 != 0,
          metadataNotExposed: loss.ref.metadataNotExposed != 0,
        ),
      );
    } finally {
      calloc.free(out);
      calloc.free(loss);
      malloc.free(data);
    }
  }

  static ImageMetadataHandle openMetadata(QuirewiseImageRuntime runtime, Uint8List bytes) {
    final _PrecisionLib lib = _PrecisionLib.of(runtime);
    final Pointer<Uint8> data = lib.allocBytes(bytes);
    final Pointer<Pointer<Void>> out = calloc<Pointer<Void>>();
    try {
      lib.check(lib.metadataOpen(runtime.nativeBindings.precisionContext!, data, bytes.length, out), 'qwi_metadata_open');
      return ImageMetadataHandle._(lib, runtime.nativeBindings.precisionContext!, out.value);
    } finally {
      calloc.free(out);
      malloc.free(data);
    }
  }

  static Uint8List encodeApng(QuirewiseImageRuntime runtime, ImageApngSpec spec) {
    final _PrecisionLib lib = _PrecisionLib.of(runtime);
    final Pointer<_QwiApngSpec> sp = calloc<_QwiApngSpec>();
    final List<Pointer<Uint8>> owned = <Pointer<Uint8>>[];
    Pointer<_QwiApngFrame> frames = nullptr;
    Pointer<Uint8> defSamples = nullptr;
    final Pointer<Pointer<Void>> out = calloc<Pointer<Void>>();
    try {
      final int count = spec.frames.length;
      frames = calloc<_QwiApngFrame>(count);
      for (int i = 0; i < count; ++i) {
        final ImageApngFrame f = spec.frames[i];
        final Pointer<Uint8> samples = lib.allocBytes(f.samples);
        owned.add(samples);
        frames[i]
          ..width = f.width
          ..height = f.height
          ..xOffset = f.xOffset
          ..yOffset = f.yOffset
          ..delayNum = f.delayNum
          ..delayDen = f.delayDen
          ..disposeOp = f.disposeOp
          ..blendOp = f.blendOp
          ..samples = samples
          ..samplesSize = f.samples.length;
      }
      if (spec.defaultSamples != null) {
        defSamples = lib.allocBytes(spec.defaultSamples!);
        owned.add(defSamples);
      }
      sp.ref
        ..structSize = sizeOf<_QwiApngSpec>()
        ..width = spec.width
        ..height = spec.height
        ..loopCount = spec.loopCount
        ..colorType = spec.colorType
        ..bitDepth = spec.bitDepth
        ..defaultImageInAnimation = spec.defaultImageInAnimation
        ..hasTransparency = spec.hasTransparency ? 1 : 0
        ..defaultSamples = defSamples
        ..defaultSamplesSize = spec.defaultSamples?.length ?? 0
        ..frames = frames
        ..frameCount = count
        ..maxFdatPayload = spec.maxFdatPayload
        ..transparentGray = spec.transparentGray;
      sp.ref.transparentRgb[0] = spec.transparentRgb[0];
      sp.ref.transparentRgb[1] = spec.transparentRgb[1];
      sp.ref.transparentRgb[2] = spec.transparentRgb[2];
      lib.check(lib.apngEncode(runtime.nativeBindings.precisionContext!, sp, out), 'qwi_apng_encode');
      return lib.takeBuffer(out.value, 'qwi_apng_encode');
    } finally {
      calloc.free(out);
      for (final Pointer<Uint8> p in owned) {
        malloc.free(p);
      }
      if (frames != nullptr) calloc.free(frames);
      calloc.free(sp);
    }
  }
}

// ---------------------------------------------------------------------------
// Native declarations and library resolver
// ---------------------------------------------------------------------------

final class _QwiPixels16 extends Struct {
  external Pointer<Uint16> samples;
  @Size() external int count;
  @Size() external int stride;
  @Uint32() external int width;
  @Uint32() external int height;
  @Uint32() external int format;
}

final class _QwiPixels16EditInfo extends Struct {
  @Uint32() external int structSize;
  @Uint32() external int width;
  @Uint32() external int height;
  @Uint32() external int format;
  @Uint32() external int snapshotCount;
  @Uint32() external int reserved;
  @Uint64() external int currentId;
  @Int32() external int canUndo;
  @Int32() external int hasOriginal;
}

final class _QwiDecodeLoss extends Struct {
  @Uint32() external int structSize;
  @Uint32() external int sourceWidth;
  @Uint32() external int sourceHeight;
  @Uint32() external int sourceBitDepth;
  @Uint32() external int sourceColorType;
  @Int32() external int downconverted16To8;
  @Int32() external int metadataNotExposed;
}

final class _QwiMetadataInfo extends Struct {
  @Uint32() external int structSize;
  @Uint32() external int width;
  @Uint32() external int height;
  @Uint32() external int presentMask;
  @Uint32() external int bitDepth;
  @Uint32() external int colorType;
  @Uint32() external int hasGama;
  @Uint32() external int hasChrm;
  @Uint32() external int hasSrgb;
  @Uint32() external int hasCicp;
  @Uint32() external int hasSbit;
  @Uint32() external int hasIccp;
  @Uint32() external int hasMdcv;
  @Uint32() external int hasClli;
  @Uint32() external int gama;
  @Uint32() external int iccpProfileSize;
  @Array(80) external Array<Uint8> iccpName;
}

final class _QwiErrorInfo extends Struct {
  @Uint32() external int structSize;
  @Int32() external int status;
  @Int32() external int category;
  @Uint32() external int reserved;
  external Pointer<Utf8> operation;
  external Pointer<Utf8> message;
  external Pointer<Utf8> detail;
}

final class _QwiApngFrame extends Struct {
  @Uint32() external int width;
  @Uint32() external int height;
  @Uint32() external int xOffset;
  @Uint32() external int yOffset;
  @Uint32() external int delayNum;
  @Uint32() external int delayDen;
  @Uint32() external int disposeOp;
  @Uint32() external int blendOp;
  external Pointer<Uint8> samples;
  @Size() external int samplesSize;
}

final class _QwiApngSpec extends Struct {
  @Uint32() external int structSize;
  @Uint32() external int width;
  @Uint32() external int height;
  @Uint32() external int loopCount;
  @Uint32() external int colorType;
  @Uint32() external int bitDepth;
  @Uint32() external int defaultImageInAnimation;
  @Uint32() external int hasTransparency;
  external Pointer<Uint8> defaultSamples;
  @Size() external int defaultSamplesSize;
  external Pointer<_QwiApngFrame> frames;
  @Size() external int frameCount;
  @Uint32() external int maxFdatPayload;
  @Uint32() external int transparentGray;
  @Array(3) external Array<Uint32> transparentRgb;
}

typedef _ProbeC = Int32 Function(Pointer<Uint8>, Size);
typedef _ProbeD = int Function(Pointer<Uint8>, int);
typedef _Decode16C = Int32 Function(Pointer<QwiContext>, Pointer<Uint8>, Size, Pointer<_QwiPixels16>);
typedef _Decode16D = int Function(Pointer<QwiContext>, Pointer<Uint8>, int, Pointer<_QwiPixels16>);
typedef _Encode16C = Int32 Function(Pointer<QwiContext>, Pointer<_QwiPixels16>, Pointer<Pointer<Void>>);
typedef _Encode16D = int Function(Pointer<QwiContext>, Pointer<_QwiPixels16>, Pointer<Pointer<Void>>);
typedef _Release16C = Void Function(Pointer<_QwiPixels16>);
typedef _Release16D = void Function(Pointer<_QwiPixels16>);
typedef _EditCreateC = Int32 Function(Pointer<QwiContext>, Pointer<Uint8>, Size, Pointer<Pointer<Void>>);
typedef _EditCreateD = int Function(Pointer<QwiContext>, Pointer<Uint8>, int, Pointer<Pointer<Void>>);
typedef _EditU32C = Int32 Function(Pointer<Void>, Uint32);
typedef _EditU32D = int Function(Pointer<Void>, int);
typedef _EditCropC = Int32 Function(Pointer<Void>, Uint32, Uint32, Uint32, Uint32);
typedef _EditCropD = int Function(Pointer<Void>, int, int, int, int);
typedef _EditNoArgC = Int32 Function(Pointer<Void>);
typedef _EditNoArgD = int Function(Pointer<Void>);
typedef _EditInfoC = Int32 Function(Pointer<Void>, Pointer<_QwiPixels16EditInfo>);
typedef _EditInfoD = int Function(Pointer<Void>, Pointer<_QwiPixels16EditInfo>);
typedef _EditBufC = Int32 Function(Pointer<Void>, Pointer<Pointer<Void>>);
typedef _EditBufD = int Function(Pointer<Void>, Pointer<Pointer<Void>>);
typedef _EditReleaseC = Void Function(Pointer<Void>);
typedef _EditReleaseD = void Function(Pointer<Void>);
typedef _DecodeLossC = Int32 Function(Pointer<QwiContext>, Pointer<Uint8>, Size, Pointer<Pointer<Void>>, Pointer<_QwiDecodeLoss>);
typedef _DecodeLossD = int Function(Pointer<QwiContext>, Pointer<Uint8>, int, Pointer<Pointer<Void>>, Pointer<_QwiDecodeLoss>);
typedef _MetaOpenC = Int32 Function(Pointer<QwiContext>, Pointer<Uint8>, Size, Pointer<Pointer<Void>>);
typedef _MetaOpenD = int Function(Pointer<QwiContext>, Pointer<Uint8>, int, Pointer<Pointer<Void>>);
typedef _MetaInfoC = Int32 Function(Pointer<Void>, Pointer<_QwiMetadataInfo>);
typedef _MetaInfoD = int Function(Pointer<Void>, Pointer<_QwiMetadataInfo>);
typedef _MetaIccC = Int32 Function(Pointer<Void>, Pointer<Pointer<Void>>);
typedef _MetaIccD = int Function(Pointer<Void>, Pointer<Pointer<Void>>);
typedef _MetaRemoveC = Int32 Function(Pointer<Void>, Uint32, Uint32, Pointer<Uint32>);
typedef _MetaRemoveD = int Function(Pointer<Void>, int, int, Pointer<Uint32>);
typedef _MetaEmbedC = Int32 Function(Pointer<QwiContext>, Pointer<Uint8>, Size, Pointer<Void>, Uint32, Pointer<Pointer<Void>>);
typedef _MetaEmbedD = int Function(Pointer<QwiContext>, Pointer<Uint8>, int, Pointer<Void>, int, Pointer<Pointer<Void>>);
typedef _MetaReleaseC = Void Function(Pointer<Void>);
typedef _MetaReleaseD = void Function(Pointer<Void>);
typedef _ApngEncodeC = Int32 Function(Pointer<QwiContext>, Pointer<_QwiApngSpec>, Pointer<Pointer<Void>>);
typedef _ApngEncodeD = int Function(Pointer<QwiContext>, Pointer<_QwiApngSpec>, Pointer<Pointer<Void>>);
typedef _BufferDataC = Pointer<Uint8> Function(Pointer<Void>, Pointer<UintPtr>);
typedef _BufferDataD = Pointer<Uint8> Function(Pointer<Void>, Pointer<UintPtr>);
typedef _BufferReleaseC = Void Function(Pointer<Void>);
typedef _BufferReleaseD = void Function(Pointer<Void>);
typedef _ErrorGetC = Int32 Function(Pointer<_QwiErrorInfo>);
typedef _ErrorGetD = int Function(Pointer<_QwiErrorInfo>);

final class _PrecisionLib {
  _PrecisionLib._(this._lib);
  static final Map<String, _PrecisionLib> _cache = <String, _PrecisionLib>{};

  static _PrecisionLib of(QuirewiseImageRuntime runtime) {
    return _cache.putIfAbsent(
        runtime.libraryPath, () => _PrecisionLib._(DynamicLibrary.open(runtime.libraryPath)));
  }

  final DynamicLibrary _lib;

  late final _ProbeD probe =
      _lib.lookupFunction<_ProbeC, _ProbeD>('qwi_pixels16_probe');
  late final _Decode16D pixels16Decode =
      _lib.lookupFunction<_Decode16C, _Decode16D>('qwi_pixels16_decode');
  late final _Encode16D pixels16Encode =
      _lib.lookupFunction<_Encode16C, _Encode16D>('qwi_pixels16_encode');
  late final _Release16D pixels16Release =
      _lib.lookupFunction<_Release16C, _Release16D>('qwi_pixels16_release');
  late final _EditCreateD editCreate =
      _lib.lookupFunction<_EditCreateC, _EditCreateD>('qwi_pixels16_edit_create');
  late final _EditU32D editRotate =
      _lib.lookupFunction<_EditU32C, _EditU32D>('qwi_pixels16_edit_rotate');
  late final _EditCropD editCrop =
      _lib.lookupFunction<_EditCropC, _EditCropD>('qwi_pixels16_edit_crop');
  late final _EditNoArgD editUndo =
      _lib.lookupFunction<_EditNoArgC, _EditNoArgD>('qwi_pixels16_edit_undo');
  late final _EditInfoD editInfo =
      _lib.lookupFunction<_EditInfoC, _EditInfoD>('qwi_pixels16_edit_info');
  late final _EditBufD editOriginalPng =
      _lib.lookupFunction<_EditBufC, _EditBufD>('qwi_pixels16_edit_original_png');
  late final _EditBufD editEncode =
      _lib.lookupFunction<_EditBufC, _EditBufD>('qwi_pixels16_edit_encode');
  late final _EditReleaseD editRelease =
      _lib.lookupFunction<_EditReleaseC, _EditReleaseD>('qwi_pixels16_edit_release');
  late final _DecodeLossD decodeLoss =
      _lib.lookupFunction<_DecodeLossC, _DecodeLossD>('qwi_decode_loss');
  late final _MetaOpenD metadataOpen =
      _lib.lookupFunction<_MetaOpenC, _MetaOpenD>('qwi_metadata_open');
  late final _MetaInfoD metadataInfo =
      _lib.lookupFunction<_MetaInfoC, _MetaInfoD>('qwi_metadata_info');
  late final _MetaIccD metadataIccProfile =
      _lib.lookupFunction<_MetaIccC, _MetaIccD>('qwi_metadata_icc_profile');
  late final _MetaRemoveD metadataRemove =
      _lib.lookupFunction<_MetaRemoveC, _MetaRemoveD>('qwi_metadata_remove');
  late final _MetaEmbedD metadataEmbed =
      _lib.lookupFunction<_MetaEmbedC, _MetaEmbedD>('qwi_metadata_embed');
  late final _MetaReleaseD metadataRelease =
      _lib.lookupFunction<_MetaReleaseC, _MetaReleaseD>('qwi_metadata_release');
  late final _ApngEncodeD apngEncode =
      _lib.lookupFunction<_ApngEncodeC, _ApngEncodeD>('qwi_apng_encode');
  late final _BufferDataD bufferData =
      _lib.lookupFunction<_BufferDataC, _BufferDataD>('qwi_buffer_data');
  late final _BufferReleaseD bufferRelease =
      _lib.lookupFunction<_BufferReleaseC, _BufferReleaseD>('qwi_buffer_release');
  late final _ErrorGetD errorGet =
      _lib.lookupFunction<_ErrorGetC, _ErrorGetD>('qwi_error_get');

  Pointer<Uint8> allocBytes(Uint8List bytes) {
    if (bytes.isEmpty) return malloc<Uint8>(1);
    final Pointer<Uint8> ptr = malloc<Uint8>(bytes.length);
    ptr.asTypedList(bytes.length).setAll(0, bytes);
    return ptr;
  }

  Never fail(int status, String operation) {
    final Pointer<_QwiErrorInfo> info = calloc<_QwiErrorInfo>();
    try {
      errorGet(info);
      final String message =
          info.ref.message == nullptr ? '' : info.ref.message.toDartString();
      final String detail =
          info.ref.detail == nullptr ? '' : info.ref.detail.toDartString();
      throw ImagePrecisionException(status, operation, message, detail);
    } finally {
      calloc.free(info);
    }
  }

  void check(int status, String operation) {
    if (status != 0) fail(status, operation);
  }

  Uint8List takeBuffer(Pointer<Void> buffer, String operation) {
    if (buffer == nullptr) fail(0, operation);
    final Pointer<UintPtr> size = calloc<UintPtr>();
    try {
      final Pointer<Uint8> data = bufferData(buffer, size);
      final Uint8List out =
          Uint8List.fromList(data.asTypedList(size.value).toList(growable: false));
      return out;
    } finally {
      bufferRelease(buffer);
      calloc.free(size);
    }
  }
}
