import 'dart:math' as math;

import 'package:flutter/services.dart';
import 'package:flutter/widgets.dart';
import 'package:prism_ui/icons/icons.dart';
import 'package:prism_ui/prism_ui.dart';

import '../core/icons/app_glyphs.dart';

/// Editorial Bento card following FlClash's tone-stepped `SurfaceScope`
/// hierarchy with optional ambient radial glow and crisp hairline sheen.
class SectionCard extends StatelessWidget {
  const SectionCard({
    super.key,
    required this.child,
    this.padding = const EdgeInsets.all(16),
    this.radius = AppCorner.xl,
    this.fill,
    this.glowColor,
    this.glowAlignment = Alignment.topRight,
  });

  final Widget child;
  final EdgeInsetsGeometry padding;
  final double radius;
  final Color? fill;
  final Color? glowColor;
  final Alignment glowAlignment;

  @override
  Widget build(BuildContext context) {
    final cs = context.colorScheme;
    final dark = cs.brightness == Brightness.dark;
    final level = context.raisedSurfaceLevel;
    final bg = fill ?? level.colorOf(cs);

    Widget content = SurfaceScope(
      level: level,
      child: Padding(padding: padding, child: child),
    );

    if (glowColor != null) {
      content = DecoratedBox(
        decoration: BoxDecoration(
          gradient: RadialGradient(
            center: glowAlignment,
            radius: 1.15,
            colors: [
              glowColor!.withValues(alpha: dark ? 0.16 : 0.12),
              glowColor!.withValues(alpha: 0.0),
            ],
          ),
        ),
        child: content,
      );
    }

    return ClipRSuperellipse(
      borderRadius: AppRadius.all(radius),
      child: DecoratedBox(
        decoration: ShapeDecoration(
          color: bg,
          shape: RoundedSuperellipseBorder(
            borderRadius: AppRadius.all(radius),
            side: BorderSide(
              color: (dark ? Colors.white : Colors.black).withValues(
                alpha: dark ? 0.065 : 0.045,
              ),
              width: 0.75,
            ),
          ),
        ),
        child: content,
      ),
    );
  }
}

/// FlClash / iOS 27 inset-grouped container: single card surface with subtle
/// hairline dividers between rows instead of nested boxes.
class GroupedSection extends StatelessWidget {
  const GroupedSection({
    super.key,
    required this.children,
    this.radius = AppCorner.xl,
  });

  final List<Widget> children;
  final double radius;

  @override
  Widget build(BuildContext context) {
    final cs = context.colorScheme;
    final dark = cs.brightness == Brightness.dark;
    final dividerColor = cs.onSurface.withValues(alpha: dark ? 0.08 : 0.07);
    return SectionCard(
      padding: EdgeInsets.zero,
      radius: radius,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          for (var i = 0; i < children.length; i++) ...[
            children[i],
            if (i < children.length - 1)
              Padding(
                padding: const EdgeInsets.only(left: 16),
                child: SizedBox(
                  height: 0.6,
                  child: ColoredBox(color: dividerColor),
                ),
              ),
          ],
        ],
      ),
    );
  }
}

class SectionHeader extends StatelessWidget {
  const SectionHeader({
    super.key,
    required this.title,
    this.glyph,
    this.glyphColor,
    this.trailing,
  });

  final String title;
  final Glyph? glyph;
  final Color? glyphColor;
  final Widget? trailing;

  @override
  Widget build(BuildContext context) {
    final cs = context.colorScheme;
    return Row(
      children: [
        if (glyph != null) ...[
          GlyphIcon(glyph!, size: 17, color: glyphColor ?? cs.primary),
          const SizedBox(width: 7),
        ],
        Expanded(
          child: Text(
            title,
            style: AppTextStyle.callout
                .of(context, emphasized: true)
                .copyWith(color: cs.onSurface),
            maxLines: 1,
            overflow: TextOverflow.ellipsis,
          ),
        ),
        ?trailing,
      ],
    );
  }
}

class MetricTile extends StatelessWidget {
  const MetricTile({
    super.key,
    required this.label,
    required this.value,
    this.valueColor,
    this.glyph,
  });

  final String label;
  final String value;
  final Color? valueColor;
  final Glyph? glyph;

  @override
  Widget build(BuildContext context) {
    final cs = context.colorScheme;
    final level = context.raisedSurfaceLevel;
    return DecoratedBox(
      decoration: ShapeDecoration(
        color: level.colorOf(cs),
        shape: AppShape.md,
      ),
      child: Padding(
        padding: const EdgeInsets.symmetric(horizontal: 11, vertical: 9),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Row(
              mainAxisSize: MainAxisSize.min,
              children: [
                if (glyph != null) ...[
                  GlyphIcon(glyph!, size: 12, color: cs.onSurfaceVariant),
                  const SizedBox(width: 4),
                ],
                Flexible(
                  child: Text(
                    label,
                    style: AppTextStyle.caption2
                        .of(context, emphasized: true)
                        .copyWith(color: cs.onSurfaceVariant),
                    maxLines: 1,
                    overflow: TextOverflow.ellipsis,
                  ),
                ),
              ],
            ),
            const SizedBox(height: 3),
            FittedBox(
              fit: BoxFit.scaleDown,
              alignment: Alignment.centerLeft,
              child: Text(
                value,
                style: AppTextStyle.subheadline
                    .of(context, emphasized: true)
                    .copyWith(
                      color: valueColor ?? cs.onSurface,
                      fontFeatures: const [FontFeature.tabularFigures()],
                    ),
                maxLines: 1,
              ),
            ),
          ],
        ),
      ),
    );
  }
}

class PillBadge extends StatelessWidget {
  const PillBadge({
    super.key,
    required this.label,
    this.backgroundColor,
    this.foregroundColor,
    this.dotColor,
  });

  final String label;
  final Color? backgroundColor;
  final Color? foregroundColor;
  final Color? dotColor;

  @override
  Widget build(BuildContext context) {
    final cs = context.colorScheme;
    final bg = backgroundColor ?? context.raisedSurfaceLevel.colorOf(cs);
    final fg = foregroundColor ?? cs.onSurfaceVariant;
    return DecoratedBox(
      decoration: ShapeDecoration(color: bg, shape: AppShape.full),
      child: Padding(
        padding: const EdgeInsets.symmetric(horizontal: 9, vertical: 4),
        child: Row(
          mainAxisSize: MainAxisSize.min,
          children: [
            if (dotColor != null) ...[
              Container(
                width: 6,
                height: 6,
                decoration: BoxDecoration(
                  color: dotColor,
                  shape: BoxShape.circle,
                ),
              ),
              const SizedBox(width: 5),
            ],
            Text(
              label,
              style: AppTextStyle.caption2
                  .of(context, emphasized: true)
                  .copyWith(
                    color: fg,
                    fontFeatures: const [FontFeature.tabularFigures()],
                  ),
            ),
          ],
        ),
      ),
    );
  }
}

/// Elastic tactile tile with `prism_ui`'s rubber-band `ElasticPress` swell and
/// subtle haptic feedback.
class ChoiceTile extends StatelessWidget {
  const ChoiceTile({
    super.key,
    required this.label,
    this.glyph,
    this.selected = false,
    required this.onPressed,
    this.compact = false,
  });

  final String label;
  final Glyph? glyph;
  final bool selected;
  final VoidCallback onPressed;
  final bool compact;

  @override
  Widget build(BuildContext context) {
    final cs = context.colorScheme;
    final fg = selected ? cs.onPrimary : cs.onSurface;
    return ElasticPress(
      child: Card(
        isSelected: selected,
        fillsSelection: true,
        radius: AppCorner.md,
        padding: EdgeInsets.symmetric(
          horizontal: 8,
          vertical: compact ? 9 : 11,
        ),
        onPressed: () {
          HapticFeedback.selectionClick();
          onPressed();
        },
        child: Column(
          mainAxisSize: MainAxisSize.min,
          mainAxisAlignment: MainAxisAlignment.center,
          children: [
            if (glyph != null) ...[
              GlyphIcon(
                glyph!,
                size: 18,
                color: selected ? cs.onPrimary : cs.primary,
              ),
              const SizedBox(height: 5),
            ],
            Text(
              label,
              textAlign: TextAlign.center,
              maxLines: 1,
              overflow: TextOverflow.ellipsis,
              style: AppTextStyle.caption1
                  .of(context, emphasized: true)
                  .copyWith(color: fg),
            ),
          ],
        ),
      ),
    );
  }
}

class SmallActionButton extends StatelessWidget {
  const SmallActionButton({
    super.key,
    this.label,
    this.glyph,
    this.primary = false,
    this.destructive = false,
    this.glass = false,
    this.onPressed,
  });

  final String? label;
  final Glyph? glyph;
  final bool primary;
  final bool destructive;
  final bool glass;
  final VoidCallback? onPressed;

  @override
  Widget build(BuildContext context) {
    final cs = context.colorScheme;
    final useGlass = glass && LiquidGlassScope.of(context);
    final bg = useGlass
        ? Colors.transparent
        : destructive
        ? cs.errorContainer
        : primary
        ? cs.primary
        : context.raisedSurfaceLevel.colorOf(cs);
    final fg = useGlass
        ? cs.onSurface
        : destructive
        ? cs.onErrorContainer
        : primary
        ? cs.onPrimary
        : cs.onSurface;

    Widget btn = PressSurface(
      fill: bg,
      shape: AppShape.full,
      padding: EdgeInsets.symmetric(
        horizontal: label == null ? 9 : 12,
        vertical: 7,
      ),
      minimum: const BoxConstraints(minWidth: 34, minHeight: 34),
      tapTarget: const Size.square(40),
      onPressed: onPressed == null
          ? null
          : () {
              HapticFeedback.selectionClick();
              onPressed!();
            },
      child: Row(
        mainAxisSize: MainAxisSize.min,
        mainAxisAlignment: MainAxisAlignment.center,
        children: [
          if (glyph != null) GlyphIcon(glyph!, size: 15, color: fg),
          if (glyph != null && label != null) const SizedBox(width: 5),
          if (label != null)
            Text(
              label!,
              style: AppTextStyle.caption1
                  .of(context, emphasized: true)
                  .copyWith(color: fg),
            ),
        ],
      ),
    );

    if (useGlass) {
      btn = LiquidGlass(
        style: LiquidGlassStyle.regular(cs),
        borderRadius: AppRadius.full,
        child: btn,
      );
    }

    return ElasticPress(enabled: onPressed != null, child: btn);
  }
}

/// Animated live status pulse dot (used for online status & running Pomodoro).
class PulsingDot extends StatefulWidget {
  const PulsingDot({
    super.key,
    required this.color,
    this.active = true,
    this.size = 7,
  });

  final Color color;
  final bool active;
  final double size;

  @override
  State<PulsingDot> createState() => _PulsingDotState();
}

class _PulsingDotState extends State<PulsingDot>
    with SingleTickerProviderStateMixin {
  late final AnimationController _ctrl = AnimationController(
    vsync: this,
    duration: const Duration(milliseconds: 1600),
  );

  @override
  void initState() {
    super.initState();
    if (widget.active) _ctrl.repeat(reverse: true);
  }

  @override
  void didUpdateWidget(covariant PulsingDot oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (widget.active != oldWidget.active) {
      if (widget.active) {
        _ctrl.repeat(reverse: true);
      } else {
        _ctrl.stop();
        _ctrl.value = 0;
      }
    }
  }

  @override
  void dispose() {
    _ctrl.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    return RepaintBoundary(
      child: AnimatedBuilder(
        animation: _ctrl,
        builder: (_, _) {
          final glow = widget.active ? 0.18 + 0.32 * _ctrl.value : 0.0;
          return Container(
            width: widget.size,
            height: widget.size,
            decoration: BoxDecoration(
              color: widget.color,
              shape: BoxShape.circle,
              boxShadow: glow > 0
                  ? [
                      BoxShadow(
                        color: widget.color.withValues(alpha: glow),
                        blurRadius: 6 + 4 * _ctrl.value,
                        spreadRadius: 1.5 * _ctrl.value,
                      ),
                    ]
                  : null,
            ),
          );
        },
      ),
    );
  }
}

/// iOS Control Center style tactile capsule brightness bar:
/// drag anywhere across the capsule with haptic steps and animated fill.
class LiquidBrightnessBar extends StatefulWidget {
  const LiquidBrightnessBar({
    super.key,
    required this.value,
    required this.onChanged,
    required this.onChangeEnd,
  });

  final int value; // 5..100
  final ValueChanged<int> onChanged;
  final ValueChanged<int> onChangeEnd;

  @override
  State<LiquidBrightnessBar> createState() => _LiquidBrightnessBarState();
}

class _LiquidBrightnessBarState extends State<LiquidBrightnessBar> {
  double? _dragFraction;
  int _lastHapticStep = -1;

  double get _fraction =>
      _dragFraction ?? ((widget.value - 5) / 95).clamp(0.0, 1.0);

  int _valueFromFraction(double f) => (5 + f.clamp(0.0, 1.0) * 95).round();

  void _update(double dx, double width) {
    if (width <= 0) return;
    final f = (dx / width).clamp(0.0, 1.0);
    final v = _valueFromFraction(f);
    final step = v ~/ 5;
    if (step != _lastHapticStep) {
      _lastHapticStep = step;
      HapticFeedback.selectionClick();
    }
    setState(() => _dragFraction = f);
    widget.onChanged(v);
  }

  void _commit() {
    final f = _dragFraction;
    if (f == null) return;
    final v = _valueFromFraction(f);
    setState(() => _dragFraction = null);
    widget.onChangeEnd(v);
  }

  @override
  Widget build(BuildContext context) {
    final cs = context.colorScheme;
    final dark = cs.brightness == Brightness.dark;
    final displayVal = _valueFromFraction(_fraction);
    final trackColor = context.raisedSurfaceLevel.colorOf(cs);
    final fillColor = cs.primary;
    final active = _dragFraction != null;

    return LayoutBuilder(
      builder: (context, constraints) {
        final w = constraints.maxWidth;
        return GestureDetector(
          behavior: HitTestBehavior.opaque,
          onTapDown: (d) => _update(d.localPosition.dx, w),
          onTapUp: (_) => _commit(),
          onHorizontalDragStart: (d) => _update(d.localPosition.dx, w),
          onHorizontalDragUpdate: (d) => _update(d.localPosition.dx, w),
          onHorizontalDragEnd: (_) => _commit(),
          onHorizontalDragCancel: _commit,
          child: AnimatedScale(
            scale: active ? 1.015 : 1.0,
            duration: const Duration(milliseconds: 160),
            curve: Curves.easeOutCubic,
            child: ClipRSuperellipse(
              borderRadius: AppRadius.all(AppCorner.lg),
              child: SizedBox(
                height: 48,
                child: Stack(
                  fit: StackFit.expand,
                  children: [
                    ColoredBox(color: trackColor),
                    FractionallySizedBox(
                      alignment: Alignment.centerLeft,
                      widthFactor: math.max(0.08, _fraction),
                      child: DecoratedBox(
                        decoration: BoxDecoration(
                          gradient: LinearGradient(
                            colors: [
                              fillColor.withValues(alpha: dark ? 0.78 : 0.85),
                              fillColor,
                            ],
                          ),
                        ),
                      ),
                    ),
                    Padding(
                      padding: const EdgeInsets.symmetric(horizontal: 14),
                      child: Row(
                        children: [
                          GlyphIcon(
                            AppGlyphs.sun,
                            size: 18,
                            color: _fraction > 0.16 ? cs.onPrimary : cs.primary,
                          ),
                          const SizedBox(width: 8),
                          Text(
                            '亮度',
                            style: AppTextStyle.subheadline
                                .of(context, emphasized: true)
                                .copyWith(
                                  color: _fraction > 0.24
                                      ? cs.onPrimary
                                      : cs.onSurface,
                                ),
                          ),
                          const Spacer(),
                          Text(
                            '$displayVal%',
                            style: AppTextStyle.headline
                                .of(context, emphasized: true)
                                .copyWith(
                                  color: _fraction > 0.82
                                      ? cs.onPrimary
                                      : cs.onSurface,
                                  fontFeatures: const [
                                    FontFeature.tabularFigures(),
                                  ],
                                ),
                          ),
                        ],
                      ),
                    ),
                  ],
                ),
              ),
            ),
          ),
        );
      },
    );
  }
}

/// Interactive optical preview lens for the Appearance panel: drag the floating
/// `LiquidGlass` capsule across a vibrant prism backdrop to feel Ultra vs
/// Standard refraction and chromatic dispersion live.
class GlassPreviewStrip extends StatefulWidget {
  const GlassPreviewStrip({super.key});

  @override
  State<GlassPreviewStrip> createState() => _GlassPreviewStripState();
}

class _GlassPreviewStripState extends State<GlassPreviewStrip> {
  double _alignX = 0.0;
  bool _dragging = false;

  @override
  Widget build(BuildContext context) {
    final cs = context.colorScheme;
    final glassOn = LiquidGlassScope.of(context);
    final quality = LiquidGlassScope.qualityOf(context);
    final label = !glassOn
        ? '纯色'
        : quality == LiquidGlassQuality.ultra
        ? '极光折射'
        : '标准折射';

    return LayoutBuilder(
      builder: (context, constraints) {
        final w = constraints.maxWidth;
        return GestureDetector(
          behavior: HitTestBehavior.opaque,
          onHorizontalDragStart: (_) => setState(() => _dragging = true),
          onHorizontalDragUpdate: (d) {
            final next = ((d.localPosition.dx / w) * 2 - 1).clamp(-0.85, 0.85);
            setState(() => _alignX = next);
          },
          onHorizontalDragEnd: (_) => setState(() => _dragging = false),
          onHorizontalDragCancel: () => setState(() => _dragging = false),
          child: ClipRSuperellipse(
            borderRadius: AppRadius.all(AppCorner.lg),
            child: SizedBox(
              height: 68,
              child: Stack(
                fit: StackFit.expand,
                children: [
                  DecoratedBox(
                    decoration: BoxDecoration(
                      gradient: LinearGradient(
                        begin: Alignment.topLeft,
                        end: Alignment.bottomRight,
                        colors: [
                          cs.primary,
                          cs.secondary,
                          cs.tertiary,
                        ],
                      ),
                    ),
                  ),
                  Row(
                    mainAxisAlignment: MainAxisAlignment.spaceEvenly,
                    children: [
                      for (final text in ['08:30', '25°', 'A', '42%'])
                        Text(
                          text,
                          style: AppTextStyle.title3
                              .of(context, emphasized: true)
                              .copyWith(
                                color: Colors.white.withValues(alpha: 0.72),
                                fontFeatures: const [
                                  FontFeature.tabularFigures(),
                                ],
                              ),
                        ),
                    ],
                  ),
                  AnimatedAlign(
                    alignment: Alignment(_alignX, 0),
                    duration: _dragging
                        ? Duration.zero
                        : const Duration(milliseconds: 360),
                    curve: Curves.easeOutBack,
                    child: AnimatedScale(
                      scale: _dragging ? 1.08 : 1.0,
                      duration: const Duration(milliseconds: 160),
                      child: SizedBox(
                        width: 118,
                        height: 44,
                        child: glassOn
                            ? LiquidGlass(
                                style: _dragging
                                    ? LiquidGlassStyle.lens(cs)
                                    : LiquidGlassStyle.regular(cs),
                                borderRadius: AppRadius.full,
                                shadows: menuShadows(cs, 0.5),
                                child: Center(
                                  child: Text(
                                    label,
                                    style: AppTextStyle.caption1
                                        .of(context, emphasized: true)
                                        .copyWith(color: cs.onSurface),
                                  ),
                                ),
                              )
                            : DecoratedBox(
                                decoration: ShapeDecoration(
                                  color: SurfaceLevel.floatingOf(cs).colorOf(cs),
                                  shape: AppShape.full,
                                ),
                                child: Center(
                                  child: Text(
                                    label,
                                    style: AppTextStyle.caption1
                                        .of(context, emphasized: true)
                                        .copyWith(color: cs.onSurface),
                                  ),
                                ),
                              ),
                      ),
                    ),
                  ),
                ],
              ),
            ),
          ),
        );
      },
    );
  }
}
