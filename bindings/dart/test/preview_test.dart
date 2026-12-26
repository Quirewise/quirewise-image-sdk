import 'package:quirewise_image/quirewise_image.dart';
import 'package:test/test.dart';

import 'support.dart';

void main() {
  test('indexed preview and canvas regions retain straight alpha', () async {
    final QuirewiseImage runtime = testRuntime();
    addTearDown(runtime.close);
    final input = readFixture('transparent-2x2.png');
    final preview = await runtime.openPreview(input, cacheBytes: 16);
    final project = await runtime.openBytes(input);
    final snapshot = await project.snapshot();
    input.fillRange(0, input.length, 0);
    expect(preview.count, 1);
    final full = await preview.read(0);
    expect(full.rgba, (await snapshot.render()).rgba);
    final crop = await preview.read(0, region: (x: 1, y: 0, width: 1, height: 2));
    expect(crop.rgba, [0, 255, 0, 64, 10, 20, 30, 255]);
    final region = await snapshot.renderRegion(x: 1, y: 0, width: 1, height: 2);
    expect(region.rgba, crop.rgba);
    await expectLater(preview.read(-1), throwsRangeError);
    await expectLater(preview.read(1), throwsRangeError);
    await expectLater(
        snapshot.renderRegion(x: 1 << 32, y: 0, width: 1, height: 1),
        throwsRangeError);
    await preview.close();
    await preview.close();
    await expectLater(preview.read(0), throwsA(isA<ImageSdkError>()));
    expect(full.rgba.first, 255);
  });

  test('display frame selection and context cleanup', () async {
    final QuirewiseImage runtime = testRuntime();
    addTearDown(runtime.close);
    final preview = await runtime.openPreview(readFixture('animated-2x2.apng'));
    expect(preview.count, 2);
    expect((await preview.timing(1)).delayMs, greaterThan(0));
    expect((await preview.read(1)).rgba, isNot((await preview.read(0)).rgba));
    await runtime.close();
    expect(preview.isClosed, isTrue);
    await preview.close();
  });
}
