import 'dart:ui' as ui;

import 'package:flutter/foundation.dart';

/// Frame-budget gate inspired by Orchestella Studio's `OpticalGlassFrameGate`.
///
/// Observes `SchedulerBinding` frame timings over rolling windows of 60 frames
/// (after a 6-frame warmup). If p90 frame time exceeds 1.25x budget or >2%
/// frames drop past 1.5x budget for [confirmationWindows] consecutive windows,
/// the gate steps glass quality down from Ultra -> Standard (or flags
/// downgraded) so low-end GPUs stay responsive without manual tweaking.
class OpticalGlassGatePolicy {
  const OpticalGlassGatePolicy._();

  static const int warmupFrames = 6;
  static const double p90BudgetFactor = 1.25;
  static const double droppedRatioLimit = 0.02;
  static const double droppedDurationFactor = 1.5;
  static const int sampleCount = 60;

  static double p90(List<double> samples) {
    if (samples.isEmpty) return 0.0;
    final sorted = List<double>.from(samples)..sort();
    final idx = ((sorted.length * 0.9).ceil() - 1).clamp(0, sorted.length - 1);
    return sorted[idx];
  }

  static OpticalGlassGateVerdict evaluate({
    required List<double> samples,
    required double frameBudgetMs,
  }) {
    final p90Ms = p90(samples);
    final droppedCutoff = frameBudgetMs * droppedDurationFactor;
    final droppedCount = samples.where((v) => v > droppedCutoff).length;
    final droppedRatio = samples.isEmpty ? 0.0 : droppedCount / samples.length;
    final downgraded =
        p90Ms > frameBudgetMs * p90BudgetFactor ||
        droppedRatio > droppedRatioLimit;
    return OpticalGlassGateVerdict(
      downgraded: downgraded,
      p90Ms: p90Ms,
      droppedRatio: droppedRatio,
      sampleCount: samples.length,
      frameBudgetMs: frameBudgetMs,
    );
  }
}

@immutable
class OpticalGlassGateVerdict {
  const OpticalGlassGateVerdict({
    required this.downgraded,
    required this.p90Ms,
    required this.droppedRatio,
    required this.sampleCount,
    required this.frameBudgetMs,
  });

  final bool downgraded;
  final double p90Ms;
  final double droppedRatio;
  final int sampleCount;
  final double frameBudgetMs;
}

class OpticalGlassFrameGate {
  OpticalGlassFrameGate({
    this.frameBudgetMs = 16.67,
    bool initialDowngraded = false,
    this.confirmationWindows = 3,
  }) : assert(confirmationWindows >= 1),
       _downgraded = initialDowngraded;

  final int confirmationWindows;
  final double frameBudgetMs;
  final List<double> _samples = <double>[];

  int _failedWindows = 0;
  int _warmupSeen = 0;
  bool _downgraded;
  OpticalGlassGateVerdict? _lastVerdict;

  bool get isDowngraded => _downgraded;
  OpticalGlassGateVerdict? get lastVerdict => _lastVerdict;

  OpticalGlassGateVerdict? onFrame(double frameDurationMs) {
    if (!frameDurationMs.isFinite || frameDurationMs <= 0) return null;
    if (_downgraded) return null;
    if (_warmupSeen < OpticalGlassGatePolicy.warmupFrames) {
      _warmupSeen++;
      return null;
    }
    _samples.add(frameDurationMs);
    if (_samples.length < OpticalGlassGatePolicy.sampleCount) {
      return null;
    }
    final verdict = OpticalGlassGatePolicy.evaluate(
      samples: _samples,
      frameBudgetMs: frameBudgetMs,
    );
    _samples.clear();
    _lastVerdict = verdict;
    _failedWindows = verdict.downgraded ? _failedWindows + 1 : 0;
    if (_failedWindows >= confirmationWindows) {
      _downgraded = true;
    }
    return verdict;
  }

  OpticalGlassGateVerdict? onFrameTimings(List<ui.FrameTiming> timings) {
    OpticalGlassGateVerdict? last;
    for (final timing in timings) {
      final buildUs = timing.buildDuration.inMicroseconds;
      final rasterUs = timing.rasterDuration.inMicroseconds;
      final worstMs = (buildUs > rasterUs ? buildUs : rasterUs) / 1000.0;
      final v = onFrame(worstMs);
      if (v != null) last = v;
    }
    return last;
  }

  void reset() {
    _failedWindows = 0;
    _warmupSeen = 0;
    _samples.clear();
    _downgraded = false;
    _lastVerdict = null;
  }
}
