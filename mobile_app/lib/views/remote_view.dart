import 'dart:async';

import 'package:flutter/services.dart';
import 'package:flutter/widgets.dart';
import 'package:prism_ui/icons/icons.dart';
import 'package:prism_ui/prism_ui.dart';

import '../core/icons/app_glyphs.dart';
import '../core/models/device_models.dart';
import '../core/state/app_controller.dart';
import '../widgets/common_widgets.dart';
import '../widgets/focus_ring.dart';
import '../widgets/idle_eyes.dart';
import '../widgets/site_card.dart';

class RemoteView extends StatefulWidget {
  const RemoteView({
    super.key,
    required this.app,
    required this.onOpenCalendar,
  });

  final AppController app;
  final VoidCallback onOpenCalendar;

  @override
  State<RemoteView> createState() => _RemoteViewState();
}

class _RemoteViewState extends State<RemoteView> {
  int? _draggingBrightness;
  Timer? _brightDebounce;
  Timer? _clockTimer;
  String? _firedExpr;
  bool _busyWeather = false;

  @override
  void initState() {
    super.initState();
    _clockTimer = Timer.periodic(const Duration(seconds: 30), (_) {
      if (mounted) setState(() {});
    });
  }

  static const _pages = [
    (id: 'home', label: '首页', glyph: AppGlyphs.home),
    (id: 'todo', label: '待办', glyph: Glyphs.check),
    (id: 'focus', label: '专注', glyph: AppGlyphs.timer),
    (id: 'weather', label: '天气', glyph: AppGlyphs.weather),
    (id: 'calendar', label: '日历', glyph: AppGlyphs.calendar),
    (id: 'word', label: '单词', glyph: AppGlyphs.words),
    (id: 'ai', label: 'AI', glyph: AppGlyphs.ai),
    (id: 'settings', label: '设置', glyph: AppGlyphs.remote),
    (id: 'site', label: '站点', glyph: AppGlyphs.globe),
  ];

  static const _expressions = [
    (id: 'happy', label: '开心', eye: IdleEyesState.happy),
    (id: 'sleepy', label: '犯困', eye: IdleEyesState.sleepy),
    (id: 'listening', label: '聆听', eye: IdleEyesState.listening),
    (id: 'thinking', label: '思考', eye: IdleEyesState.thinking),
    (id: 'speaking', label: '说话', eye: IdleEyesState.happy),
    (id: 'syncing', label: '同步', eye: IdleEyesState.syncing),
    (id: 'error', label: '晕眩', eye: IdleEyesState.error),
    (id: 'normal', label: '正常', eye: IdleEyesState.normal),
  ];

  static const _pageNames = {
    'home': '首页',
    'todo': '待办',
    'focus': '番茄专注',
    'weather': '天气',
    'calendar': '日历',
    'word': '单词',
    'ai': 'AI 对话',
    'wifi': 'WiFi',
    'settings': '设置',
    'site': '站点动态',
    'idle': '待机眼神',
  };

  @override
  void dispose() {
    _brightDebounce?.cancel();
    _clockTimer?.cancel();
    super.dispose();
  }

  String _fmtClock(int sec) {
    final s = sec < 0 ? 0 : sec;
    final m = s ~/ 60;
    final r = s % 60;
    return '${m.toString().padLeft(2, '0')}:${r.toString().padLeft(2, '0')}';
  }

  IdleEyesState _stageEyesState(AppController app) {
    if (_firedExpr != null) {
      return _expressions
          .firstWhere(
            (e) => e.id == _firedExpr,
            orElse: () => _expressions.last,
          )
          .eye;
    }
    if (app.focus.state == 'running') return IdleEyesState.focus;
    if (app.control.nightEnabled) return IdleEyesState.sleepy;
    return app.control.idle ? IdleEyesState.normal : IdleEyesState.listening;
  }

  Future<void> _refreshWeather(bool locate) async {
    if (_busyWeather) return;
    setState(() => _busyWeather = true);
    try {
      final data = locate
          ? await widget.app.client.locateWeather()
          : await widget.app.client.refreshWeather();
      widget.app.updateWeather(data);
      widget.app.notify(
        locate ? '已定位天气' : '天气已更新',
        level: BannerLevel.success,
      );
    } catch (e) {
      widget.app.notify(e.toString(), level: BannerLevel.error);
    } finally {
      if (mounted) setState(() => _busyWeather = false);
    }
  }

  @override
  Widget build(BuildContext context) {
    final app = widget.app;
    final cs = context.colorScheme;
    final control = app.control;
    final status = app.status;
    final weather = app.weather;
    final bright = (_draggingBrightness ?? control.brightness).clamp(5, 100);
    final topPad = MediaQuery.paddingOf(context).top;
    final bottomInset = BottomInsetScope.of(context);

    final now = DateTime.now();
    const weekCn = ['周日', '周一', '周二', '周三', '周四', '周五', '周六'];
    final todayDue = app.todos.where((t) {
      if (t.dueTs <= 0) return false;
      final d = DateTime.fromMillisecondsSinceEpoch(t.dueTs * 1000);
      return d.year == now.year && d.month == now.month && d.day == now.day;
    }).toList();
    final openTotal = app.todos.where((t) => !t.done).length;

    final forecast = weather?.forecast ?? const <WeatherForecastDay>[];
    final nextForecast = forecast.length >= 4
        ? forecast.sublist(1, 4)
        : forecast.take(3).toList();
    var minT = 0.0;
    var spanT = 1.0;
    if (nextForecast.isNotEmpty) {
      minT = nextForecast
          .map((d) => d.tempMin)
          .reduce((a, b) => a < b ? a : b);
      final maxT = nextForecast
          .map((d) => d.tempMax)
          .reduce((a, b) => a > b ? a : b);
      spanT = (maxT - minT) < 1 ? 1.0 : (maxT - minT);
    }

    return ListView(
      padding: EdgeInsets.fromLTRB(16, topPad + 6, 16, bottomInset + 22),
      children: [
        // 1. Hero Obsidian Eyes Stage + Compact Telemetry Strip
        SectionCard(
          padding: const EdgeInsets.all(14),
          glowColor: cs.primary,
          child: Column(
            children: [
              DecoratedBox(
                decoration: const ShapeDecoration(
                  color: Color(0xFF0A0D14),
                  shape: AppShape.lg,
                ),
                child: Padding(
                  padding: const EdgeInsets.symmetric(
                    horizontal: 14,
                    vertical: 14,
                  ),
                  child: Row(
                    children: [
                      ValueListenableBuilder<FocusState>(
                        valueListenable: app.focusNotifier,
                        builder: (_, _, _) => IdleEyes(
                          variant: IdleEyesVariant.stage,
                          state: _stageEyesState(app),
                          onTap: () => HapticFeedback.lightImpact(),
                        ),
                      ),
                      const SizedBox(width: 14),
                      Expanded(
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.start,
                          children: [
                            Row(
                              children: [
                                PulsingDot(
                                  color: app.online ? cs.success : cs.error,
                                  active: app.online,
                                  size: 6,
                                ),
                                const SizedBox(width: 6),
                                Text(
                                  control.idle ? 'IDLE' : 'LIVE',
                                  style: AppTextStyle.caption2
                                      .of(context, emphasized: true)
                                      .copyWith(
                                        color: const Color(0xFF94A3B8),
                                        letterSpacing: 1.0,
                                      ),
                                ),
                              ],
                            ),
                            const SizedBox(height: 3),
                            AnimatedSwitcher(
                              duration: const Duration(milliseconds: 200),
                              child: Text(
                                control.idle
                                    ? '待机眼神'
                                    : (_pageNames[control.page] ?? control.page),
                                key: ValueKey('${control.idle}:${control.page}'),
                                style: AppTextStyle.title3
                                    .of(context, emphasized: true)
                                    .copyWith(color: const Color(0xFFF8FAFC)),
                                maxLines: 1,
                                overflow: TextOverflow.ellipsis,
                              ),
                            ),
                          ],
                        ),
                      ),
                      SmallActionButton(
                        label: control.idle ? '唤醒' : '待机',
                        glyph: control.idle ? AppGlyphs.sun : AppGlyphs.moon,
                        primary: !control.idle,
                        onPressed: () => app.setControl(
                          {'idle': !control.idle},
                          okMessage: control.idle ? '已唤醒' : '已待机',
                        ),
                      ),
                    ],
                  ),
                ),
              ),
              const SizedBox(height: 10),
              Row(
                children: [
                  Expanded(
                    child: MetricTile(
                      label: '运行',
                      value: status != null ? formatUptime(status.uptimeS) : '—',
                    ),
                  ),
                  const SizedBox(width: 8),
                  Expanded(
                    child: MetricTile(
                      label: '信号',
                      value: status?.wifiConnected == true
                          ? '${status!.wifiRssi} dBm'
                          : '—',
                    ),
                  ),
                  const SizedBox(width: 8),
                  Expanded(
                    child: MetricTile(
                      label: status != null && status.internalFreeHeap > 0
                          ? '内部 RAM'
                          : 'RAM',
                      value: status != null
                          ? formatBytes(
                              status.internalFreeHeap > 0
                                  ? status.internalFreeHeap
                                  : status.freeHeap,
                            )
                          : '—',
                    ),
                  ),
                ],
              ),
            ],
          ),
        ),
        const SizedBox(height: 12),

        // 2. Asymmetric 2-Column Bento: Weather + Today Glance
        IntrinsicHeight(
          child: Row(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              Expanded(
                flex: 11,
                child: SectionCard(
                  padding: const EdgeInsets.all(14),
                  glowColor: cs.primary,
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      Row(
                        children: [
                          GlyphIcon(
                            AppGlyphs.weather,
                            size: 16,
                            color: cs.primary,
                          ),
                          const SizedBox(width: 6),
                          Expanded(
                            child: Text(
                              (weather?.city.isNotEmpty ?? false)
                                  ? weather!.city
                                  : '天气',
                              maxLines: 1,
                              overflow: TextOverflow.ellipsis,
                              style: AppTextStyle.footnote
                                  .of(context, emphasized: true)
                                  .copyWith(color: cs.onSurfaceVariant),
                            ),
                          ),
                          SmallActionButton(
                            glyph: AppGlyphs.refresh,
                            onPressed: _busyWeather
                                ? null
                                : () => _refreshWeather(false),
                          ),
                        ],
                      ),
                      const SizedBox(height: 8),
                      Row(
                        crossAxisAlignment: CrossAxisAlignment.baseline,
                        textBaseline: TextBaseline.alphabetic,
                        children: [
                          Text(
                            weather?.temp != null
                                ? '${weather!.temp!.round()}°'
                                : '--',
                            style: AppTextStyle.display
                                .of(context, emphasized: true)
                                .copyWith(
                                  fontSize: 44,
                                  height: 1.0,
                                  color: cs.onSurface,
                                  fontFeatures: const [
                                    FontFeature.tabularFigures(),
                                  ],
                                ),
                          ),
                          const SizedBox(width: 8),
                          Flexible(
                            child: Text(
                              (weather?.condition.isNotEmpty ?? false)
                                  ? weather!.condition
                                  : '—',
                              maxLines: 1,
                              overflow: TextOverflow.ellipsis,
                              style: AppTextStyle.footnote
                                  .of(context, emphasized: true)
                                  .copyWith(color: cs.primary),
                            ),
                          ),
                        ],
                      ),
                      const Spacer(),
                      const SizedBox(height: 10),
                      Wrap(
                        spacing: 6,
                        runSpacing: 6,
                        children: [
                          PillBadge(
                            label: weather?.feelsLike != null
                                ? '体感 ${weather!.feelsLike!.round()}°'
                                : '体感 —',
                          ),
                          PillBadge(
                            label: weather?.humidity != null
                                ? '${weather!.humidity}%'
                                : '—%',
                          ),
                        ],
                      ),
                    ],
                  ),
                ),
              ),
              const SizedBox(width: 10),
              Expanded(
                flex: 9,
                child: ElasticPress(
                  child: GestureDetector(
                    onTap: widget.onOpenCalendar,
                    child: SectionCard(
                      padding: const EdgeInsets.all(14),
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.start,
                        children: [
                          Row(
                            children: [
                              GlyphIcon(
                                AppGlyphs.calendar,
                                size: 15,
                                color: cs.primary,
                              ),
                              const SizedBox(width: 5),
                              Text(
                                weekCn[now.weekday % 7],
                                style: AppTextStyle.footnote
                                    .of(context, emphasized: true)
                                    .copyWith(color: cs.onSurfaceVariant),
                              ),
                              const Spacer(),
                              Text(
                                '${now.month}/${now.day}',
                                style: AppTextStyle.caption1
                                    .of(context, emphasized: true)
                                    .copyWith(
                                      color: cs.primary,
                                      fontFeatures: const [
                                        FontFeature.tabularFigures(),
                                      ],
                                    ),
                              ),
                            ],
                          ),
                          const SizedBox(height: 10),
                          Text(
                            '${now.hour.toString().padLeft(2, '0')}:${now.minute.toString().padLeft(2, '0')}',
                            style: AppTextStyle.title1
                                .of(context, emphasized: true)
                                .copyWith(
                                  fontSize: 30,
                                  height: 1.0,
                                  color: cs.onSurface,
                                  fontFeatures: const [
                                    FontFeature.tabularFigures(),
                                  ],
                                ),
                          ),
                          const Spacer(),
                          const SizedBox(height: 10),
                          Wrap(
                            spacing: 6,
                            runSpacing: 6,
                            children: [
                              PillBadge(
                                label: '今日 ${todayDue.length}',
                                dotColor: todayDue.isNotEmpty
                                    ? cs.warning
                                    : cs.success,
                              ),
                              PillBadge(label: '待办 $openTotal'),
                            ],
                          ),
                        ],
                      ),
                    ),
                  ),
                ),
              ),
            ],
          ),
        ),
        const SizedBox(height: 12),

        // 3. Control Center Liquid Brightness Bar
        SectionCard(
          padding: const EdgeInsets.all(10),
          child: LiquidBrightnessBar(
            value: bright,
            onChanged: (v) {
              setState(() => _draggingBrightness = v);
              _brightDebounce?.cancel();
              _brightDebounce = Timer(
                const Duration(milliseconds: 110),
                () => app.setControl({'brightness': v, 'persist': false}),
              );
            },
            onChangeEnd: (v) {
              _brightDebounce?.cancel();
              setState(() => _draggingBrightness = null);
              app.setControl(
                {'brightness': v, 'persist': true},
                okMessage: '亮度 $v%',
              );
            },
          ),
        ),
        const SizedBox(height: 12),

        // 4. Pomodoro Focus Cockpit (isolated 1 Hz rebuild via focusNotifier)
        ValueListenableBuilder<FocusState>(
          valueListenable: app.focusNotifier,
          builder: (context, focus, _) {
            final focusProgress = focus.totalSec > 0
                ? (focus.remainingSec / focus.totalSec).clamp(0.0, 1.0)
                : 0.0;
            return SectionCard(
              glowColor: focus.state == 'running'
                  ? (focus.phase == 'break' ? cs.success : cs.primary)
                  : null,
              child: Column(
                children: [
                  Row(
                    children: [
                      PomodoroRing(
                        progress: focusProgress,
                        isBreak: focus.phase == 'break',
                        isRunning: focus.state == 'running',
                        size: 80,
                      ),
                      const SizedBox(width: 16),
                      Expanded(
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.start,
                          children: [
                            Row(
                              children: [
                                PulsingDot(
                                  color: focus.phase == 'break'
                                      ? cs.success
                                      : cs.primary,
                                  active: focus.state == 'running',
                                  size: 6,
                                ),
                                const SizedBox(width: 6),
                                Expanded(
                                  child: Text(
                                    focus.label,
                                    maxLines: 1,
                                    overflow: TextOverflow.ellipsis,
                                    style: AppTextStyle.caption1
                                        .of(context, emphasized: true)
                                        .copyWith(color: cs.onSurfaceVariant),
                                  ),
                                ),
                                PillBadge(
                                  label:
                                      '${focus.todaySessions}次 · ${focus.todayMinutes}m',
                                ),
                              ],
                            ),
                            const SizedBox(height: 4),
                            Text(
                              _fmtClock(focus.remainingSec),
                              style: AppTextStyle.display
                                  .of(context, emphasized: true)
                                  .copyWith(
                                    fontSize: 38,
                                    height: 1.05,
                                    color: cs.onSurface,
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
                  const SizedBox(height: 14),
                  Row(
                    children: [
                      Expanded(
                        child: ElasticPress(
                          child: FilledButton(
                            onPressed: () {
                              HapticFeedback.lightImpact();
                              if (focus.state == 'idle') {
                                app.runFocus(
                                  () => app.client.startFocus(minutes: 25),
                                  okMessage: '专注 25m',
                                );
                              } else {
                                app.runFocus(() => app.client.pauseFocus());
                              }
                            },
                            child: Row(
                              mainAxisAlignment: MainAxisAlignment.center,
                              children: [
                                GlyphIcon(
                                  focus.state == 'running'
                                      ? AppGlyphs.pause
                                      : AppGlyphs.play,
                                  size: 15,
                                  color: cs.onPrimary,
                                ),
                                const SizedBox(width: 6),
                                Text(
                                  focus.state == 'running'
                                      ? '暂停'
                                      : focus.state == 'paused'
                                      ? '继续'
                                      : '开始专注',
                                ),
                              ],
                            ),
                          ),
                        ),
                      ),
                      const SizedBox(width: 8),
                      SmallActionButton(
                        glyph: AppGlyphs.skip,
                        onPressed: () =>
                            app.runFocus(() => app.client.skipFocus()),
                      ),
                      const SizedBox(width: 6),
                      SmallActionButton(
                        glyph: AppGlyphs.refresh,
                        destructive: true,
                        onPressed: () =>
                            app.runFocus(() => app.client.stopFocus()),
                      ),
                    ],
                  ),
                  const SizedBox(height: 8),
                  Row(
                    children: [
                      for (var i = 0; i < 3; i++) ...[
                        if (i > 0) const SizedBox(width: 8),
                        Expanded(
                          child: ChoiceTile(
                            label: '${[15, 25, 45][i]} 分钟',
                            compact: true,
                            selected:
                                focus.state != 'idle' &&
                                focus.workMin == [15, 25, 45][i],
                            onPressed: () {
                              final m = [15, 25, 45][i];
                              app.runFocus(
                                () => app.client.startFocus(minutes: m),
                                okMessage: '专注 ${m}m',
                              );
                            },
                          ),
                        ),
                      ],
                    ],
                  ),
                ],
              ),
            );
          },
        ),
        const SizedBox(height: 12),

        // 5. 3x3 Screen Remote Grid
        SectionCard(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              const SectionHeader(title: '画面直切', glyph: AppGlyphs.monitor),
              const SizedBox(height: 10),
              GridView.count(
                padding: EdgeInsets.zero,
                primary: false,
                crossAxisCount: 3,
                shrinkWrap: true,
                physics: const NeverScrollableScrollPhysics(),
                crossAxisSpacing: 8,
                mainAxisSpacing: 8,
                childAspectRatio: 1.48,
                children: [
                  for (final p in _pages)
                    ChoiceTile(
                      label: p.label,
                      glyph: p.glyph,
                      selected: !control.idle && control.page == p.id,
                      onPressed: () => app.setControl(
                        {'page': p.id},
                        okMessage: p.label,
                      ),
                    ),
                ],
              ),
            ],
          ),
        ),
        const SizedBox(height: 12),

        // 6. 4x2 Idle Face Expressions
        SectionCard(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              const SectionHeader(title: '眼神表情', glyph: AppGlyphs.ai),
              const SizedBox(height: 10),
              GridView.count(
                padding: EdgeInsets.zero,
                primary: false,
                crossAxisCount: 4,
                shrinkWrap: true,
                physics: const NeverScrollableScrollPhysics(),
                crossAxisSpacing: 8,
                mainAxisSpacing: 8,
                childAspectRatio: 1.8,
                children: [
                  for (final e in _expressions)
                    ChoiceTile(
                      label: e.label,
                      compact: true,
                      selected: _firedExpr == e.id,
                      onPressed: () {
                        setState(() => _firedExpr = e.id);
                        Timer(const Duration(milliseconds: 950), () {
                          if (mounted && _firedExpr == e.id) {
                            setState(() => _firedExpr = null);
                          }
                        });
                        app.setControl(
                          {'idle': true, 'expression': e.id},
                          okMessage: e.label,
                        );
                      },
                    ),
                ],
              ),
            ],
          ),
        ),

        // 7. 3-Day Temperature Range Forecast (when available)
        if (nextForecast.isNotEmpty) ...[
          const SizedBox(height: 12),
          SectionCard(
            child: Column(
              children: [
                SectionHeader(
                  title: '未来预报',
                  glyph: AppGlyphs.weather,
                  trailing: Row(
                    mainAxisSize: MainAxisSize.min,
                    children: [
                      SmallActionButton(
                        glyph: AppGlyphs.location,
                        onPressed:
                            _busyWeather ? null : () => _refreshWeather(true),
                      ),
                      const SizedBox(width: 6),
                      SmallActionButton(
                        glyph: AppGlyphs.monitor,
                        onPressed: () => app.setControl(
                          {'page': 'weather'},
                          okMessage: '天气屏',
                        ),
                      ),
                    ],
                  ),
                ),
                const SizedBox(height: 10),
                for (final d in nextForecast)
                  Padding(
                    padding: const EdgeInsets.only(top: 7),
                    child: Row(
                      children: [
                        SizedBox(
                          width: 44,
                          child: Text(
                            d.date.length >= 10 ? d.date.substring(5) : d.date,
                            style: AppTextStyle.caption1
                                .of(context, emphasized: true)
                                .copyWith(
                                  color: cs.onSurfaceVariant,
                                  fontFeatures: const [
                                    FontFeature.tabularFigures(),
                                  ],
                                ),
                          ),
                        ),
                        SizedBox(
                          width: 58,
                          child: Text(
                            d.condition,
                            maxLines: 1,
                            overflow: TextOverflow.ellipsis,
                            style: AppTextStyle.caption1
                                .of(context)
                                .copyWith(color: cs.onSurface),
                          ),
                        ),
                        SizedBox(
                          width: 28,
                          child: Text(
                            '${d.tempMin.round()}°',
                            textAlign: TextAlign.right,
                            style: AppTextStyle.caption1
                                .of(context)
                                .copyWith(
                                  color: cs.onSurfaceVariant,
                                  fontFeatures: const [
                                    FontFeature.tabularFigures(),
                                  ],
                                ),
                          ),
                        ),
                        const SizedBox(width: 8),
                        Expanded(
                          child: LayoutBuilder(
                            builder: (_, box) {
                              final left = ((d.tempMin - minT) / spanT)
                                  .clamp(0.0, 0.8);
                              final width = ((d.tempMax - d.tempMin) / spanT)
                                  .clamp(0.18, 1.0 - left);
                              return Container(
                                height: 6,
                                decoration: BoxDecoration(
                                  color: cs.onSurface.withValues(alpha: 0.10),
                                  borderRadius: BorderRadius.circular(4),
                                ),
                                child: Align(
                                  alignment: Alignment.centerLeft,
                                  child: Container(
                                    margin: EdgeInsets.only(
                                      left: box.maxWidth * left,
                                    ),
                                    width: box.maxWidth * width,
                                    decoration: BoxDecoration(
                                      gradient: LinearGradient(
                                        colors: [cs.primary, cs.warning],
                                      ),
                                      borderRadius: BorderRadius.circular(4),
                                    ),
                                  ),
                                ),
                              );
                            },
                          ),
                        ),
                        const SizedBox(width: 8),
                        SizedBox(
                          width: 28,
                          child: Text(
                            '${d.tempMax.round()}°',
                            style: AppTextStyle.caption1
                                .of(context, emphasized: true)
                                .copyWith(
                                  color: cs.onSurface,
                                  fontFeatures: const [
                                    FontFeature.tabularFigures(),
                                  ],
                                ),
                          ),
                        ),
                      ],
                    ),
                  ),
              ],
            ),
          ),
        ],
        const SizedBox(height: 12),

        // 8. Personal Site (GitHub Heatmap + Blog)
        SiteCard(
          summary: app.siteSummary,
          onCast: () => app.setControl({'page': 'site'}, okMessage: '站点动态'),
          onRefresh: app.refreshSite,
          onSaveUrl: app.saveSiteUrl,
        ),
      ],
    );
  }
}
