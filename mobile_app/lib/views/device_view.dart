import 'dart:async';
import 'dart:ui' as ui;

import 'package:flutter/services.dart';
import 'package:flutter/widgets.dart';
import 'package:prism_ui/icons/icons.dart';
import 'package:prism_ui/prism_ui.dart';

import '../core/glass/theme_controller.dart';
import '../core/icons/app_glyphs.dart';
import '../core/models/device_models.dart';
import '../core/state/app_controller.dart';
import '../widgets/common_widgets.dart';

class DeviceView extends StatefulWidget {
  const DeviceView({
    super.key,
    required this.app,
    required this.theme,
  });

  final AppController app;
  final ThemeController theme;

  @override
  State<DeviceView> createState() => _DeviceViewState();
}

class _DeviceViewState extends State<DeviceView> {
  WordStats? _wordStats;
  List<WifiAp> _aps = const [];
  bool _scanning = false;
  String _selectedSsid = '';
  bool _armedReboot = false;
  final _passCtrl = TextEditingController();

  @override
  void dispose() {
    _passCtrl.dispose();
    super.dispose();
  }

  Future<void> _scanWifi() async {
    if (_scanning) return;
    setState(() => _scanning = true);
    try {
      await widget.app.client.startWifiScan();
      await Future<void>.delayed(const Duration(milliseconds: 2600));
      final list = await widget.app.client.getWifiScan();
      if (mounted) setState(() => _aps = list);
      widget.app.notify('${list.length} 个热点', level: BannerLevel.success);
    } catch (e) {
      widget.app.notify(e.toString(), level: BannerLevel.error);
    } finally {
      if (mounted) setState(() => _scanning = false);
    }
  }

  Future<void> _connectWifi() async {
    if (_selectedSsid.isEmpty) return;
    HapticFeedback.lightImpact();
    try {
      await widget.app.client.connectWifi(_selectedSsid, _passCtrl.text);
      _passCtrl.clear();
      widget.app.notify('连接 $_selectedSsid', level: BannerLevel.success);
    } catch (e) {
      widget.app.notify(e.toString(), level: BannerLevel.error);
    }
  }

  Future<void> _handleReboot() async {
    if (!_armedReboot) {
      HapticFeedback.selectionClick();
      setState(() => _armedReboot = true);
      Timer(const Duration(seconds: 4), () {
        if (mounted) setState(() => _armedReboot = false);
      });
      return;
    }
    setState(() => _armedReboot = false);
    try {
      await widget.app.client.reboot();
      widget.app.notify('设备重启中', level: BannerLevel.success);
    } catch (e) {
      widget.app.notify(e.toString(), level: BannerLevel.error);
    }
  }

  @override
  Widget build(BuildContext context) {
    final app = widget.app;
    final theme = widget.theme;
    final cs = context.colorScheme;
    final info = app.info;
    final status = app.status;
    final control = app.control;
    final topPad = MediaQuery.paddingOf(context).top;
    final bottomInset = BottomInsetScope.of(context);
    final shaderReady = ui.ImageFilter.isShaderFilterSupported;

    return ListView(
      padding: EdgeInsets.fromLTRB(16, topPad + 6, 16, bottomInset + 22),
      children: [
        // 1. Live Optical Liquid Glass & Appearance Studio
        SectionCard(
          glowColor: cs.primary,
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              SectionHeader(
                title: '液态玻璃',
                glyph: AppGlyphs.palette,
                trailing: Row(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    if (theme.frameGateDowngraded ||
                        theme.frameGateSteppedStandard)
                      Padding(
                        padding: const EdgeInsets.only(right: 6),
                        child: SmallActionButton(
                          label: '重试极光',
                          onPressed: theme.resetFrameGate,
                        ),
                      ),
                    PillBadge(
                      label: shaderReady ? 'Impeller' : 'Frost',
                      dotColor: shaderReady ? cs.success : cs.warning,
                    ),
                  ],
                ),
              ),
              const SizedBox(height: 12),
              // Interactive optical refraction live preview
              const GlassPreviewStrip(),
              const SizedBox(height: 8),
              Padding(
                padding: const EdgeInsets.symmetric(vertical: 10),
                child: SegmentedControl<LiquidGlassMode>(
                  value: theme.requestedGlassMode,
                  segments: const [
                    (LiquidGlassMode.ultra, '极光'),
                    (LiquidGlassMode.standard, '标准'),
                    (LiquidGlassMode.off, '关闭'),
                  ],
                  onChanged: (m) {
                    HapticFeedback.selectionClick();
                    theme.setGlassMode(m);
                  },
                ),
              ),
              const SizedBox(height: 6),
              Row(
                children: [
                  for (final m in [
                    (ThemeMode.system, '自动'),
                    (ThemeMode.dark, '深色'),
                    (ThemeMode.light, '浅色'),
                  ]) ...[
                    Expanded(
                      child: ChoiceTile(
                        label: m.$2,
                        compact: true,
                        selected: theme.themeMode == m.$1,
                        onPressed: () => theme.setThemeMode(m.$1),
                      ),
                    ),
                    if (m.$1 != ThemeMode.light) const SizedBox(width: 8),
                  ],
                ],
              ),
              const SizedBox(height: 10),
              Row(
                children: [
                  for (final st in [
                    (ColorStyle.vivid, '鲜明'),
                    (ColorStyle.tinted, '微醺'),
                    (ColorStyle.soft, '柔和'),
                    (ColorStyle.monochrome, '单色'),
                  ]) ...[
                    Expanded(
                      child: ChoiceTile(
                        label: st.$2,
                        compact: true,
                        selected: theme.colorStyle == st.$1,
                        onPressed: () => theme.setColorStyle(st.$1),
                      ),
                    ),
                    if (st.$1 != ColorStyle.monochrome) const SizedBox(width: 6),
                  ],
                ],
              ),
              const SizedBox(height: 14),
              Row(
                mainAxisAlignment: MainAxisAlignment.spaceBetween,
                children: [
                  for (final preset in kAccentPresets)
                    ElasticPress(
                      child: GestureDetector(
                        onTap: () {
                          HapticFeedback.selectionClick();
                          theme.setAccentId(preset.id);
                        },
                        child: AnimatedContainer(
                          duration: const Duration(milliseconds: 180),
                          width: 34,
                          height: 34,
                          decoration: BoxDecoration(
                            color: preset.color,
                            shape: BoxShape.circle,
                            boxShadow: theme.accentId == preset.id
                                ? [
                                    BoxShadow(
                                      color: preset.color.withValues(
                                        alpha: 0.45,
                                      ),
                                      blurRadius: 10,
                                      spreadRadius: 1,
                                    ),
                                  ]
                                : null,
                            border: theme.accentId == preset.id
                                ? Border.all(color: cs.onSurface, width: 2.2)
                                : null,
                          ),
                          child: theme.accentId == preset.id
                              ? const Center(
                                  child: GlyphIcon(
                                    Glyphs.check,
                                    size: 16,
                                    color: Colors.white,
                                  ),
                                )
                              : null,
                        ),
                      ),
                    ),
                ],
              ),
            ],
          ),
        ),
        const SizedBox(height: 12),

        // 2. Grouped Toggles (OLED + Night Mode)
        GroupedSection(
          children: [
            Padding(
              padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 11),
              child: Row(
                children: [
                  Text(
                    '纯黑 OLED',
                    style: AppTextStyle.subheadline
                        .of(context, emphasized: true)
                        .copyWith(color: cs.onSurface),
                  ),
                  const Spacer(),
                  Switch(
                    value: theme.pureBlack,
                    onChanged: (v) {
                      HapticFeedback.selectionClick();
                      theme.setPureBlack(v);
                    },
                    semanticLabel: '纯黑 OLED',
                  ),
                ],
              ),
            ),
            Padding(
              padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 11),
              child: Row(
                children: [
                  Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      Text(
                        '夜间护眼',
                        style: AppTextStyle.subheadline
                            .of(context, emphasized: true)
                            .copyWith(color: cs.onSurface),
                      ),
                      Text(
                        '${control.nightStart.toString().padLeft(2, '0')}:00–${control.nightEnd.toString().padLeft(2, '0')}:00 · ${control.nightBright}%',
                        style: AppTextStyle.caption2
                            .of(context)
                            .copyWith(
                              color: cs.onSurfaceVariant,
                              fontFeatures: const [
                                FontFeature.tabularFigures(),
                              ],
                            ),
                      ),
                    ],
                  ),
                  const Spacer(),
                  Switch(
                    value: control.nightEnabled,
                    onChanged: (v) {
                      HapticFeedback.selectionClick();
                      app.setControl(
                        {'night_enabled': v},
                        okMessage: v ? '护眼已开' : '护眼已关',
                      );
                    },
                    semanticLabel: '夜间护眼',
                  ),
                ],
              ),
            ),
          ],
        ),
        const SizedBox(height: 12),

        // 3. Hardware Telemetry Grid
        SectionCard(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              SectionHeader(
                title: '硬件遥测',
                glyph: AppGlyphs.device,
                trailing: SmallActionButton(
                  glyph: AppGlyphs.refresh,
                  onPressed: app.syncAll,
                ),
              ),
              const SizedBox(height: 10),
              GridView.count(
                crossAxisCount: 2,
                shrinkWrap: true,
                physics: const NeverScrollableScrollPhysics(),
                crossAxisSpacing: 8,
                mainAxisSpacing: 8,
                childAspectRatio: 2.5,
                children: [
                  MetricTile(label: '固件', value: info?.version ?? '—'),
                  MetricTile(
                    label: 'IP',
                    value: (status?.ip.isNotEmpty ?? false)
                        ? status!.ip
                        : (info?.ip ?? '—'),
                  ),
                  MetricTile(
                    label: 'PSRAM',
                    value: status != null ? formatBytes(status.freePsram) : '—',
                  ),
                  MetricTile(
                    label: '存储',
                    value: info == null
                        ? '—'
                        : (info.sdAvailable ? 'SD 卡' : 'LittleFS'),
                  ),
                  MetricTile(label: 'MAC', value: info?.mac ?? '—'),
                  MetricTile(
                    label: '鉴权',
                    value: info?.authEnabled == true ? '开启' : '关闭',
                    valueColor: info?.authEnabled == true ? cs.success : null,
                  ),
                ],
              ),
              const SizedBox(height: 10),
              Row(
                children: [
                  Expanded(
                    child: SmallActionButton(
                      label: 'NTP 校时',
                      glyph: AppGlyphs.clock,
                      onPressed: () async {
                        try {
                          await app.client.syncCalendar();
                          app.notify('已校时', level: BannerLevel.success);
                        } catch (e) {
                          app.notify(e.toString(), level: BannerLevel.error);
                        }
                      },
                    ),
                  ),
                  const SizedBox(width: 8),
                  Expanded(
                    child: SmallActionButton(
                      label: '背词统计',
                      glyph: AppGlyphs.words,
                      onPressed: () async {
                        try {
                          final st = await app.client.getWordStats();
                          if (mounted) setState(() => _wordStats = st);
                        } catch (e) {
                          app.notify(e.toString(), level: BannerLevel.error);
                        }
                      },
                    ),
                  ),
                  const SizedBox(width: 8),
                  SmallActionButton(
                    label: _armedReboot ? '确认' : '重启',
                    glyph: AppGlyphs.power,
                    destructive: true,
                    onPressed: _handleReboot,
                  ),
                ],
              ),
              if (_wordStats != null) ...[
                const SizedBox(height: 10),
                MetricTile(
                  label: '词库进度',
                  value:
                      '${_wordStats!.todayReviewed}/${_wordStats!.dailyCount} · 连击 ${_wordStats!.streakDays}d · 总 ${_wordStats!.total}',
                ),
              ],
            ],
          ),
        ),
        const SizedBox(height: 12),

        // 4. WiFi Provisioning
        SectionCard(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              SectionHeader(
                title: 'WiFi 配网',
                glyph: AppGlyphs.wifi,
                trailing: SmallActionButton(
                  label: _scanning ? '扫描中' : '扫描',
                  glyph: AppGlyphs.refresh,
                  onPressed: _scanning ? null : _scanWifi,
                ),
              ),
              if (_aps.isNotEmpty) ...[
                const SizedBox(height: 10),
                for (final ap in _aps.take(8))
                  Padding(
                    padding: const EdgeInsets.only(bottom: 6),
                    child: Card(
                      isSelected: _selectedSsid == ap.ssid,
                      radius: AppCorner.md,
                      padding: const EdgeInsets.symmetric(
                        horizontal: 12,
                        vertical: 9,
                      ),
                      onPressed: () => setState(() => _selectedSsid = ap.ssid),
                      child: Row(
                        children: [
                          Expanded(
                            child: Text(
                              ap.ssid,
                              style: AppTextStyle.footnote
                                  .of(context, emphasized: true)
                                  .copyWith(color: cs.onSurface),
                            ),
                          ),
                          Text(
                            '${ap.rssi} dBm',
                            style: AppTextStyle.caption2
                                .of(context)
                                .copyWith(
                                  color: cs.onSurfaceVariant,
                                  fontFeatures: const [
                                    FontFeature.tabularFigures(),
                                  ],
                                ),
                          ),
                        ],
                      ),
                    ),
                  ),
              ],
              if (_selectedSsid.isNotEmpty) ...[
                const SizedBox(height: 8),
                Row(
                  children: [
                    Expanded(
                      child: TextField(
                        controller: _passCtrl,
                        obscureText: true,
                        decoration: InputDecoration(
                          hintText: '$_selectedSsid 密码',
                        ),
                        onSubmitted: (_) => _connectWifi(),
                      ),
                    ),
                    const SizedBox(width: 8),
                    FilledButton(
                      onPressed: _connectWifi,
                      child: const Text('连接'),
                    ),
                  ],
                ),
              ],
            ],
          ),
        ),
      ],
    );
  }
}
