// Minimal static 8-bit RGBA PNG writer for the pure-Dart examples.
//
// No third-party package is used: the zlib stream comes from dart:io's
// ZLibEncoder and the three required chunks (IHDR, IDAT, IEND) are written
// here.  The output is a plain, lossless, metadata-free RGBA8 PNG in the same
// pixel convention as the browse API (straight alpha, top-down, tight rows).
import 'dart:io';
import 'dart:typed_data';

final List<int> _crcTable = _makeCrcTable();

List<int> _makeCrcTable() {
  final List<int> table = List<int>.filled(256, 0);
  for (int n = 0; n < 256; n++) {
    int c = n;
    for (int k = 0; k < 8; k++) {
      c = (c & 1) != 0 ? 0xEDB88320 ^ (c >> 1) : c >> 1;
    }
    table[n] = c;
  }
  return table;
}

int _crc32(List<int> data) {
  int c = 0xFFFFFFFF;
  for (final int b in data) {
    c = _crcTable[(c ^ b) & 0xFF] ^ (c >> 8);
  }
  return (c ^ 0xFFFFFFFF) & 0xFFFFFFFF;
}

void _chunk(BytesBuilder out, String type, List<int> data) {
  final ByteData header = ByteData(4)..setUint32(0, data.length);
  out.add(header.buffer.asUint8List());
  final List<int> typeBytes = type.codeUnits;
  out.add(typeBytes);
  out.add(data);
  final List<int> crcInput = <int>[...typeBytes, ...data];
  final ByteData crc = ByteData(4)..setUint32(0, _crc32(crcInput));
  out.add(crc.buffer.asUint8List());
}

/// Encodes tightly packed, top-down, straight RGBA8 pixels as a static PNG.
Uint8List encodeRgbaPng(int width, int height, Uint8List rgba) {
  if (width <= 0 || height <= 0) {
    throw ArgumentError('width and height must be positive');
  }
  if (rgba.length != width * height * 4) {
    throw ArgumentError('rgba must be width * height * 4 bytes');
  }
  final Uint8List scanlines = Uint8List(height * (1 + width * 4));
  for (int y = 0; y < height; y++) {
    final int dst = y * (1 + width * 4);
    scanlines[dst] = 0; // filter: None
    scanlines.setRange(dst + 1, dst + 1 + width * 4, rgba, y * width * 4);
  }
  final List<int> compressed = ZLibEncoder(level: 6).convert(scanlines);

  final BytesBuilder out = BytesBuilder(copy: false);
  out.add(<int>[0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A]);
  final ByteData ihdr = ByteData(13)
    ..setUint32(0, width)
    ..setUint32(4, height)
    ..setUint8(8, 8) // bit depth
    ..setUint8(9, 6) // colour type: RGBA
    ..setUint8(10, 0) // compression
    ..setUint8(11, 0) // filter
    ..setUint8(12, 0); // interlace
  _chunk(out, 'IHDR', ihdr.buffer.asUint8List());
  _chunk(out, 'IDAT', compressed);
  _chunk(out, 'IEND', const <int>[]);
  return out.takeBytes();
}

/// Writes [rgba] as a static PNG file, creating parent directories.
Future<void> writeRgbaPng(
  String path,
  int width,
  int height,
  Uint8List rgba,
) async {
  final File file = File(path);
  await file.parent.create(recursive: true);
  await file.writeAsBytes(encodeRgbaPng(width, height, rgba), flush: true);
}
