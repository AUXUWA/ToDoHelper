import 'dart:math' as math;

import 'package:flutter/scheduler.dart';
import 'package:flutter/services.dart';
import 'package:flutter/widgets.dart';

enum IdleEyesState {
  normal,
  happy,
  syncing,
  thinking,
  error,
  sleepy,
  listening,
  focus,
}

enum IdleEyesVariant { badge, stage }

/// Procedural vector "idle eyes" mirroring firmware `components/idle_face`.
/// Renders smoothly at 60/120Hz via CustomPainter with expression cross-fades,
/// natural blinking, gaze wander, breathing, sparkles, Zzz props, and tap reactions.
class IdleEyes extends StatefulWidget {
  const IdleEyes({
    super.key,
    this.state = IdleEyesState.normal,
    this.variant = IdleEyesVariant.stage,
    this.color = const Color(0xFFFFFFFF),
    this.onTap,
  });

  final IdleEyesState state;
  final IdleEyesVariant variant;
  final Color color;
  final VoidCallback? onTap;

  @override
  State<IdleEyes> createState() => _IdleEyesState();
}

class _IdleEyesState extends State<IdleEyes> with SingleTickerProviderStateMixin {
  late final Ticker _ticker;
  late final _IdleEyesModel _model;
  final math.Random _rng = math.Random();
  Duration _lastElapsed = Duration.zero;
  double _time = 0;
  double _lastBadgeNotifyTime = -1;

  late _FaceParams _cur;
  double _nextBlink = 2.8;
  bool _blinking = false;
  double _blinkStart = 0;
  double _blinkDur = 0.16;
  double _blinkDepthL = 1;
  double _blinkDepthR = 1;

  double _pokeUntil = -1;
  double _pokeStart = -1;
  int _pokeKind = 0; // 0=wink, 1=giggle, 2=starry

  @override
  void initState() {
    super.initState();
    _cur = _faceOf(widget.state);
    _nextBlink = 2.2 + _rng.nextDouble() * 3.5;
    _model = _IdleEyesModel(
      face: _cur,
      variant: widget.variant,
      color: widget.color,
    );
    _ticker = createTicker(_tick)..start();
  }

  @override
  void didUpdateWidget(covariant IdleEyes oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (oldWidget.variant != widget.variant || oldWidget.color != widget.color) {
      _model.variant = widget.variant;
      _model.color = widget.color;
      _model.markDirty();
    }
    if (oldWidget.state != widget.state) {
      _lastBadgeNotifyTime = -1;
    }
  }

  void _tick(Duration elapsed) {
    final dt = ((elapsed - _lastElapsed).inMicroseconds / 1e6).clamp(0.0, 0.05);
    _lastElapsed = elapsed;
    _time += dt;

    final target = _faceOf(widget.state);
    final k = 1 - math.exp(-dt * 9.5);
    final prev = _cur;
    _cur = _cur.lerp(target, k);

    final suppressBlink =
        widget.state == IdleEyesState.happy ||
        widget.state == IdleEyesState.error ||
        widget.state == IdleEyesState.syncing;

    if (!suppressBlink) {
      if (!_blinking && _time >= _nextBlink) {
        _blinking = true;
        _blinkStart = _time;
        _blinkDur = 0.14 + _rng.nextDouble() * 0.07;
        _blinkDepthL = 1.0;
        _blinkDepthR = _rng.nextDouble() < 0.12 ? 0.82 : 1.0;
      } else if (_blinking && _time - _blinkStart >= _blinkDur) {
        _blinking = false;
        _nextBlink = _time + 2.4 + _rng.nextDouble() * 4.5;
      }
    } else {
      _blinking = false;
    }

    var blinkL = 0.0;
    var blinkR = 0.0;
    if (_blinking) {
      final p = ((_time - _blinkStart) / _blinkDur).clamp(0.0, 1.0);
      final curve = math.sin(p * math.pi);
      blinkL = curve * _blinkDepthL;
      blinkR = curve * _blinkDepthR;
    }

    var pokeSparkle = 0.0;
    var pokeWink = 0.0;
    var pokeBounce = 0.0;
    if (_time < _pokeUntil && _pokeStart >= 0) {
      final p = ((_time - _pokeStart) / (_pokeUntil - _pokeStart)).clamp(0.0, 1.0);
      final env = math.sin(p * math.pi);
      if (_pokeKind == 0) {
        pokeWink = env;
      } else if (_pokeKind == 1) {
        pokeBounce = math.sin(p * math.pi * 4) * env * 2.2;
      } else {
        pokeSparkle = env;
      }
    }

    // For top-bar badge variant in resting normal state (not blinking & settled),
    // throttle repaints to ~4 Hz so LiquidGlass doesn't resample at 60/120 Hz.
    if (widget.variant == IdleEyesVariant.badge &&
        widget.state == IdleEyesState.normal &&
        !_blinking &&
        _time >= _pokeUntil &&
        _cur.isCloseTo(prev) &&
        _cur.isCloseTo(target) &&
        _lastBadgeNotifyTime >= 0 &&
        (_time - _lastBadgeNotifyTime) < 0.25) {
      return;
    }
    _lastBadgeNotifyTime = _time;

    _model.update(
      time: _time,
      face: _cur,
      blinkL: math.max(blinkL, pokeWink),
      blinkR: blinkR,
      pokeSparkle: pokeSparkle,
      pokeBounce: pokeBounce,
    );
  }

  void _handleTap() {
    if (widget.variant == IdleEyesVariant.stage) {
      HapticFeedback.lightImpact();
      _pokeStart = _time;
      _pokeUntil = _time + 1.15;
      _pokeKind = (_pokeKind + 1) % 3;
      _model.markDirty();
    }
    widget.onTap?.call();
  }

  @override
  void dispose() {
    _ticker.dispose();
    _model.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final size = widget.variant == IdleEyesVariant.badge
        ? const Size(30, 30)
        : const Size(100, 46);

    final painted = RepaintBoundary(
      child: CustomPaint(
        size: size,
        painter: _IdleEyesPainter(_model),
      ),
    );
    if (widget.variant == IdleEyesVariant.stage || widget.onTap != null) {
      return GestureDetector(
        behavior: HitTestBehavior.opaque,
        onTap: _handleTap,
        child: painted,
      );
    }
    return painted;
  }
}

class _IdleEyesModel extends ChangeNotifier {
  _IdleEyesModel({
    required this.face,
    required this.variant,
    required this.color,
  });

  double time = 0;
  _FaceParams face;
  IdleEyesVariant variant;
  Color color;
  double blinkL = 0;
  double blinkR = 0;
  double pokeSparkle = 0;
  double pokeBounce = 0;

  void update({
    required double time,
    required _FaceParams face,
    required double blinkL,
    required double blinkR,
    required double pokeSparkle,
    required double pokeBounce,
  }) {
    this.time = time;
    this.face = face;
    this.blinkL = blinkL;
    this.blinkR = blinkR;
    this.pokeSparkle = pokeSparkle;
    this.pokeBounce = pokeBounce;
    notifyListeners();
  }

  void markDirty() => notifyListeners();
}

class _FaceParams {
  const _FaceParams({
    required this.open,
    required this.dx,
    required this.dy,
    required this.arc,
    required this.cross,
    required this.brow,
    required this.sparkle,
    required this.zzz,
    required this.syncMix,
  });

  final double open;
  final double dx;
  final double dy;
  final double arc;
  final double cross;
  final double brow;
  final double sparkle;
  final double zzz;
  final double syncMix;

  bool isCloseTo(_FaceParams b) =>
      (open - b.open).abs() < 0.005 &&
      (dx - b.dx).abs() < 0.005 &&
      (dy - b.dy).abs() < 0.005 &&
      (arc - b.arc).abs() < 0.005 &&
      (cross - b.cross).abs() < 0.005 &&
      (sparkle - b.sparkle).abs() < 0.005 &&
      (zzz - b.zzz).abs() < 0.005 &&
      (syncMix - b.syncMix).abs() < 0.005;

  _FaceParams lerp(_FaceParams b, double t) => _FaceParams(
    open: open + (b.open - open) * t,
    dx: dx + (b.dx - dx) * t,
    dy: dy + (b.dy - dy) * t,
    arc: arc + (b.arc - arc) * t,
    cross: cross + (b.cross - cross) * t,
    brow: brow + (b.brow - brow) * t,
    sparkle: sparkle + (b.sparkle - sparkle) * t,
    zzz: zzz + (b.zzz - zzz) * t,
    syncMix: syncMix + (b.syncMix - syncMix) * t,
  );
}

_FaceParams _faceOf(IdleEyesState s) => switch (s) {
  IdleEyesState.normal => const _FaceParams(
    open: 1, dx: 0, dy: 0, arc: 0, cross: 0, brow: 0, sparkle: 0, zzz: 0, syncMix: 0,
  ),
  IdleEyesState.happy => const _FaceParams(
    open: 0.6, dx: 0, dy: -0.18, arc: 1, cross: 0, brow: 0.35, sparkle: 0.9, zzz: 0, syncMix: 0,
  ),
  IdleEyesState.syncing => const _FaceParams(
    open: 1, dx: 0, dy: 0, arc: 0, cross: 0, brow: 0, sparkle: 0, zzz: 0, syncMix: 1,
  ),
  IdleEyesState.thinking => const _FaceParams(
    open: 0.92, dx: 0.38, dy: -0.52, arc: 0, cross: 0, brow: 0.55, sparkle: 0, zzz: 0, syncMix: 0,
  ),
  IdleEyesState.error => const _FaceParams(
    open: 0.95, dx: 0, dy: 0, arc: 0, cross: 1, brow: -0.6, sparkle: 0, zzz: 0, syncMix: 0,
  ),
  IdleEyesState.sleepy => const _FaceParams(
    open: 0.42, dx: 0, dy: 0.25, arc: 0, cross: 0, brow: -0.35, sparkle: 0, zzz: 1, syncMix: 0,
  ),
  IdleEyesState.listening => const _FaceParams(
    open: 1.12, dx: 0, dy: -0.12, arc: 0, cross: 0, brow: 0.22, sparkle: 0, zzz: 0, syncMix: 0,
  ),
  IdleEyesState.focus => const _FaceParams(
    open: 1.05, dx: 0.06, dy: -0.05, arc: 0, cross: 0, brow: 0.18, sparkle: 0, zzz: 0, syncMix: 0,
  ),
};

class _IdleEyesPainter extends CustomPainter {
  _IdleEyesPainter(this.model) : super(repaint: model);

  final _IdleEyesModel model;

  @override
  void paint(Canvas canvas, Size size) {
    final time = model.time;
    final face = model.face;
    final variant = model.variant;
    final color = model.color;
    final blinkL = model.blinkL;
    final blinkR = model.blinkR;
    final pokeSparkle = model.pokeSparkle;
    final pokeBounce = model.pokeBounce;

    final isStage = variant == IdleEyesVariant.stage;
    final cxL = size.width * (isStage ? 0.30 : 0.30);
    final cxR = size.width * (isStage ? 0.70 : 0.70);
    final breath = math.sin(time * 0.65) * (isStage ? 1.1 : 0.4);
    final cy = size.height * 0.52 + breath + pokeBounce;
    final rx = isStage ? 12.6 : 4.3;
    final ry = isStage ? 14.8 : 5.0;
    final strokeW = isStage ? 2.5 : 1.7;

    // Gentle Lissajous gaze wander
    final wanderX = math.sin(time * 0.73) * 0.28 + math.sin(time * 1.41) * 0.10;
    final wanderY = math.cos(time * 0.57) * 0.18;
    final syncX = face.syncMix * math.sin(time * 4.2) * 0.75;
    final gx = (face.dx + wanderX * (1 - face.syncMix) + syncX) * (isStage ? 4.0 : 1.4);
    final gy = (face.dy + wanderY * (1 - face.syncMix)) * (isStage ? 3.2 : 1.1);

    final fillPaint = Paint()
      ..color = color
      ..style = PaintingStyle.fill
      ..isAntiAlias = true;
    final strokePaint = Paint()
      ..color = color
      ..style = PaintingStyle.stroke
      ..strokeWidth = strokeW
      ..strokeCap = StrokeCap.round
      ..isAntiAlias = true;

    void drawEye(double cx, double blink) {
      final open = (face.open * (1 - blink)).clamp(0.06, 1.2);
      if (face.cross > 0.45) {
        final s = rx * 0.65;
        canvas.drawLine(Offset(cx - s, cy - s), Offset(cx + s, cy + s), strokePaint);
        canvas.drawLine(Offset(cx + s, cy - s), Offset(cx - s, cy + s), strokePaint);
        return;
      }
      if (face.arc > 0.45) {
        final path = Path()
          ..moveTo(cx - rx * 0.85, cy + ry * 0.12)
          ..quadraticBezierTo(cx, cy - ry * 0.78, cx + rx * 0.85, cy + ry * 0.12);
        canvas.drawPath(path, strokePaint..strokeWidth = strokeW * 1.15);
        return;
      }
      // Volume-preserving squash & stretch
      final h = ry * open;
      final w = rx * (1 + (1 - open.clamp(0.2, 1.0)) * 0.18);
      final rect = Rect.fromCenter(
        center: Offset(cx + gx, cy + gy),
        width: w * 2,
        height: math.max(strokeW, h * 2),
      );
      canvas.drawRRect(
        RRect.fromRectAndRadius(rect, Radius.circular(math.min(w, h))),
        fillPaint,
      );
      // Glossy specular dot on stage variant
      if (isStage && open > 0.35) {
        canvas.drawCircle(
          Offset(cx + gx - w * 0.3, cy + gy - h * 0.32),
          2.1,
          Paint()..color = const Color(0x55000000),
        );
      }
    }

    drawEye(cxL, blinkL);
    drawEye(cxR, blinkR);

    if (!isStage) return;

    // Sparkles for happy / starry poke
    final sp = math.max(face.sparkle, pokeSparkle);
    if (sp > 0.08) {
      final spPaint = Paint()
        ..color = color.withValues(alpha: sp.clamp(0, 1))
        ..strokeWidth = 1.6
        ..strokeCap = StrokeCap.round;
      for (final pt in [
        Offset(size.width * 0.12, size.height * 0.24),
        Offset(size.width * 0.88, size.height * 0.24),
      ]) {
        final pulse = 3.2 + math.sin(time * 6.5) * 1.1;
        canvas.drawLine(pt.translate(-pulse, 0), pt.translate(pulse, 0), spPaint);
        canvas.drawLine(pt.translate(0, -pulse), pt.translate(0, pulse), spPaint);
      }
    }

    // Floating Zzz for sleepy
    if (face.zzz > 0.2) {
      final zAlpha = (face.zzz * (0.65 + 0.35 * math.sin(time * 2.5))).clamp(0.0, 1.0);
      final tp = TextPainter(
        text: TextSpan(
          text: 'zZ',
          style: TextStyle(
            color: color.withValues(alpha: zAlpha),
            fontSize: 10,
            fontWeight: FontWeight.w700,
          ),
        ),
        textDirection: TextDirection.ltr,
      )..layout();
      tp.paint(
        canvas,
        Offset(size.width * 0.84, size.height * 0.14 - math.sin(time * 2) * 2),
      );
    }
  }

  @override
  bool shouldRepaint(covariant _IdleEyesPainter old) => old.model != model;
}
