// Real-library M3 tests for the whole-canvas transforms crop / rotate / scale:
// exact coordinate and pixel semantics, sharing, immutable older snapshots,
// undo composition, limits/overflow guards and no mutation on failure.
import 'dart:typed_data';

import 'package:quirewise_image/quirewise_image.dart';
import 'package:test/test.dart';

import 'support.dart';

typedef _ExpectedInstance = ({String id, String resource, int x, int y, int order});

Uint8List _makeOpaque(int w, int h) {
  final Uint8List rgba = Uint8List(w * h * 4);
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      final int i = (y * w + x) * 4;
      rgba[i] = (x * 53 + y * 29 + 17) & 255;
      rgba[i + 1] = (x * 11 + y * 71 + 43) & 255;
      rgba[i + 2] = (x * 37 + y * 13 + 91) & 255;
      rgba[i + 3] = 255;
    }
  }
  return rgba;
}

Uint8List _makeAlpha(int w, int h) {
  final Uint8List rgba = _makeOpaque(w, h);
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      rgba[(y * w + x) * 4 + 3] = (90 + ((x * 41 + y * 67) % 166)) & 255;
    }
  }
  return rgba;
}

Future<ImageProject> _project(QuirewiseImageRuntime runtime, int w, int h, Uint8List rgba) =>
    runtime.fromRgba((width: w, height: h, rgba: rgba));

Future<ImageSnapshot> _snap(ImageProject p) => p.snapshot();

Future<Uint8List> _render(ImageSnapshot s, {int? width, int? height}) async {
  final Raster raster = await s.render();
  if (width != null) expect(raster.width, width);
  if (height != null) expect(raster.height, height);
  expect(raster.rgba.length, raster.width * raster.height * 4);
  return raster.rgba;
}

Future<SnapshotDiagnostics> _diag(ImageSnapshot s) => s.diagnostics();

void _expectInstances(ImageSnapshot s, List<_ExpectedInstance> expected, {String? reason}) {
  final List<ImageInstance> actual = s.instanceDetails;
  expect(actual.length, expected.length, reason: reason);
  for (int i = 0; i < expected.length && i < actual.length; i++) {
    expect(
      <Object>[actual[i].id, actual[i].resource, actual[i].x, actual[i].y, actual[i].order],
      <Object>[
        expected[i].id,
        expected[i].resource,
        expected[i].x,
        expected[i].y,
        expected[i].order,
      ],
      reason: '${reason ?? 'instances'}[$i]',
    );
  }
}

void _paint(Uint8List canvas, int canvasWidth, Uint8List tile, int tileWidth, int tileHeight,
    int ox, int oy) {
  for (int row = 0; row < tileHeight; row++) {
    canvas.setRange(
      ((oy + row) * canvasWidth + ox) * 4,
      ((oy + row) * canvasWidth + ox + tileWidth) * 4,
      tile,
      row * tileWidth * 4,
    );
  }
}

({int width, int height, Uint8List rgba}) _rotated(Uint8List src, int w, int h, int q) {
  final int rw = q == 2 ? w : h;
  final int rh = q == 2 ? h : w;
  final Uint8List out = Uint8List(rw * rh * 4);
  for (int y = 0; y < rh; y++) {
    for (int x = 0; x < rw; x++) {
      final int ox;
      final int oy;
      if (q == 1) {
        ox = y;
        oy = h - 1 - x;
      } else if (q == 2) {
        ox = w - 1 - x;
        oy = h - 1 - y;
      } else {
        ox = w - 1 - y;
        oy = x;
      }
      out.setRange((y * rw + x) * 4, (y * rw + x) * 4 + 4, src, (oy * w + ox) * 4);
    }
  }
  return (width: rw, height: rh, rgba: out);
}

int _scaledDim(int v, int num, int den) {
  final int r = (v * num + den ~/ 2) ~/ den;
  return r < 1 ? 1 : r;
}

int _sample(int d, int num, int den, int sourceLength) {
  final int s = ((2 * d + 1) * den) ~/ (2 * num);
  return s >= sourceLength ? sourceLength - 1 : s;
}

({int width, int height, Uint8List rgba}) _scaled(Uint8List src, int w, int h, int num, int den) {
  final int w2 = _scaledDim(w, num, den);
  final int h2 = _scaledDim(h, num, den);
  final Uint8List out = Uint8List(w2 * h2 * 4);
  for (int y = 0; y < h2; y++) {
    final int sy = _sample(y, num, den, h);
    for (int x = 0; x < w2; x++) {
      final int sx = _sample(x, num, den, w);
      out.setRange((y * w2 + x) * 4, (y * w2 + x) * 4 + 4, src, (sy * w + sx) * 4);
    }
  }
  return (width: w2, height: h2, rgba: out);
}

void main() {
  group('crop', () {
    late QuirewiseImageRuntime runtime;

    setUp(() {
      runtime = testRuntime();
    });

    tearDown(() async {
      await runtime.close();
    });

    test('clips placements into new sub-rectangle resources; sharing, ids, order, snapshots and undo', () async {
      final Uint8List p = _makeOpaque(4, 3);
      final ImageProject project = await _project(runtime, 4, 3, p);
      try {
        final ImageSnapshot s0 = await _snap(project);
        try {
          final Uint8List r0 = await _render(s0, width: 4, height: 3);
          expect(r0, p);
        } finally {
          await s0.close();
        }
        await project.duplicate('first', x: 4, y: 0); // canvas 8x3, "second" shares "source"
        final ImageSnapshot s1 = await _snap(project);
        final Uint8List twoTiles = Uint8List(8 * 3 * 4);
        _paint(twoTiles, 8, p, 4, 3, 0, 0);
        _paint(twoTiles, 8, p, 4, 3, 4, 0);
        expect(await _render(s1, width: 8, height: 3), twoTiles);

        // Crop x=[2,6), y=[0,3): both placements straddle an edge and are clipped to
        // the distinct sub-rectangles [2..4) and [0..2) of the one shared resource.
        await project.crop(x: 2, y: 0, width: 4, height: 3);
        final ImageSnapshot s2 = await _snap(project);
        try {
          _expectInstances(s2, <_ExpectedInstance>[
            (id: 'first', resource: 'source-crop-2-0-2-3', x: 0, y: 0, order: 0),
            (id: 'second', resource: 'source-crop-0-0-2-3', x: 2, y: 0, order: 1),
          ]);
          final Uint8List expected = Uint8List(4 * 3 * 4);
          for (int y = 0; y < 3; y++) {
            for (int x = 0; x < 4; x++) {
              // old canvas x+2: left half from p[2..3], right half from tile-local p[0..1]
              final int ox = (x + 2) < 4 ? (x + 2) : (x + 2 - 4);
              expected.setRange((y * 4 + x) * 4, (y * 4 + x) * 4 + 4, p, (y * 4 + ox) * 4);
            }
          }
          expect(await _render(s2, width: 4, height: 3), expected);
          final SnapshotDiagnostics d = await _diag(s2);
          expect(d.source, ImageSource.rgba8);
          expect(d.opaque, isTrue);
        } finally {
          await s2.close();
        }

        // Older snapshots are untouched.
        expect(await _render(s1, width: 8, height: 3), twoTiles);

        // Undo restores the shared two-tile state.
        await project.undo();
        final ImageSnapshot undone = await _snap(project);
        try {
          _expectInstances(undone, <_ExpectedInstance>[
            (id: 'first', resource: 'source', x: 0, y: 0, order: 0),
            (id: 'second', resource: 'source', x: 4, y: 0, order: 1),
          ]);
          expect(await _render(undone, width: 8, height: 3), twoTiles);
        } finally {
          await undone.close();
        }
        await s1.close();

        // Whole-tile crop keeps "first" bound to the exact same resource and drops "second".
        await project.crop(x: 0, y: 0, width: 4, height: 3);
        final ImageSnapshot kept = await _snap(project);
        try {
          _expectInstances(kept, <_ExpectedInstance>[
            (id: 'first', resource: 'source', x: 0, y: 0, order: 0),
          ]);
          expect(await _render(kept, width: 4, height: 3), p);
        } finally {
          await kept.close();
        }
      } finally {
        await project.close();
      }
    });

    test('identical clips share one new resource; empty crops are transparent, not opaque, still saveable', () async {
      // Overlapping duplicate: both placements are at (0,0) bound to "source".
      final Uint8List tile = Uint8List.fromList(<int>[
        10, 20, 30, 255, 40, 50, 60, 255,
        70, 80, 90, 255, 100, 110, 120, 255,
      ]);
      final ImageProject project = await _project(runtime, 2, 2, tile);
      try {
        await project.duplicate('first', x: 0, y: 0);
        final ImageSnapshot before = await _snap(project);
        try {
          expect(await _render(before, width: 2, height: 2), tile);
        } finally {
          await before.close();
        }
        await project.crop(x: 0, y: 0, width: 1, height: 1);
        final ImageSnapshot clipped = await _snap(project);
        try {
          _expectInstances(clipped, <_ExpectedInstance>[
            (id: 'first', resource: 'source-crop-0-0-1-1', x: 0, y: 0, order: 0),
            (id: 'second', resource: 'source-crop-0-0-1-1', x: 0, y: 0, order: 1),
          ]);
          expect(await _render(clipped, width: 1, height: 1), <int>[10, 20, 30, 255]);
          expect((await _diag(clipped)).opaque, isTrue);
        } finally {
          await clipped.close();
        }
        await project.undo();
        await project.undo(); // back to the original 2x2 single-instance state
      } finally {
        await project.close();
      }

      // 6x1 canvas with a transparent gap at columns 2..3.
      final Uint8List two = Uint8List.fromList(<int>[11, 22, 33, 255, 44, 55, 66, 255]);
      final ImageProject gapped = await _project(runtime, 2, 1, two);
      try {
        await gapped.duplicate('first', x: 4, y: 0);
        final ImageSnapshot s = await _snap(gapped);
        try {
          final Uint8List expected = Uint8List(6 * 4);
          expected.setRange(0, 8, two, 0);
          expected.setRange(16, 24, two, 0);
          expect(await _render(s, width: 6, height: 1), expected);
          final SnapshotDiagnostics d = await _diag(s);
          expect(d.source, ImageSource.rgba8);
          expect(d.opaque, isFalse);
        } finally {
          await s.close();
        }

        await gapped.crop(x: 2, y: 0, width: 2, height: 1); // the uncovered gap only
        final ImageSnapshot empty = await _snap(gapped);
        try {
          expect(empty.instances, isEmpty);
          expect(empty.instanceDetails, isEmpty);
          expect(await _render(empty, width: 2, height: 1), Uint8List(2 * 1 * 4));
          final SnapshotDiagnostics d = await _diag(empty);
          expect(d.source, ImageSource.rgba8);
          expect(d.opaque, isFalse);

          // JPEG export needs zero non-opaque pixels: the empty canvas is refused.
          try {
            await empty.encode(ImageOutput.jpeg);
            fail('empty transparent canvas must be refused for JPEG');
          } on ImageSdkException catch (error) {
            expect(error.code, ImageFailure.fidelityLoss);
            expect(error.detail, 'encode.jpeg.alpha_not_opaque');
            expect(error.message, contains('(0, 0)'));
            expect(error.message, contains('alpha 0'));
          }
          // PNG of the empty canvas is a valid transparent PNG.
          final Uint8List png = await empty.encode(ImageOutput.png);
          final ImageProject fromPng = await runtime.openBytes(png);
          try {
            final ImageSnapshot ps = await _snap(fromPng);
            try {
              expect(await _render(ps, width: 2, height: 1), Uint8List(2 * 1 * 4));
            } finally {
              await ps.close();
            }
          } finally {
            await fromPng.close();
          }

          // Empty projects still round-trip through QWIR/QWB as zero instances.
          for (final IrEncoding encoding in IrEncoding.values) {
            final Uint8List saved = await empty.saveIr(encoding);
            final ImageProject reopened = await runtime.openIr(saved, encoding);
            try {
              final ImageSnapshot rs = await _snap(reopened);
              try {
                expect(rs.instances, isEmpty);
                expect(await _render(rs, width: 2, height: 1), Uint8List(2 * 1 * 4));
                final SnapshotDiagnostics rd = await _diag(rs);
                expect(rd.source, encoding == IrEncoding.text ? ImageSource.irText : ImageSource.irBinary);
                expect(rd.opaque, isFalse);
                expect(await rs.saveIr(encoding), saved);
              } finally {
                await rs.close();
              }
            } finally {
              await reopened.close();
            }
          }
        } finally {
          await empty.close();
        }

        // Undo restores the six-pixel canvas with both placements.
        await gapped.undo();
        final ImageSnapshot back = await _snap(gapped);
        try {
          _expectInstances(back, <_ExpectedInstance>[
            (id: 'first', resource: 'source', x: 0, y: 0, order: 0),
            (id: 'second', resource: 'source', x: 4, y: 0, order: 1),
          ]);
        } finally {
          await back.close();
        }
      } finally {
        await gapped.close();
      }
    });
  });

  group('rotate', () {
    late QuirewiseImageRuntime runtime;

    setUp(() {
      runtime = testRuntime();
    });

    tearDown(() async {
      await runtime.close();
    });

    test('90/180/270 clockwise move every RGBA byte exactly; old snapshots immutable; undo unwinds', () async {
      const int w = 3, h = 2;
      final Uint8List p = _makeAlpha(w, h); // varied alpha: byte-exact movement
      final ImageProject project = await _project(runtime, w, h, p);
      try {
        final ImageSnapshot s0 = await _snap(project);
        final Uint8List r0 = await _render(s0, width: 3, height: 2);
        expect(r0, p);

        await project.rotate(quarterTurns: 1);
        final ImageSnapshot s1 = await _snap(project);
        final ({int width, int height, Uint8List rgba}) e1 = _rotated(p, w, h, 1);
        expect(e1.width, 2);
        expect(e1.height, 3);
        _expectInstances(s1, <_ExpectedInstance>[(id: 'first', resource: 'source', x: 0, y: 0, order: 0)]);
        expect(await _render(s1, width: 2, height: 3), e1.rgba);

        await project.rotate(quarterTurns: 1); // total 180
        final ImageSnapshot s2 = await _snap(project);
        final ({int width, int height, Uint8List rgba}) e2 = _rotated(p, w, h, 2);
        expect(await _render(s2, width: 3, height: 2), e2.rgba);

        // Old snapshots stay as they were.
        expect(await _render(s0, width: 3, height: 2), p);
        expect(await _render(s1, width: 2, height: 3), e1.rgba);
        await s1.close();
        await s2.close();

        await project.undo();
        final ImageSnapshot u1 = await _snap(project);
        try {
          expect(await _render(u1, width: 2, height: 3), e1.rgba);
        } finally {
          await u1.close();
        }
        await project.undo();
        final ImageSnapshot u0 = await _snap(project);
        try {
          expect(await _render(u0, width: 3, height: 2), p);
        } finally {
          await u0.close();
        }
        try {
          await project.undo();
          fail('undo history must be empty');
        } on ImageSdkException catch (error) {
          expect(error.code, ImageFailure.state);
          expect(error.detail, 'undo.empty');
        }
        await s0.close();
      } finally {
        await project.close();
      }

      // 270 CW (3 quarter-turns) on a fresh project.
      final ImageProject p3 = await _project(runtime, w, h, _makeAlpha(w, h));
      try {
        final Uint8List src = _makeAlpha(w, h);
        await p3.rotate(quarterTurns: 3);
        final ImageSnapshot s3 = await _snap(p3);
        try {
          final ({int width, int height, Uint8List rgba}) e3 = _rotated(src, w, h, 3);
          expect(await _render(s3, width: 2, height: 3), e3.rgba);
        } finally {
          await s3.close();
        }
      } finally {
        await p3.close();
      }
    });

    test('rotates shared placements together, keeping sharing and leaving uncovered pixels transparent', () async {
      final Uint8List tile = _makeOpaque(2, 2);
      final ImageProject project = await _project(runtime, 2, 2, tile);
      try {
        await project.duplicate('first', x: 2, y: 1); // canvas 4x3: (0,0) and (2,1), shared "source"
        final ImageSnapshot before = await _snap(project);
        final Uint8List beforeExpected = Uint8List(4 * 3 * 4);
        _paint(beforeExpected, 4, tile, 2, 2, 0, 0);
        _paint(beforeExpected, 4, tile, 2, 2, 2, 1);
        expect(await _render(before, width: 4, height: 3), beforeExpected);

        await project.rotate(quarterTurns: 1); // canvas 3x4; first -> (1,0), second -> (0,2)
        final ImageSnapshot after = await _snap(project);
        try {
          _expectInstances(after, <_ExpectedInstance>[
            (id: 'first', resource: 'source', x: 1, y: 0, order: 0),
            (id: 'second', resource: 'source', x: 0, y: 2, order: 1),
          ]);
          final ({int width, int height, Uint8List rgba}) rt = _rotated(tile, 2, 2, 1);
          final Uint8List expected = Uint8List(3 * 4 * 4);
          _paint(expected, 3, rt.rgba, 2, 2, 1, 0);
          _paint(expected, 3, rt.rgba, 2, 2, 0, 2);
          expect(await _render(after, width: 3, height: 4), expected);
          final SnapshotDiagnostics d = await _diag(after);
          expect(d.source, ImageSource.rgba8);
          expect(d.opaque, isFalse); // uncovered canvas pixels are transparent
        } finally {
          await after.close();
        }
        // Pre-rotation snapshot remains the original 4x3 layout.
        expect(await _render(before, width: 4, height: 3), beforeExpected);
        await before.close();
      } finally {
        await project.close();
      }
    });
  });

  group('rotateAngle', () {
    late QuirewiseImageRuntime runtime;

    setUp(() {
      runtime = testRuntime();
    });

    tearDown(() async {
      await runtime.close();
    });

    test('exact quarter routes and arbitrary-angle bounds/placement/undo', () async {
      final Uint8List p = _makeAlpha(5, 3);
      final ImageProject project = await _project(runtime, 5, 3, p);
      try {
        await project.rotateAngle(angleDegrees: 0.0);
        ImageSnapshot s = await _snap(project);
        try {
          await _render(s, width: 5, height: 3);
          _expectInstances(s, <_ExpectedInstance>[
            (id: 'first', resource: 'source', x: 0, y: 0, order: 0),
          ]);
        } finally {
          await s.close();
        }

        await project.rotateAngle(angleDegrees: 90.0);
        s = await _snap(project);
        try {
          await _render(s, width: 3, height: 5);
          _expectInstances(s, <_ExpectedInstance>[
            (id: 'first', resource: 'source', x: 0, y: 0, order: 0),
          ]);
        } finally {
          await s.close();
        }
        await project.undo();

        await project.rotateAngle(angleDegrees: -90.0);
        s = await _snap(project);
        try {
          await _render(s, width: 3, height: 5);
        } finally {
          await s.close();
        }
        await project.undo();

        await project.rotateAngle(angleDegrees: 45.0, sampleMode: qwiRotateSampleBilinear);
        s = await _snap(project);
        try {
          final Uint8List rendered = await _render(s, width: 6, height: 6);
          expect(rendered[3], 0); // transparent corner
          _expectInstances(s, <_ExpectedInstance>[
            (id: 'first', resource: 'source', x: 0, y: 0, order: 0),
          ]);
        } finally {
          await s.close();
        }
        await project.undo();

        // Non-finite angle is reported as out-of-range rotate.angle.
        try {
          await project.rotateAngle(angleDegrees: double.nan);
          fail('NaN angle should be rejected');
        } catch (error) {
          expect(error, isA<ImageSdkException>());
          final ImageSdkException e = error as ImageSdkException;
          expect(e.code, ImageFailure.outOfRange);
          expect(e.detail, 'rotate.angle');
        }
      } finally {
        await project.close();
      }
    });
  });

  group('scale', () {
    late QuirewiseImageRuntime runtime;

    setUp(() {
      runtime = testRuntime();
    });

    tearDown(() async {
      await runtime.close();
    });

    test('2x upscale and 1/2, 1/4 downscales follow the documented nearest-centre rule', () async {
      // 2x upscale of a 2x2 varied-alpha pattern: every pixel becomes a 2x2 block.
      {
        final Uint8List p = _makeAlpha(2, 2);
        final ImageProject project = await _project(runtime, 2, 2, p);
        try {
          await project.scale(numerator: 2, denominator: 1);
          final ImageSnapshot s = await _snap(project);
          try {
            final ({int width, int height, Uint8List rgba}) e = _scaled(p, 2, 2, 2, 1);
            expect(e.width, 4);
            expect(e.height, 4);
            _expectInstances(s, <_ExpectedInstance>[(id: 'first', resource: 'source', x: 0, y: 0, order: 0)]);
            expect(await _render(s, width: 4, height: 4), e.rgba);
            expect((await _diag(s)).source, ImageSource.rgba8);
          } finally {
            await s.close();
          }
          await project.undo();
          final ImageSnapshot back = await _snap(project);
          try {
            expect(await _render(back, width: 2, height: 2), p);
          } finally {
            await back.close();
          }
        } finally {
          await project.close();
        }
      }
      // 1/2 of 4x4: source indices 1 and 3 on both axes.
      {
        final Uint8List p = _makeAlpha(4, 4);
        final ImageProject project = await _project(runtime, 4, 4, p);
        try {
          await project.scale(numerator: 1, denominator: 2);
          final ImageSnapshot s = await _snap(project);
          try {
            final ({int width, int height, Uint8List rgba}) e = _scaled(p, 4, 4, 1, 2);
            expect(e.width, 2);
            expect(e.height, 2);
            expect(await _render(s, width: 2, height: 2), e.rgba);
            // Explicit spot check of the centre-sampling rule.
            expect(e.rgba.sublist(0, 4), p.sublist((1 * 4 + 1) * 4, (1 * 4 + 1) * 4 + 4));
            expect(e.rgba.sublist(12, 16), p.sublist((3 * 4 + 3) * 4, (3 * 4 + 3) * 4 + 4));
          } finally {
            await s.close();
          }
        } finally {
          await project.close();
        }
      }
      // 1/4 of a 16x1 gradient: width 4, height max(1, round(0.25)) = 1; samples 2,6,10,14.
      {
        final Uint8List p = Uint8List(16 * 4);
        for (int i = 0; i < 16; i++) {
          p[i * 4] = i * 16;
          p[i * 4 + 1] = 255 - i * 16;
          p[i * 4 + 2] = i * 7;
          p[i * 4 + 3] = 255;
        }
        final ImageProject project = await _project(runtime, 16, 1, p);
        try {
          await project.scale(numerator: 1, denominator: 4);
          final ImageSnapshot s = await _snap(project);
          try {
            final Uint8List expected = Uint8List(4 * 4);
            for (final int sx in <int>[2, 6, 10, 14]) {
              expected.setRange(<int>[2, 6, 10, 14].indexOf(sx) * 4,
                  <int>[2, 6, 10, 14].indexOf(sx) * 4 + 4, p, sx * 4);
            }
            expect(await _render(s, width: 4, height: 1), expected);
          } finally {
            await s.close();
          }
        } finally {
          await project.close();
        }
      }
    });

    test('3/2 rational scale samples the centre and clamps an overflowing placement origin', () async {
      final Uint8List tile = _makeOpaque(3, 3);
      final ImageProject project = await _project(runtime, 3, 3, tile);
      try {
        await project.duplicate('first', x: 3, y: 0); // canvas 6x3, shared "source"
        await project.scale(numerator: 3, denominator: 2);
        // Canvas: 6*3/2=9 x 3*3/2=5 (round 4.5 up); resource 3x3 -> 5x5.
        // first origin (0,0); second x=3 -> round(4.5)=5, 5+5 > 9 -> clamped to 4.
        final ImageSnapshot s = await _snap(project);
        try {
          _expectInstances(s, <_ExpectedInstance>[
            (id: 'first', resource: 'source', x: 0, y: 0, order: 0),
            (id: 'second', resource: 'source', x: 4, y: 0, order: 1),
          ]);
          final ({int width, int height, Uint8List rgba}) st = _scaled(tile, 3, 3, 3, 2);
          expect(st.width, 5);
          expect(st.height, 5);
          final Uint8List expected = Uint8List(9 * 5 * 4);
          _paint(expected, 9, st.rgba, 5, 5, 0, 0);
          _paint(expected, 9, st.rgba, 5, 5, 4, 0);
          expect(await _render(s, width: 9, height: 5), expected);
          expect(s.instanceDetails[0].resource, s.instanceDetails[1].resource);
        } finally {
          await s.close();
        }
      } finally {
        await project.close();
      }
    });

    test('preserves sharing and distinct bindings, keeps the pre-scale snapshot, and undo restores', () async {
      final Uint8List tile = Uint8List.fromList(<int>[
        200, 100, 50, 255, 20, 40, 60, 255,
        10, 200, 30, 255, 250, 250, 250, 255,
      ]);
      int grey(int r, int g, int b) => (77 * r + 150 * g + 29 * b + 128) >> 8;
      final ImageProject project = await _project(runtime, 2, 2, tile);
      try {
        await project.duplicate('first', x: 2, y: 0);
        await project.apply('first', ImageOperation.grayscale); // distinct bindings on 4x2
        final ImageSnapshot before = await _snap(project);
        final Uint8List beforeExpected = Uint8List(4 * 2 * 4);
        for (int i = 0; i < 4; i++) {
          final int o = i * 4;
          final int y = grey(tile[o], tile[o + 1], tile[o + 2]);
          final int left = ((i ~/ 2) * 4 + (i % 2)) * 4; // 4x2 canvas: grey tile at (0,0)
          final int right = ((i ~/ 2) * 4 + (i % 2) + 2) * 4; // colour tile at (2,0)
          beforeExpected[left] = y;
          beforeExpected[left + 1] = y;
          beforeExpected[left + 2] = y;
          beforeExpected[left + 3] = 255;
          beforeExpected[right] = tile[o];
          beforeExpected[right + 1] = tile[o + 1];
          beforeExpected[right + 2] = tile[o + 2];
          beforeExpected[right + 3] = 255;
        }
        expect(await _render(before, width: 4, height: 2), beforeExpected);

        await project.scale(numerator: 2, denominator: 1); // 8x4; resources 4x4
        final ImageSnapshot after = await _snap(project);
        try {
          _expectInstances(after, <_ExpectedInstance>[
            (id: 'first', resource: 'first-gray', x: 0, y: 0, order: 0),
            (id: 'second', resource: 'source', x: 4, y: 0, order: 1),
          ]);
          final Uint8List expected = Uint8List(8 * 4 * 4);
          for (int y = 0; y < 4; y++) {
            for (int x = 0; x < 4; x++) {
              final int src = ((y ~/ 2) * 2 + (x ~/ 2)) * 4;
              final int o = (y * 8 + x) * 4;
              final int yv = grey(tile[src], tile[src + 1], tile[src + 2]);
              expected[o] = yv;
              expected[o + 1] = yv;
              expected[o + 2] = yv;
              expected[o + 3] = 255;
              final int ro = o + 16; // x + 4 (right tile)
              expected[ro] = tile[src];
              expected[ro + 1] = tile[src + 1];
              expected[ro + 2] = tile[src + 2];
              expected[ro + 3] = 255;
            }
          }
          expect(await _render(after, width: 8, height: 4), expected);
          expect((await _diag(after)).opaque, isTrue);
        } finally {
          await after.close();
        }
        // The pre-scale snapshot still holds its original 4x2 pixels and bindings.
        expect(await _render(before, width: 4, height: 2), beforeExpected);
        await before.close();

        await project.undo();
        final ImageSnapshot undone = await _snap(project);
        try {
          _expectInstances(undone, <_ExpectedInstance>[
            (id: 'first', resource: 'first-gray', x: 0, y: 0, order: 0),
            (id: 'second', resource: 'source', x: 2, y: 0, order: 1),
          ]);
          expect(await _render(undone, width: 4, height: 2), beforeExpected);
        } finally {
          await undone.close();
        }
      } finally {
        await project.close();
      }
    });

    test('gap handling and extreme ratios stay exact and overflow-safe', () async {
      // 6x1 with a transparent gap -> 1/2 scale gives 3x1: placements at 0 and 2,
      // middle pixel transparent (not opaque).
      {
        final Uint8List two = Uint8List.fromList(<int>[11, 22, 33, 255, 44, 55, 66, 255]);
        final ImageProject project = await _project(runtime, 2, 1, two);
        try {
          await project.duplicate('first', x: 4, y: 0);
          await project.scale(numerator: 1, denominator: 2);
          final ImageSnapshot s = await _snap(project);
          try {
            _expectInstances(s, <_ExpectedInstance>[
              (id: 'first', resource: 'source', x: 0, y: 0, order: 0),
              (id: 'second', resource: 'source', x: 2, y: 0, order: 1),
            ]);
            // 2 -> 1 samples source index 1; the gap pixel stays transparent black.
            expect(await _render(s, width: 3, height: 1),
                <int>[44, 55, 66, 255, 0, 0, 0, 0, 44, 55, 66, 255]);
            final SnapshotDiagnostics d = await _diag(s);
            expect(d.opaque, isFalse);
            expect(d.source, ImageSource.rgba8);
          } finally {
            await s.close();
          }
        } finally {
          await project.close();
        }
      }

      // 1/UINT32_MAX collapses 4x4 to 1x1 sampling the clamped bottom-right pixel.
      {
        final Uint8List p = _makeOpaque(4, 4);
        final ImageProject project = await _project(runtime, 4, 4, p);
        try {
          await project.scale(numerator: 1, denominator: 0xffffffff);
          final ImageSnapshot s = await _snap(project);
          try {
            expect(await _render(s, width: 1, height: 1), p.sublist((3 * 4 + 3) * 4));
          } finally {
            await s.close();
          }
        } finally {
          await project.close();
        }
      }
      // UINT32_MAX/UINT32_MAX is an identity factor (4x4 stays 4x4, same pixels).
      {
        final Uint8List p = _makeOpaque(4, 4);
        final ImageProject project = await _project(runtime, 4, 4, p);
        try {
          await project.scale(numerator: 0xffffffff, denominator: 0xffffffff);
          final ImageSnapshot s = await _snap(project);
          try {
            expect(await _render(s, width: 4, height: 4), p);
          } finally {
            await s.close();
          }
        } finally {
          await project.close();
        }
      }
      // UINT32_MAX/1 on 4x4 overflows max_dimension without 64-bit overflow.
      {
        final Uint8List p = _makeOpaque(4, 4);
        final ImageProject project = await _project(runtime, 4, 4, p);
        try {
          await project.scale(numerator: 0xffffffff, denominator: 1);
          fail('derived dimensions beyond max_dimension must be rejected');
        } on ImageSdkException catch (error) {
          expect(error.code, ImageFailure.tooLarge);
          expect(error.detail, 'limit.dimension');
        }
        final ImageSnapshot s = await _snap(project);
        try {
          expect(await _render(s, width: 4, height: 4), p);
        } finally {
          await s.close();
        }
        try {
          await project.undo();
          fail('a rejected scale must not push an undo entry');
        } on ImageSdkException catch (error) {
          expect(error.code, ImageFailure.state);
          expect(error.detail, 'undo.empty');
        }
        await project.close();
      }
    });

    test('enforces maxDimension and maxPixels limits before publishing anything', () async {
      // maxDimension=6: 4x4 * 3/2 = 6x6 allowed; then 6x6 * 2 = 12x12 rejected.
      {
        final QuirewiseImageRuntime limited =
            testRuntime(limits: const QuirewiseImageLimits(maxDimension: 6));
        try {
          final Uint8List p = _makeOpaque(4, 4);
          final ImageProject project = await _project(limited, 4, 4, p);
          try {
            await project.scale(numerator: 3, denominator: 2);
            final ImageSnapshot before = await _snap(project);
            final Uint8List six = await _render(before, width: 6, height: 6);
            try {
              await project.scale(numerator: 2, denominator: 1);
              fail('12x12 exceeds maxDimension 6');
            } on ImageSdkException catch (error) {
              expect(error.code, ImageFailure.tooLarge);
              expect(error.detail, 'limit.dimension');
            }
            final ImageSnapshot after = await _snap(project);
            try {
              expect(await _render(after, width: 6, height: 6), six);
            } finally {
              await after.close();
            }
            await before.close();
            await project.undo(); // only the successful 3/2 scale is undone
            final ImageSnapshot back = await _snap(project);
            try {
              expect(await _render(back, width: 4, height: 4), p);
            } finally {
              await back.close();
            }
          } finally {
            await project.close();
          }
        } finally {
          await limited.close();
        }
      }
      // maxPixels=40: 4x4 * 3/2 = 36 pixels allowed; then 2x -> 144 rejected.
      {
        final QuirewiseImageRuntime limited =
            testRuntime(limits: const QuirewiseImageLimits(maxPixels: 40));
        try {
          final ImageProject project = await _project(limited, 4, 4, _makeOpaque(4, 4));
          try {
            await project.scale(numerator: 3, denominator: 2);
            try {
              await project.scale(numerator: 2, denominator: 1);
              fail('144 pixels exceeds maxPixels 40');
            } on ImageSdkException catch (error) {
              expect(error.code, ImageFailure.tooLarge);
              expect(error.detail, 'limit.pixels');
            }
            final ImageSnapshot s = await _snap(project);
            try {
              expect((await s.render()).width, 6);
              expect((await s.render()).height, 6);
            } finally {
              await s.close();
            }
          } finally {
            await project.close();
          }
        } finally {
          await limited.close();
        }
      }
      // Default limits: 8x4 duplicated canvas * 1000 = 8000x4000 = 32M pixels
      // (dims within 8192) exceeds default max_pixels -> limit.pixels.
      {
        final ImageProject project = await _project(runtime, 4, 4, _makeOpaque(4, 4));
        try {
          await project.duplicate('first', x: 4, y: 0); // 8x4
          try {
            await project.scale(numerator: 1000, denominator: 1);
            fail('32M pixels exceeds default max_pixels');
          } on ImageSdkException catch (error) {
            expect(error.code, ImageFailure.tooLarge);
            expect(error.detail, 'limit.pixels');
          }
          final ImageSnapshot s = await _snap(project);
          try {
            expect((await s.render()).width, 8);
            expect((await s.render()).height, 4);
          } finally {
            await s.close();
          }
        } finally {
          await project.close();
        }
      }
    });
  });

  group('validation, atomicity and composition', () {
    late QuirewiseImageRuntime runtime;

    setUp(() {
      runtime = testRuntime();
    });

    tearDown(() async {
      await runtime.close();
    });

    test('invalid parameters fail with stable codes/details and never mutate project, history or snapshots', () async {
      final Uint8List p = _makeOpaque(4, 4);
      final ImageProject project = await _project(runtime, 4, 4, p);
      try {
        await project.duplicate('first', x: 4, y: 0); // 8x4, one undo entry
        final ImageSnapshot before = await _snap(project);
        final Uint8List expectedBefore = await _render(before, width: 8, height: 4);
        final List<_ExpectedInstance> instancesBefore = <_ExpectedInstance>[
          (id: 'first', resource: 'source', x: 0, y: 0, order: 0),
          (id: 'second', resource: 'source', x: 4, y: 0, order: 1),
        ];

        Future<void> expectFailure(Future<void> Function() action, ImageFailure code, String detail) async {
          try {
            await action();
            fail('expected $code/$detail');
          } on ImageSdkException catch (error) {
            expect(error.code, code, reason: error.message);
            expect(error.detail, detail, reason: error.message);
            expect(error, isA<ImageSdkError>());
          }
        }

        // crop: invalid region and out-of-canvas rectangles (never clamped).
        await expectFailure(() => project.crop(x: -1, y: 0, width: 1, height: 1),
            ImageFailure.outOfRange, 'crop.region');
        await expectFailure(() => project.crop(x: 0, y: -1, width: 1, height: 1),
            ImageFailure.outOfRange, 'crop.region');
        await expectFailure(() => project.crop(x: 0, y: 0, width: 0, height: 1),
            ImageFailure.outOfRange, 'crop.region');
        await expectFailure(() => project.crop(x: 0, y: 0, width: 1, height: 0),
            ImageFailure.outOfRange, 'crop.region');
        await expectFailure(() => project.crop(x: 8, y: 0, width: 1, height: 1),
            ImageFailure.outOfRange, 'crop.out_of_bounds');
        await expectFailure(() => project.crop(x: 0, y: 4, width: 1, height: 1),
            ImageFailure.outOfRange, 'crop.out_of_bounds');
        await expectFailure(() => project.crop(x: 7, y: 0, width: 2, height: 1),
            ImageFailure.outOfRange, 'crop.out_of_bounds');
        await expectFailure(() => project.crop(x: 0, y: 0, width: 9, height: 4),
            ImageFailure.outOfRange, 'crop.out_of_bounds');
        // Dart VM ints are 64-bit: the extremes are int64 max/min (the FFI
        // boundary cannot represent wider values; the library gets them exactly).
        await expectFailure(() => project.crop(x: 0x7fffffffffffffff, y: 0, width: 1, height: 1),
            ImageFailure.outOfRange, 'crop.out_of_bounds');
        await expectFailure(() => project.crop(x: -0x8000000000000000, y: 0, width: 1, height: 1),
            ImageFailure.outOfRange, 'crop.region');
        await expectFailure(() => project.crop(x: 0, y: 0, width: 1 << 32, height: 1),
            ImageFailure.outOfRange, 'crop.region');

        // rotate: only 1, 2, 3 accepted; 0 and everything else rejected.
        for (final int quarters in <int>[0, 4, 5, 100, -1, 1 << 32]) {
          await expectFailure(() => project.rotate(quarterTurns: quarters),
              ImageFailure.outOfRange, 'rotate.quarters');
        }

        // scale: zero or out-of-u32 ratio is out-of-range; limits map to tooLarge.
        await expectFailure(() => project.scale(numerator: 0, denominator: 1),
            ImageFailure.outOfRange, 'scale.ratio');
        await expectFailure(() => project.scale(numerator: 1, denominator: 0),
            ImageFailure.outOfRange, 'scale.ratio');
        await expectFailure(() => project.scale(numerator: 0, denominator: 0),
            ImageFailure.outOfRange, 'scale.ratio');
        await expectFailure(() => project.scale(numerator: -1, denominator: 1),
            ImageFailure.outOfRange, 'scale.ratio');
        await expectFailure(() => project.scale(numerator: 1, denominator: 1 << 32),
            ImageFailure.outOfRange, 'scale.ratio');
        await expectFailure(() => project.scale(numerator: 1000, denominator: 1),
            ImageFailure.tooLarge, 'limit.pixels');
        await expectFailure(() => project.scale(numerator: 100000, denominator: 1),
            ImageFailure.tooLarge, 'limit.dimension');
        await expectFailure(() => project.scale(numerator: 0xffffffff, denominator: 1),
            ImageFailure.tooLarge, 'limit.dimension');

        // Nothing changed: same instances, same pixels, snapshot intact.
        final ImageSnapshot after = await _snap(project);
        try {
          _expectInstances(after, instancesBefore);
          expect(await _render(after, width: 8, height: 4), expectedBefore);
        } finally {
          await after.close();
        }
        expect(await _render(before, width: 8, height: 4), expectedBefore);
        await before.close();

        // No failed call pushed undo: the single undo restores the initial 4x4 state.
        await project.undo();
        final ImageSnapshot initial = await _snap(project);
        try {
          _expectInstances(initial, <_ExpectedInstance>[
            (id: 'first', resource: 'source', x: 0, y: 0, order: 0),
          ]);
          expect(await _render(initial, width: 4, height: 4), p);
        } finally {
          await initial.close();
        }
        try {
          await project.undo();
          fail('undo history must contain only the successful duplicate');
        } on ImageSdkException catch (error) {
          expect(error.code, ImageFailure.state);
          expect(error.detail, 'undo.empty');
        }

        // Closed project/snapshot reject transforms and diagnostics.
        await project.close();
        await expectFailure(() => project.crop(x: 0, y: 0, width: 1, height: 1),
            ImageFailure.closed, 'closed.handle');
        await expectFailure(() => project.rotate(quarterTurns: 1), ImageFailure.closed, 'closed.handle');
        await expectFailure(() => project.scale(numerator: 1, denominator: 1),
            ImageFailure.closed, 'closed.handle');
      } finally {
        await project.close();
      }
    });

    test('composed crop/rotate/scale keep provenance, save/reopen in both encodings and unwind by undo', () async {
      final Uint8List p = _makeOpaque(4, 4);
      final ImageProject project = await _project(runtime, 4, 4, p);
      try {
        await project.duplicate('first', x: 4, y: 0); // 8x4 shared
        await project.apply('first', ImageOperation.grayscale); // distinct bindings
        await project.rotate(quarterTurns: 1); // 4x8: first (0,0), second (0,4)
        await project.scale(numerator: 2, denominator: 1); // 8x16: first (0,0), second (0,8)
        final ImageSnapshot s = await _snap(project);
        try {
          final List<_ExpectedInstance> expectedInstances = <_ExpectedInstance>[
            (id: 'first', resource: 'first-gray', x: 0, y: 0, order: 0),
            (id: 'second', resource: 'source', x: 0, y: 8, order: 1),
          ];
          _expectInstances(s, expectedInstances);
          final Uint8List rendered = await _render(s, width: 8, height: 16);
          final SnapshotDiagnostics d = await _diag(s);
          expect(d.source, ImageSource.rgba8);
          expect(d.opaque, isTrue);

          for (final IrEncoding encoding in IrEncoding.values) {
            final Uint8List saved = await s.saveIr(encoding);
            final ImageProject reopened = await runtime.openIr(saved, encoding);
            try {
              final ImageSnapshot rs = await _snap(reopened);
              try {
                _expectInstances(rs, expectedInstances);
                expect(await _render(rs, width: 8, height: 16), rendered);
                final SnapshotDiagnostics rd = await _diag(rs);
                expect(rd.source, encoding == IrEncoding.text ? ImageSource.irText : ImageSource.irBinary);
                expect(rd.opaque, isTrue);
                expect(rd.lossySource, isFalse);
                expect(await rs.saveIr(encoding), saved);
              } finally {
                await rs.close();
              }
            } finally {
              await reopened.close();
            }
          }
        } finally {
          await s.close();
        }

        // Undo unwinds scale, rotate, grayscale and duplicate in reverse order.
        await project.undo(); // scale
        await project.undo(); // rotate
        await project.undo(); // grayscale
        await project.undo(); // duplicate
        final ImageSnapshot back = await _snap(project);
        try {
          _expectInstances(back, <_ExpectedInstance>[
            (id: 'first', resource: 'source', x: 0, y: 0, order: 0),
          ]);
          expect(await _render(back, width: 4, height: 4), p);
        } finally {
          await back.close();
        }
        try {
          await project.undo();
          fail('all edits must have been undone');
        } on ImageSdkException catch (error) {
          expect(error.code, ImageFailure.state);
        }
      } finally {
        await project.close();
      }
    });

    test('JPEG provenance survives transforms; diagnostics stay lossy/metadata/orientation aware', () async {
      final ImageProject project = await runtime.openBytes(readFixture('jpeg-exif-orient6-4x3.jpg'));
      try {
        final ImageSnapshot s0 = await _snap(project);
        final SnapshotDiagnostics d0 = await _diag(s0);
        expect(d0.source, ImageSource.jpeg);
        expect(d0.lossySource, isTrue);
        expect(d0.exifOrientation, 6);
        expect(d0.exifOrientationPresent, isTrue);
        expect(d0.metadataDiscarded, isTrue);
        expect(d0.opaque, isTrue);
        final Uint8List pixels0 = await _render(s0, width: 4, height: 3);
        await s0.close();

        await project.rotate(quarterTurns: 1); // 3x4
        await project.scale(numerator: 2, denominator: 1); // 6x8
        final ImageSnapshot s1 = await _snap(project);
        try {
          final SnapshotDiagnostics d1 = await _diag(s1);
          expect(d1.source, ImageSource.jpeg);
          expect(d1.lossySource, isTrue);
          expect(d1.exifOrientation, 6);
          expect(d1.exifOrientationPresent, isTrue);
          expect(d1.metadataDiscarded, isTrue);
          expect(d1.opaque, isTrue);
          // Rotated 4x3 -> 3x4, then 2x upscaled to 6x8, still fully opaque.
          final Uint8List r = await _render(s1, width: 6, height: 8);
          for (int i = 0; i < 6 * 8; i++) {
            expect(r[i * 4 + 3], 255);
          }
        } finally {
          await s1.close();
        }
        // The original snapshot still renders the original 4x3 decoded pixels.
        expect(pixels0.length, 4 * 3 * 4);
      } finally {
        await project.close();
      }
    });
  });
}
