import 'dart:math' as math;

import 'package:flutter/widgets.dart';
import 'package:prism_ui/prism_ui.dart';

class PomodoroRing extends StatelessWidget {
  const PomodoroRing({
    super.key,
    required this.progress,
    required this.isBreak,
    required this.isRunning,
    this.size = 92,
  });

  final double progress;
  final bool isBreak;
  final bool isRunning;
  final double size;

  @override
  Widget build(BuildContext context) {
    final cs = context.colorScheme;
    final activeColor = isBreak ? cs.success : cs.primary;
    final clamped = progress.clamp(0.0, 1.0);
    return SizedBox(
      width: size,
      height: size,
      child: TweenAnimationBuilder<double>(
        tween: Tween<double>(end: clamped),
        duration: const Duration(milliseconds: 420),
        curve: Curves.easeOutCubic,
        builder: (context, animProgress, _) => Stack(
          alignment: Alignment.center,
          children: [
            CustomPaint(
              size: Size.square(size),
              painter: _FocusRingPainter(
                progress: animProgress,
                trackColor: cs.onSurface.withValues(alpha: 0.11),
                activeColor: activeColor,
                glow: isRunning,
              ),
            ),
            AnimatedDefaultTextStyle(
              duration: const Duration(milliseconds: 220),
              style: AppTextStyle.caption1
                  .of(context, emphasized: true)
                  .copyWith(color: activeColor, letterSpacing: 0.5),
              child: Text(isBreak ? '休息' : '专注'),
            ),
          ],
        ),
      ),
    );
  }
}

class _FocusRingPainter extends CustomPainter {
  const _FocusRingPainter({
    required this.progress,
    required this.trackColor,
    required this.activeColor,
    required this.glow,
  });

  final double progress;
  final Color trackColor;
  final Color activeColor;
  final bool glow;

  @override
  void paint(Canvas canvas, Size size) {
    final center = Offset(size.width / 2, size.height / 2);
    final radius = (size.shortestSide - 12) / 2;
    const strokeW = 6.5;

    // Subtle glass rim background
    canvas.drawCircle(
      center,
      radius,
      Paint()
        ..color = trackColor
        ..style = PaintingStyle.stroke
        ..strokeWidth = strokeW,
    );

    if (progress <= 0.001) return;
    final rect = Rect.fromCircle(center: center, radius: radius);
    const startAngle = -math.pi / 2;
    final sweep = 2 * math.pi * progress;

    if (glow) {
      canvas.drawArc(
        rect,
        startAngle,
        sweep,
        false,
        Paint()
          ..color = activeColor.withValues(alpha: 0.34)
          ..style = PaintingStyle.stroke
          ..strokeWidth = strokeW + 7
          ..strokeCap = StrokeCap.round
          ..maskFilter = const MaskFilter.blur(BlurStyle.normal, 6),
      );
    }

    canvas.drawArc(
      rect,
      startAngle,
      sweep,
      false,
      Paint()
        ..color = activeColor
        ..style = PaintingStyle.stroke
        ..strokeWidth = strokeW
        ..strokeCap = StrokeCap.round,
    );

    // Specular tip bead at the leading edge of the progress arc
    final tipAngle = startAngle + sweep;
    final tip = Offset(
      center.dx + math.cos(tipAngle) * radius,
      center.dy + math.sin(tipAngle) * radius,
    );
    canvas.drawCircle(
      tip,
      2.1,
      Paint()..color = const Color(0xCCFFFFFF),
    );
  }

  @override
  bool shouldRepaint(covariant _FocusRingPainter old) =>
      old.progress != progress ||
      old.activeColor != activeColor ||
      old.trackColor != trackColor ||
      old.glow != glow;
}
