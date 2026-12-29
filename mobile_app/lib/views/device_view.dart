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
  bool _connectingWifi = false;
  String _selectedSsid = '';
  bool _armedReboot = false;
  double? _idleBrightDraft;

  // Expandable advanced sections
  bool _idlePanelOpen = false;
  bool _aiPanelOpen = false;
  bool _relayPanelOpen = false;

  // AI & Voice config state
  bool _aiLoaded = false;
  bool _aiHasKey = false;
  String _aiModel = 'deepseek-chat';
  int _aiRounds = 10;
  String _wakeMode = 'button';
  bool _asrConfigured = false;
  bool _ttsConfigured = false;
  bool _busyAiSave = false;

  // Relay & Auth state
  bool _relayLoaded = false;
  bool _relayConfigured = false;
  bool _relayConnected = false;
  int _relayReconnects = 0;
  bool _busyRelay = false;
  bool _busyAuth = false;

  final _passCtrl = TextEditingController();
  final _aiKeyCtrl = TextEditingController();
  final _asrUrlCtrl = TextEditingController();
  final _ttsUrlCtrl = TextEditingController();
  final _relayUrlCtrl = TextEditingController();
  final _relayKeyCtrl = TextEditingController();
  final _authTokenCtrl = TextEditingController();

  @override
  void dispose() {
    _passCtrl.dispose();
    _aiKeyCtrl.dispose();
    _asrUrlCtrl.dispose();
    _ttsUrlCtrl.dispose();
    _relayUrlCtrl.dispose();
    _relayKeyCtrl.dispose();
    _authTokenCtrl.dispose();
    super.dispose();
  }

  Future<void> _loadAiAndVoiceConfig() async {
    try {
      final ai = await widget.app.client.getAiConfig();
      final voice = await widget.app.client.getVoiceStatus();
      if (!mounted) return;
      setState(() {
        _aiLoaded = true;
        _aiHasKey = ai['has_api_key'] == true;
        _aiModel = (ai['model'] ?? 'deepseek-chat').toString();
        _aiRounds = (ai['history_rounds'] is num)
            ? (ai['history_rounds'] as num).toInt().clamp(1, 10)
            : 10;
        _wakeMode = (voice['wake_mode'] ?? 'button').toString();
        _asrConfigured = voice['asr_configured'] == true;
        _ttsConfigured = voice['tts_configured'] == true;
      });
    } catch (e) {
      widget.app.notify(e.toString(), level: BannerLevel.error);
    }
  }

  Future<void> _saveAiConfig() async {
    if (_busyAiSave) return;
    setState(() => _busyAiSave = true);
    try {
      final body = <String, dynamic>{
        'model': _aiModel,
        'history_rounds': _aiRounds,
      };
      final key = _aiKeyCtrl.text.trim();
      if (key.isNotEmpty) body['api_key'] = key;
      await widget.app.client.setAiConfig(body);
      _aiKeyCtrl.clear();

      final vBody = <String, dynamic>{'wake_mode': _wakeMode};
      final asr = _asrUrlCtrl.text.trim();
      final tts = _ttsUrlCtrl.text.trim();
      if (asr.isNotEmpty) vBody['asr_url'] = asr;
      if (tts.isNotEmpty) vBody['tts_url'] = tts;
      await widget.app.client.setVoiceConfig(vBody);
      _asrUrlCtrl.clear();
      _ttsUrlCtrl.clear();

      await _loadAiAndVoiceConfig();
      widget.app.notify('AI 与语音配置已保存', level: BannerLevel.success);
    } catch (e) {
      widget.app.notify(e.toString(), level: BannerLevel.error);
    } finally {
      if (mounted) setState(() => _busyAiSave = false);
    }
  }

  Future<void> _loadRelayStatus() async {
    try {
      final r = await widget.app.client.getRelayStatus();
      if (!mounted) return;
      setState(() {
        _relayLoaded = true;
        _relayConfigured = r['configured'] == true;
        _relayConnected = r['connected'] == true;
        _relayReconnects = (r['reconnects'] is num)
            ? (r['reconnects'] as num).toInt()
            : 0;
        final url = (r['url'] ?? '').toString();
        if (_relayUrlCtrl.text.isEmpty && url.isNotEmpty) {
          _relayUrlCtrl.text = url;
        }
      });
    } catch (e) {
      widget.app.notify(e.toString(), level: BannerLevel.error);
    }
  }

  Future<void> _saveRelay({bool clear = false}) async {
    if (_busyRelay) return;
    setState(() => _busyRelay = true);
    try {
      final res = await widget.app.client.setRelayConfig(
        url: clear ? '' : _relayUrlCtrl.text.trim(),
        deviceKey: clear
            ? ''
            : (_relayKeyCtrl.text.trim().isNotEmpty
                  ? _relayKeyCtrl.text.trim()
                  : null),
      );
      if (clear) {
        _relayUrlCtrl.clear();
      }
      _relayKeyCtrl.clear();
      if (mounted) {
        setState(() {
          _relayLoaded = true;
          _relayConfigured = res['configured'] == true;
          _relayConnected = res['connected'] == true;
        });
      }
      widget.app.notify(
        clear ? '已关闭公网中继' : '公网中继配置已保存',
        level: BannerLevel.success,
      );
    } catch (e) {
      widget.app.notify(e.toString(), level: BannerLevel.error);
    } finally {
      if (mounted) setState(() => _busyRelay = false);
    }
  }

  Future<void> _applyAuthToken(String nextToken) async {
    if (_busyAuth) return;
    setState(() => _busyAuth = true);
    try {
      await widget.app.client.setAuthToken(nextToken);
      final cur = widget.app.activeProfile;
      final updated = [
        for (final p in widget.app.profiles)
          p.id == cur.id ? p.copyWith(token: nextToken) : p,
      ];
      widget.app.saveProfiles(updated, selectId: cur.id);
      _authTokenCtrl.clear();
      widget.app.notify(
        nextToken.isEmpty ? '设备鉴权已关闭' : '访问令牌已更新并同步到当前档案',
        level: BannerLevel.success,
      );
    } catch (e) {
      widget.app.notify(e.toString(), level: BannerLevel.error);
    } finally {
      if (mounted) setState(() => _busyAuth = false);
    }
  }

  Future<void> _scanWifi() async {
    if (_scanning) return;
    setState(() => _scanning = true);
    try {
      await widget.app.client.startWifiScan();
      await Future<void>.delayed(const Duration(milliseconds: 2600));
      final list = await widget.app.client.getWifiScan();
      if (mounted) setState(() => _aps = list);
      widget.app.notify('发现 ${list.length} 个热点', level: BannerLevel.success);
    } catch (e) {
      widget.app.notify(e.toString(), level: BannerLevel.error);
    } finally {
      if (mounted) setState(() => _scanning = false);
    }
  }

  Future<void> _connectWifi() async {
    if (_selectedSsid.isEmpty || _connectingWifi) return;
    final ssid = _selectedSsid;
    HapticFeedback.lightImpact();
    setState(() => _connectingWifi = true);
    try {
      await widget.app.client.connectWifi(ssid, _passCtrl.text);
      _passCtrl.clear();
      widget.app.notify('正在连接 $ssid…', level: BannerLevel.info);

      // Poll Wi-Fi status up to ~10s to report connection outcome
      for (var i = 0; i < 5; i++) {
        await Future<void>.delayed(const Duration(seconds: 2));
        if (!mounted) return;
        try {
          final st = await widget.app.client.getWifiStatus();
          final state = (st['state'] ?? '').toString();
          final connectedSsid = (st['ssid'] ?? '').toString();
          final ip = (st['ip'] ?? '').toString();
          if (state == 'connected' && connectedSsid == ssid) {
            widget.app.notify(
              '已连上 $ssid${ip.isNotEmpty ? ' ($ip)' : ''}',
              level: BannerLevel.success,
            );
            unawaited(widget.app.syncAll());
            return;
          }
          if (state == 'failed') {
            widget.app.notify('连接 $ssid 失败，请检查密码', level: BannerLevel.error);
            return;
          }
        } catch (_) {
          // Device may have switched IP/subnet
        }
      }
      widget.app.notify('已发送配网指令给设备', level: BannerLevel.info);
    } catch (e) {
      widget.app.notify(e.toString(), level: BannerLevel.error);
    } finally {
      if (mounted) setState(() => _connectingWifi = false);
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

    final ramLabel = status != null && status.internalFreeHeap > 0
        ? '内部 RAM'
        : '可用堆';
    final ramValue = status == null
        ? '—'
        : (status.internalFreeHeap > 0
              ? '${formatBytes(status.internalFreeHeap)} · 块${formatBytes(status.internalLargestBlock)}'
              : formatBytes(status.freeHeap));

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

        // 3. Idle Face & Display Personalization Panel
        SectionCard(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              SectionHeader(
                title: '待机小眼睛与显示',
                glyph: AppGlyphs.monitor,
                trailing: SmallActionButton(
                  label: _idlePanelOpen ? '收起' : '展开',
                  onPressed: () =>
                      setState(() => _idlePanelOpen = !_idlePanelOpen),
                ),
              ),
              if (_idlePanelOpen) ...[
                const SizedBox(height: 12),
                _subLabel(context, '眼型'),
                const SizedBox(height: 6),
                Row(
                  children: [
                    for (final item in const [
                      (0, '线框'),
                      (1, '胶囊'),
                      (2, '像素'),
                      (3, '猫眼'),
                    ]) ...[
                      Expanded(
                        child: ChoiceTile(
                          label: item.$2,
                          compact: true,
                          selected: control.idleStyle == item.$1,
                          onPressed: () => app.setControl(
                            {'idle_style': item.$1},
                            okMessage: '眼型：${item.$2}',
                          ),
                        ),
                      ),
                      if (item.$1 < 3) const SizedBox(width: 6),
                    ],
                  ],
                ),
                const SizedBox(height: 10),
                _subLabel(context, '配色'),
                const SizedBox(height: 6),
                Wrap(
                  spacing: 6,
                  runSpacing: 6,
                  children: [
                    for (final item in const [
                      (0, '纯白'),
                      (1, '冰蓝'),
                      (2, '琥珀'),
                      (3, '薄荷'),
                      (4, '随动'),
                    ])
                      SmallActionButton(
                        label: item.$2,
                        primary: control.idleTheme == item.$1,
                        onPressed: () => app.setControl(
                          {'idle_theme': item.$1},
                          okMessage: '配色：${item.$2}',
                        ),
                      ),
                  ],
                ),
                const SizedBox(height: 10),
                _subLabel(context, '信息层与性格'),
                const SizedBox(height: 6),
                Row(
                  children: [
                    for (final item in const [
                      (0, '纯净眼'),
                      (1, '时钟专注'),
                      (2, '极简仪表'),
                    ]) ...[
                      Expanded(
                        child: ChoiceTile(
                          label: item.$2,
                          compact: true,
                          selected: control.idleInfo == item.$1,
                          onPressed: () => app.setControl(
                            {'idle_info': item.$1},
                            okMessage: item.$2,
                          ),
                        ),
                      ),
                      if (item.$1 < 2) const SizedBox(width: 6),
                    ],
                  ],
                ),
                const SizedBox(height: 6),
                Row(
                  children: [
                    for (final item in const [
                      (0, '安静'),
                      (1, '灵动'),
                      (2, '整活'),
                    ]) ...[
                      Expanded(
                        child: ChoiceTile(
                          label: item.$2,
                          compact: true,
                          selected: control.idleMood == item.$1,
                          onPressed: () => app.setControl(
                            {'idle_mood': item.$1},
                            okMessage: '性格：${item.$2}',
                          ),
                        ),
                      ),
                      if (item.$1 < 2) const SizedBox(width: 6),
                    ],
                  ],
                ),
                const SizedBox(height: 10),
                _switchRow(
                  context,
                  '触控互动',
                  control.idleTouch,
                  (v) => app.setControl({'idle_touch': v}),
                ),
                _switchRow(
                  context,
                  '待机原位语音',
                  control.idleVoice,
                  (v) => app.setControl({'idle_voice': v}),
                ),
                _switchRow(
                  context,
                  '隐藏待机时间',
                  control.idleHideTime,
                  (v) => app.setControl({'idle_hide_time': v}),
                ),
                _switchRow(
                  context,
                  '状态栏系统遥测',
                  control.showTelemetry,
                  (v) => app.setControl({'show_telemetry': v}),
                ),
                _switchRow(
                  context,
                  '状态栏时钟显示秒',
                  control.clockSeconds,
                  (v) => app.setControl({'clock_seconds': v}),
                ),
                const SizedBox(height: 10),
                _subLabel(context, '待机超时'),
                const SizedBox(height: 6),
                Wrap(
                  spacing: 6,
                  runSpacing: 6,
                  children: [
                    for (final sec in const [0, 15, 30, 60, 180])
                      SmallActionButton(
                        label: sec == 0 ? '永不休眠' : '${sec}s',
                        primary: control.idleTimeout == sec,
                        onPressed: () => app.setControl(
                          {'idle_timeout': sec},
                          okMessage: sec == 0 ? '已设永不休眠' : '待机超时 ${sec}s',
                        ),
                      ),
                  ],
                ),
                const SizedBox(height: 10),
                Row(
                  children: [
                    _subLabel(context, '待机亮度'),
                    const Spacer(),
                    Text(
                      '${(_idleBrightDraft ?? control.idleBright.toDouble()).round()}%',
                      style: AppTextStyle.caption1
                          .of(context, emphasized: true)
                          .copyWith(color: cs.primary),
                    ),
                  ],
                ),
                Slider(
                  value: (_idleBrightDraft ?? control.idleBright.toDouble())
                      .clamp(5, 100),
                  min: 5,
                  max: 100,
                  divisions: 19,
                  onChanged: (v) => setState(() => _idleBrightDraft = v),
                  onChangeEnd: (v) {
                    setState(() => _idleBrightDraft = null);
                    app.setControl(
                      {'idle_bright': v.round()},
                      okMessage: '待机亮度 ${v.round()}%',
                    );
                  },
                ),
                const SizedBox(height: 6),
                _subLabel(context, '夜间护眼时段与亮度'),
                const SizedBox(height: 6),
                Wrap(
                  spacing: 6,
                  runSpacing: 6,
                  children: [
                    SmallActionButton(
                      label:
                          '开始 ${control.nightStart.toString().padLeft(2, '0')}:00',
                      onPressed: () {
                        const steps = [21, 22, 23, 0, 1];
                        final idx = steps.indexOf(control.nightStart);
                        final next = steps[(idx + 1) % steps.length];
                        app.setControl(
                          {'night_start': next},
                          okMessage: '护眼开始 $next:00',
                        );
                      },
                    ),
                    SmallActionButton(
                      label:
                          '结束 ${control.nightEnd.toString().padLeft(2, '0')}:00',
                      onPressed: () {
                        const steps = [6, 7, 8, 9];
                        final idx = steps.indexOf(control.nightEnd);
                        final next = steps[(idx + 1) % steps.length];
                        app.setControl(
                          {'night_end': next},
                          okMessage: '护眼结束 $next:00',
                        );
                      },
                    ),
                    for (final b in const [10, 20, 35, 50])
                      SmallActionButton(
                        label: '$b%',
                        primary: control.nightBright == b,
                        onPressed: () => app.setControl(
                          {'night_bright': b},
                          okMessage: '夜间亮度 $b%',
                        ),
                      ),
                  ],
                ),
              ],
            ],
          ),
        ),
        const SizedBox(height: 12),

        // 4. AI & Voice Configuration Panel
        SectionCard(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              SectionHeader(
                title: 'AI 与语音配置',
                glyph: AppGlyphs.ai,
                trailing: SmallActionButton(
                  label: _aiPanelOpen ? '收起' : '配置',
                  onPressed: () {
                    setState(() => _aiPanelOpen = !_aiPanelOpen);
                    if (_aiPanelOpen && !_aiLoaded) {
                      unawaited(_loadAiAndVoiceConfig());
                    }
                  },
                ),
              ),
              if (_aiPanelOpen) ...[
                const SizedBox(height: 10),
                Wrap(
                  spacing: 6,
                  runSpacing: 6,
                  children: [
                    PillBadge(
                      label: _aiHasKey ? 'Key 已配' : 'Key 未配',
                      dotColor: _aiHasKey ? cs.success : cs.warning,
                    ),
                    PillBadge(
                      label: _asrConfigured ? 'ASR 已配' : 'ASR 未配',
                      dotColor: _asrConfigured ? cs.success : cs.onSurfaceVariant,
                    ),
                    PillBadge(
                      label: _ttsConfigured ? 'TTS 已配' : 'TTS 未配',
                      dotColor: _ttsConfigured ? cs.success : cs.onSurfaceVariant,
                    ),
                  ],
                ),
                const SizedBox(height: 10),
                TextField(
                  controller: _aiKeyCtrl,
                  obscureText: true,
                  decoration: InputDecoration(
                    hintText: _aiHasKey
                        ? 'DeepSeek API Key（已配置，留空不改）'
                        : 'DeepSeek API Key (sk-...)',
                  ),
                ),
                const SizedBox(height: 8),
                Row(
                  children: [
                    for (final m in const [
                      ('deepseek-chat', 'deepseek-chat'),
                      ('deepseek-reasoner', 'deepseek-reasoner'),
                    ]) ...[
                      Expanded(
                        child: ChoiceTile(
                          label: m.$2,
                          compact: true,
                          selected: _aiModel == m.$1,
                          onPressed: () => setState(() => _aiModel = m.$1),
                        ),
                      ),
                      if (m.$1 == 'deepseek-chat') const SizedBox(width: 6),
                    ],
                  ],
                ),
                const SizedBox(height: 8),
                Row(
                  children: [
                    _subLabel(context, '保留对话轮数：$_aiRounds 轮'),
                    const Spacer(),
                    SmallActionButton(
                      label: '-',
                      onPressed: _aiRounds > 1
                          ? () => setState(() => _aiRounds--)
                          : null,
                    ),
                    const SizedBox(width: 6),
                    SmallActionButton(
                      label: '+',
                      onPressed: _aiRounds < 10
                          ? () => setState(() => _aiRounds++)
                          : null,
                    ),
                  ],
                ),
                const SizedBox(height: 8),
                _subLabel(context, '唤醒方式'),
                const SizedBox(height: 6),
                Row(
                  children: [
                    for (final w in const [
                      ('button', '按钮'),
                      ('keyword', '你好小智'),
                      ('none', '关闭'),
                    ]) ...[
                      Expanded(
                        child: ChoiceTile(
                          label: w.$2,
                          compact: true,
                          selected: _wakeMode == w.$1,
                          onPressed: () => setState(() => _wakeMode = w.$1),
                        ),
                      ),
                      if (w.$1 != 'none') const SizedBox(width: 6),
                    ],
                  ],
                ),
                const SizedBox(height: 8),
                TextField(
                  controller: _asrUrlCtrl,
                  decoration: InputDecoration(
                    hintText: _asrConfigured
                        ? '自定义 ASR URL（已配，留空不改）'
                        : '自定义 ASR URL（可选）',
                  ),
                ),
                const SizedBox(height: 8),
                TextField(
                  controller: _ttsUrlCtrl,
                  decoration: InputDecoration(
                    hintText: _ttsConfigured
                        ? '自定义 TTS URL（已配，留空不改）'
                        : '自定义 TTS URL（可选）',
                  ),
                ),
                const SizedBox(height: 12),
                FilledButton(
                  onPressed: _busyAiSave ? null : _saveAiConfig,
                  child: Text(_busyAiSave ? '保存中…' : '保存 AI 与语音配置'),
                ),
              ],
            ],
          ),
        ),
        const SizedBox(height: 12),

        // 5. Cloud Relay & Auth Token Panel
        SectionCard(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              SectionHeader(
                title: '公网中继与安全鉴权',
                glyph: AppGlyphs.globe,
                trailing: SmallActionButton(
                  label: _relayPanelOpen ? '收起' : '管理',
                  onPressed: () {
                    setState(() => _relayPanelOpen = !_relayPanelOpen);
                    if (_relayPanelOpen && !_relayLoaded) {
                      unawaited(_loadRelayStatus());
                    }
                  },
                ),
              ),
              if (_relayPanelOpen) ...[
                const SizedBox(height: 10),
                Row(
                  children: [
                    PillBadge(
                      label: _relayConnected
                          ? '中继已连接'
                          : (_relayConfigured ? '重连中 ($_relayReconnects)' : '中继未配置'),
                      dotColor: _relayConnected
                          ? cs.success
                          : (_relayConfigured ? cs.warning : cs.onSurfaceVariant),
                    ),
                    const Spacer(),
                    SmallActionButton(
                      glyph: AppGlyphs.refresh,
                      onPressed: _loadRelayStatus,
                    ),
                  ],
                ),
                const SizedBox(height: 8),
                TextField(
                  controller: _relayUrlCtrl,
                  decoration: const InputDecoration(
                    hintText: 'wss://relay.example.com/tunnel',
                  ),
                ),
                const SizedBox(height: 8),
                TextField(
                  controller: _relayKeyCtrl,
                  obscureText: true,
                  decoration: const InputDecoration(
                    hintText: 'Device Key（留空不改）',
                  ),
                ),
                const SizedBox(height: 10),
                Row(
                  children: [
                    Expanded(
                      child: FilledButton(
                        onPressed: _busyRelay ? null : () => _saveRelay(),
                        child: Text(_busyRelay ? '保存中…' : '保存中继'),
                      ),
                    ),
                    const SizedBox(width: 8),
                    SmallActionButton(
                      label: '清除',
                      destructive: true,
                      onPressed: _busyRelay ? null : () => _saveRelay(clear: true),
                    ),
                  ],
                ),
                const SizedBox(height: 14),
                _subLabel(
                  context,
                  '设备 HTTP 鉴权：${info?.authEnabled == true ? '已开启' : '未开启'}',
                ),
                const SizedBox(height: 6),
                Row(
                  children: [
                    Expanded(
                      child: TextField(
                        controller: _authTokenCtrl,
                        decoration: const InputDecoration(
                          hintText: '设置新访问令牌（X-Auth-Token）',
                        ),
                      ),
                    ),
                    const SizedBox(width: 8),
                    SmallActionButton(
                      label: '启用',
                      primary: true,
                      onPressed: _busyAuth
                          ? null
                          : () {
                              final t = _authTokenCtrl.text.trim();
                              if (t.isEmpty) {
                                app.notify('请输入令牌', level: BannerLevel.warning);
                                return;
                              }
                              unawaited(_applyAuthToken(t));
                            },
                    ),
                    if (info?.authEnabled == true) ...[
                      const SizedBox(width: 6),
                      SmallActionButton(
                        label: '关闭',
                        destructive: true,
                        onPressed:
                            _busyAuth ? null : () => _applyAuthToken(''),
                      ),
                    ],
                  ],
                ),
              ],
            ],
          ),
        ),
        const SizedBox(height: 12),

        // 6. Hardware Telemetry Grid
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
                padding: EdgeInsets.zero,
                primary: false,
                crossAxisCount: 2,
                shrinkWrap: true,
                physics: const NeverScrollableScrollPhysics(),
                crossAxisSpacing: 8,
                mainAxisSpacing: 8,
                childAspectRatio: 2.4,
                children: [
                  MetricTile(label: '固件', value: info?.version ?? '—'),
                  MetricTile(
                    label: 'IP',
                    value: (status?.ip.isNotEmpty ?? false)
                        ? status!.ip
                        : (info?.ip ?? '—'),
                  ),
                  MetricTile(label: ramLabel, value: ramValue),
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

        // 7. WiFi Provisioning (full list, encryption labels, live status poll)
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
                ConstrainedBox(
                  constraints: const BoxConstraints(maxHeight: 280),
                  child: ListView.separated(
                    shrinkWrap: true,
                    itemCount: _aps.length,
                    separatorBuilder: (_, _) => const SizedBox(height: 6),
                    itemBuilder: (_, idx) {
                      final ap = _aps[idx];
                      final sec = ap.open
                          ? '开放'
                          : (ap.authmode.isNotEmpty ? ap.authmode : '加密');
                      return Card(
                        isSelected: _selectedSsid == ap.ssid,
                        radius: AppCorner.md,
                        padding: const EdgeInsets.symmetric(
                          horizontal: 12,
                          vertical: 9,
                        ),
                        onPressed: () =>
                            setState(() => _selectedSsid = ap.ssid),
                        child: Row(
                          children: [
                            Expanded(
                              child: Text(
                                ap.ssid,
                                maxLines: 1,
                                overflow: TextOverflow.ellipsis,
                                style: AppTextStyle.footnote
                                    .of(context, emphasized: true)
                                    .copyWith(color: cs.onSurface),
                              ),
                            ),
                            const SizedBox(width: 6),
                            PillBadge(label: sec),
                            const SizedBox(width: 6),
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
                      );
                    },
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
                      onPressed: _connectingWifi ? null : _connectWifi,
                      child: Text(_connectingWifi ? '连接中…' : '连接'),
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

  Widget _subLabel(BuildContext context, String text) {
    return Text(
      text,
      style: AppTextStyle.caption1
          .of(context, emphasized: true)
          .copyWith(color: context.colorScheme.onSurfaceVariant),
    );
  }

  Widget _switchRow(
    BuildContext context,
    String title,
    bool value,
    ValueChanged<bool> onChanged,
  ) {
    return Padding(
      padding: const EdgeInsets.symmetric(vertical: 4),
      child: Row(
        children: [
          Text(
            title,
            style: AppTextStyle.footnote
                .of(context, emphasized: true)
                .copyWith(color: context.colorScheme.onSurface),
          ),
          const Spacer(),
          Switch(
            value: value,
            onChanged: (v) {
              HapticFeedback.selectionClick();
              onChanged(v);
            },
            semanticLabel: title,
          ),
        ],
      ),
    );
  }
}
