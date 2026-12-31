// Owned native raster delivery for Dart (additive ABI 1 surface).
//
// `OwnedImageViewResult` wraps RGBA8 pixels that stay in native memory
// (allocated by the SDK's `qwi_job_result_owned`) and exposes them through a
// zero-copy `Uint8List` view.  No Dart-heap copy of the pixels is made, so
// callers streaming many tiles do not accumulate Dart garbage.  Call
// `dispose()` (idempotent) once done; a `Finalizer` on the `rgba` view is the
// fallback.  After `dispose()` the `rgba` getter throws `StateError`.
//
// `OwnedRasterReleaser` resolves `qwi_raster_release` from the same explicit
// library path the session was created with.  The release entry point does
// not depend on the native context, so it stays valid after the browse
// session/context is closed.
import 'dart:ffi';
import 'dart:typed_data';

import 'constants.dart';

/// One rendered view tile delivered without a Dart-heap pixel copy.
final class OwnedImageViewResult {
  OwnedImageViewResult({
    required int rasterAddress,
    required int dataAddress,
    required int size,
    required this.width,
    required this.height,
    required this.frame,
    required this.flags,
    required this.generation,
    required this.decodedBytes,
    required this.workingBytes,
    required this.outputBytes,
    required this.cacheBytes,
    required void Function(int) release,
  }) : _token = _RasterToken(rasterAddress, release) {
    final Uint8List view =
        Pointer<Uint8>.fromAddress(dataAddress).asTypedList(size);
    _rgba = view;
    _finalizer.attach(view, _token, detach: this);
  }

  static final Finalizer<_RasterToken> _finalizer =
      Finalizer<_RasterToken>((_RasterToken token) {
    token.releaseIfHeld();
  });

  final _RasterToken _token;
  late final Uint8List _rgba;
  bool _disposed = false;

  /// Tight top-down straight RGBA8 pixels backed by native memory.  Valid until
  /// [dispose] (or until the wrapper and this view are garbage collected).
  /// After [dispose] this getter throws [StateError] so a released buffer can
  /// never be reached through the wrapper again; metadata getters stay
  /// readable and [rasterAddress] becomes 0.
  Uint8List get rgba {
    if (_disposed) {
      throw StateError('the owned raster was disposed');
    }
    return _rgba;
  }

  /// Pixel byte length (`width * height * 4`).
  int get size => _rgba.length;

  int get rasterAddress => _token.address;

  final int width;
  final int height;
  final int frame;
  final int flags;
  final int generation;
  final int decodedBytes;
  final int workingBytes;
  final int outputBytes;
  final int cacheBytes;

  bool get isDisposed => _disposed;

  /// True when this output was served by the native output cache.
  bool get fromCache => (flags & qwiViewFlagFromCache) != 0;

  /// Releases the native raster exactly once.  Idempotent: a second call is a
  /// no-op; the Finalizer fallback is detached after an explicit dispose.
  void dispose() {
    if (_disposed) {
      return;
    }
    _disposed = true;
    _finalizer.detach(this);
    _token.releaseIfHeld();
  }
}

final class _RasterToken {
  _RasterToken(this.address, this.release);
  int address;
  final void Function(int) release;

  void releaseIfHeld() {
    final int held = address;
    if (held != 0) {
      address = 0;
      release(held);
    }
  }
}

/// Resolves `qwi_raster_release` from an explicit library path (cached).
final class OwnedRasterReleaser {
  OwnedRasterReleaser._(this._release);

  final void Function(Pointer<Void>) _release;
  static final Map<String, OwnedRasterReleaser> _cache =
      <String, OwnedRasterReleaser>{};

  static OwnedRasterReleaser of(String libraryPath) {
    return _cache.putIfAbsent(libraryPath, () {
      final DynamicLibrary library = DynamicLibrary.open(libraryPath);
      final void Function(Pointer<Void>) release = library.lookupFunction<
          Void Function(Pointer<Void>),
          void Function(Pointer<Void>)>('qwi_raster_release');
      return OwnedRasterReleaser._(release);
    });
  }

  void releaseAddress(int address) {
    if (address != 0) {
      _release(Pointer<Void>.fromAddress(address));
    }
  }
}
