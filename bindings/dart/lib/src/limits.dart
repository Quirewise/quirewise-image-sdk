// Native context limits exposed as a Dart value object.
//
// Zero selects the native documented default (the constants below document
// those defaults and the ABI 1 hard ceilings).  Nonzero values may only make a
// limit stricter, up to the hard ceiling; a value above the ceiling is rejected
// by the native context constructor with a stable "options.<field>" detail.
import 'constants.dart';

/// Budgets for one [QuirewiseImageRuntime] (one native context).
///
/// The SDK validates dimensions, pixel counts, instance/resource counts, undo
/// depth and encoded/IR byte lengths before allocating.  Image's internal codec
/// buffers follow Image's own ceilings and are not separately metered here.
class QuirewiseImageLimits {
  const QuirewiseImageLimits({
    this.maxDimension = 0,
    this.maxInstances = 0,
    this.maxPixels = 0,
    this.maxEncodedBytes = 0,
    this.maxUndoDepth = 0,
  });

  /// Per-axis pixel limit for the canvas and every resource.  0 selects
  /// [qwiDefaultMaxDimension] (8192); the hard ceiling is
  /// [qwiHardMaxDimension] (32768).
  final int maxDimension;

  /// Maximum number of placements (and of resource objects) in a project.
  /// 0 selects [qwiDefaultMaxInstances] (64); ceiling
  /// [qwiHardMaxInstances] (4096).
  final int maxInstances;

  /// Maximum pixel count of one canvas/resource.  0 selects
  /// [qwiDefaultMaxPixels] (4096 * 4096); ceiling [qwiHardMaxPixels].
  final int maxPixels;

  /// Maximum accepted/emitted PNG, QWIR text and QWB binary byte length.
  /// 0 selects [qwiDefaultMaxEncodedBytes] (128 MiB); ceiling
  /// [qwiHardMaxEncodedBytes] (512 MiB).
  final int maxEncodedBytes;

  /// Number of previous states retained for undo.  0 selects
  /// [qwiDefaultMaxUndoDepth] (32); ceiling [qwiHardMaxUndoDepth] (256).
  final int maxUndoDepth;

  @override
  String toString() => 'QuirewiseImageLimits(maxDimension: $maxDimension, '
      'maxInstances: $maxInstances, maxPixels: $maxPixels, '
      'maxEncodedBytes: $maxEncodedBytes, maxUndoDepth: $maxUndoDepth)';
}
