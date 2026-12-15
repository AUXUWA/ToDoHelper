import 'dart:ui' as ui;

import 'package:flutter/scheduler.dart';
import 'package:flutter/widgets.dart';
import 'package:prism_ui/prism_ui.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'optical_glass_frame_gate.dart';

enum LiquidGlassMode {
  ultra('极光折射', '完整光学斜边折射 + RGB 色散 + 双层雾化'),
  standard('标准折射', '流畅光学折射，关闭边缘色散'),
  off('关闭玻璃', '纯色平面层级，最低 GPU 负载');

  const LiquidGlassMode(this.label, this.subtitle);

  final String label;
  final String subtitle;
}

class AccentPreset {
  const AccentPreset({
    required this.id,
    required this.label,
    required this.color,
  });

  final String id;
  final String label;
  final Color color;
}

const List<AccentPreset> kAccentPresets = [
  AccentPreset(id: 'glacier', label: '冰川蓝', color: Color(0xFF0A84FF)),
  AccentPreset(id: 'prism', label: '棱镜紫', color: Color(0xFF8B5CF6)),
  AccentPreset(id: 'emerald', label: '翡翠绿', color: Color(0xFF10B981)),
  AccentPreset(id: 'amber', label: '落日琥珀', color: Color(0xFFF59E0B)),
  AccentPreset(id: 'rose', label: '霓虹玫红', color: Color(0xFFF43F5E)),
  AccentPreset(id: 'mono', label: '极简黑白', color: Color(0xFF71717A)),
];

/// Manages FlClash's seeded theme (`ColorStyle`, `pureBlack`, `ThemeMode`)
/// combined with Orchestella Studio's `OpticalGlassFrameGate`.
class ThemeController extends ChangeNotifier {
  ThemeController({SharedPreferences? prefs}) : _prefs = prefs {
    _load();
  }

  static const _kThemeMode = 'th_theme_mode';
  static const _kPureBlack = 'th_pure_black';
  static const _kColorStyle = 'th_color_style';
  static const _kAccentId = 'th_accent_id';
  static const _kGlassMode = 'th_glass_mode';

  final SharedPreferences? _prefs;
  final OpticalGlassFrameGate _frameGate = OpticalGlassFrameGate(
    frameBudgetMs: 16.67,
    confirmationWindows: 3,
  );

  ThemeMode _themeMode = ThemeMode.dark;
  bool _pureBlack = false;
  ColorStyle _colorStyle = ColorStyle.vivid;
  String _accentId = 'glacier';
  LiquidGlassMode _glassMode = LiquidGlassMode.ultra;
  bool _preferStandardFromGate = false;
  bool _timingsAttached = false;

  ThemeMode get themeMode => _themeMode;
  bool get pureBlack => _pureBlack;
  ColorStyle get colorStyle => _colorStyle;
  String get accentId => _accentId;
  LiquidGlassMode get requestedGlassMode => _glassMode;
  bool get frameGateDowngraded => _frameGate.isDowngraded;
  bool get frameGateSteppedStandard => _preferStandardFromGate;
  OpticalGlassGateVerdict? get lastGateVerdict => _frameGate.lastVerdict;

  Color get seedColor => kAccentPresets
      .firstWhere(
        (p) => p.id == _accentId,
        orElse: () => kAccentPresets.first,
      )
      .color;

  /// Effective `prism_ui` quality passed into `PrismApp.liquidGlass`.
  LiquidGlassQuality? get effectiveLiquidGlass {
    if (_glassMode == LiquidGlassMode.off) return null;
    if (_frameGate.isDowngraded) return LiquidGlassQuality.standard;
    if (_glassMode == LiquidGlassMode.standard || _preferStandardFromGate) {
      return LiquidGlassQuality.standard;
    }
    return LiquidGlassQuality.ultra;
  }

  ThemeData buildTheme(Brightness brightness) {
    final effectiveStyle =
        _accentId == 'mono' ? ColorStyle.monochrome : _colorStyle;
    final scheme = seededColorScheme(
      seedColor: seedColor,
      brightness: brightness,
      style: effectiveStyle,
    ).toPureBlack(_pureBlack);
    return ThemeData(colorScheme: scheme);
  }

  void attachFrameMetrics() {
    if (_timingsAttached) return;
    _timingsAttached = true;
    SchedulerBinding.instance.addTimingsCallback(_onTimings);
  }

  void detachFrameMetrics() {
    if (!_timingsAttached) return;
    _timingsAttached = false;
    SchedulerBinding.instance.removeTimingsCallback(_onTimings);
  }

  void _onTimings(List<ui.FrameTiming> timings) {
    if (_glassMode != LiquidGlassMode.ultra) return;
    final wasDowngraded = _frameGate.isDowngraded;
    final verdict = _frameGate.onFrameTimings(timings);
    if (!wasDowngraded && _frameGate.isDowngraded) {
      notifyListeners();
    } else if (!_preferStandardFromGate && verdict?.downgraded == true) {
      _preferStandardFromGate = true;
      notifyListeners();
    }
  }

  void resetFrameGate() {
    _frameGate.reset();
    _preferStandardFromGate = false;
    notifyListeners();
  }

  void setThemeMode(ThemeMode mode) {
    if (_themeMode == mode) return;
    _themeMode = mode;
    _prefs?.setString(_kThemeMode, mode.name);
    notifyListeners();
  }

  void toggleLightDark(Brightness currentBrightness) {
    setThemeMode(
      currentBrightness == Brightness.dark ? ThemeMode.light : ThemeMode.dark,
    );
  }

  void setPureBlack(bool value) {
    if (_pureBlack == value) return;
    _pureBlack = value;
    _prefs?.setBool(_kPureBlack, value);
    notifyListeners();
  }

  void setColorStyle(ColorStyle style) {
    if (_colorStyle == style) return;
    _colorStyle = style;
    _prefs?.setString(_kColorStyle, style.name);
    notifyListeners();
  }

  void setAccentId(String id) {
    if (_accentId == id) return;
    _accentId = id;
    _prefs?.setString(_kAccentId, id);
    notifyListeners();
  }

  void setGlassMode(LiquidGlassMode mode) {
    if (_glassMode == mode) return;
    _glassMode = mode;
    if (mode == LiquidGlassMode.ultra) {
      _frameGate.reset();
      _preferStandardFromGate = false;
    }
    _prefs?.setString(_kGlassMode, mode.name);
    notifyListeners();
  }

  void _load() {
    final p = _prefs;
    if (p == null) return;
    final modeName = p.getString(_kThemeMode);
    if (modeName != null) {
      _themeMode = ThemeMode.values.firstWhere(
        (m) => m.name == modeName,
        orElse: () => ThemeMode.dark,
      );
    }
    _pureBlack = p.getBool(_kPureBlack) ?? false;
    final styleName = p.getString(_kColorStyle);
    if (styleName != null) {
      _colorStyle = ColorStyle.values.firstWhere(
        (s) => s.name == styleName,
        orElse: () => ColorStyle.vivid,
      );
    }
    _accentId = p.getString(_kAccentId) ?? 'glacier';
    final glassName = p.getString(_kGlassMode);
    if (glassName != null) {
      _glassMode = LiquidGlassMode.values.firstWhere(
        (g) => g.name == glassName,
        orElse: () => LiquidGlassMode.ultra,
      );
    }
  }

  @override
  void dispose() {
    detachFrameMetrics();
    super.dispose();
  }
}
