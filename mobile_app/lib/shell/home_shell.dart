import 'package:flutter/services.dart';
import 'package:flutter/widgets.dart';
import 'package:prism_ui/icons/icons.dart';
import 'package:prism_ui/prism_ui.dart';

import '../core/glass/theme_controller.dart';
import '../core/icons/app_glyphs.dart';
import '../core/state/app_controller.dart';
import '../views/ai_voice_view.dart';
import '../views/device_view.dart';
import '../views/remote_view.dart';
import '../views/todos_view.dart';
import '../views/words_view.dart';
import '../widgets/common_widgets.dart';
import '../widgets/device_sheet.dart';
import '../widgets/idle_eyes.dart';

class HomeShell extends StatefulWidget {
  const HomeShell({
    super.key,
    required this.appController,
    required this.themeController,
  });

  final AppController appController;
  final ThemeController themeController;

  @override
  State<HomeShell> createState() => _HomeShellState();
}

class _HomeShellState extends State<HomeShell> with WidgetsBindingObserver {
  int _tabIndex = 0;

  static const List<NavigationDockDestination> _destinations = [
    NavigationDockDestination(glyph: AppGlyphs.remote, label: '遥控'),
    NavigationDockDestination(glyph: AppGlyphs.calendar, label: '日程'),
    NavigationDockDestination(glyph: AppGlyphs.words, label: '词库'),
    NavigationDockDestination(glyph: AppGlyphs.ai, label: 'AI'),
    NavigationDockDestination(glyph: AppGlyphs.device, label: '设备'),
  ];

  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addObserver(this);
    widget.appController.onBanner = _showBanner;
    widget.appController.start();
  }

  @override
  void didChangeAppLifecycleState(AppLifecycleState state) {
    if (state == AppLifecycleState.paused ||
        state == AppLifecycleState.inactive ||
        state == AppLifecycleState.hidden) {
      widget.appController.pauseBackground();
    } else if (state == AppLifecycleState.resumed) {
      widget.appController.resumeBackground();
    }
  }

  @override
  void dispose() {
    WidgetsBinding.instance.removeObserver(this);
    if (widget.appController.onBanner == _showBanner) {
      widget.appController.onBanner = null;
    }
    super.dispose();
  }

  void _showBanner(String msg, BannerLevel level) {
    if (!mounted) return;
    BannerHost.maybeOf(context)?.show(msg, level: level);
  }

  void _switchTab(int index) {
    if (_tabIndex == index) return;
    HapticFeedback.selectionClick();
    setState(() => _tabIndex = index);
  }

  IdleEyesState _badgeEyeState(AppController app) {
    if (app.linkState == LinkState.connecting) return IdleEyesState.syncing;
    if (app.linkState == LinkState.auth) return IdleEyesState.thinking;
    if (app.linkState == LinkState.err) return IdleEyesState.error;
    if (app.happyPulse) return IdleEyesState.happy;
    if (app.focus.state == 'running') return IdleEyesState.focus;
    if (app.control.nightEnabled) return IdleEyesState.sleepy;
    return IdleEyesState.normal;
  }

  @override
  Widget build(BuildContext context) {
    final app = widget.appController;
    final theme = widget.themeController;
    final dockInset = NavigationDock.insetOf(context);

    return ListenableBuilder(
      listenable: Listenable.merge([app, theme]),
      builder: (context, _) {
        final cs = context.colorScheme;
        final isDark = cs.brightness == Brightness.dark;
        final glassOn = LiquidGlassScope.of(context);

        return PrismScaffold(
          bar: _FloatingGlassTopBar(
            app: app,
            theme: theme,
            isDark: isDark,
            glassOn: glassOn,
            badgeEyesState: _badgeEyeState(app),
            onOpenDevices: () => showDeviceManagerSheet(context, app),
          ),
          footInset: dockInset,
          foot: NavigationDock(
            destinations: _destinations,
            selectedIndex: _tabIndex,
            onSelected: _switchTab,
          ),
          body: Stack(
            fit: StackFit.expand,
            children: [
              // Subtle ambient aura at the top so scrolling cards and floating
              // liquid glass capsules refract rich optical depth.
              IgnorePointer(
                child: DecoratedBox(
                  decoration: BoxDecoration(
                    gradient: RadialGradient(
                      center: const Alignment(-0.7, -1.05),
                      radius: 1.25,
                      colors: [
                        cs.primary.withValues(alpha: isDark ? 0.11 : 0.08),
                        cs.primary.withValues(alpha: 0.0),
                      ],
                    ),
                  ),
                ),
              ),
              _AnimatedTabDeck(
                index: _tabIndex,
                children: [
                  RemoteView(
                    app: app,
                    onOpenCalendar: () => _switchTab(1),
                  ),
                  TodosView(app: app),
                  WordsView(app: app),
                  AiVoiceView(app: app),
                  DeviceView(app: app, theme: theme),
                ],
              ),
              // Soft bottom veil under the floating NavigationDock so scrolled
              // text glides cleanly beneath the glass lens.
              Positioned(
                left: 0,
                right: 0,
                bottom: 0,
                height: dockInset + 22,
                child: IgnorePointer(
                  child: DecoratedBox(
                    decoration: BoxDecoration(
                      gradient: LinearGradient(
                        begin: Alignment.topCenter,
                        end: Alignment.bottomCenter,
                        colors: [
                          SurfaceLevel.page.colorOf(cs).withValues(alpha: 0),
                          SurfaceLevel.page
                              .colorOf(cs)
                              .withValues(alpha: isDark ? 0.72 : 0.65),
                        ],
                      ),
                    ),
                  ),
                ),
              ),
            ],
          ),
        );
      },
    );
  }
}

/// Preserves each tab's scroll position while adding a subtle springy opacity
/// and micro-scale transition on tab switch (recent.design craft).
class _AnimatedTabDeck extends StatelessWidget {
  const _AnimatedTabDeck({required this.index, required this.children});

  final int index;
  final List<Widget> children;

  @override
  Widget build(BuildContext context) {
    return Stack(
      fit: StackFit.expand,
      children: [
        for (var i = 0; i < children.length; i++)
          IgnorePointer(
            ignoring: i != index,
            child: AnimatedOpacity(
              opacity: i == index ? 1.0 : 0.0,
              duration: const Duration(milliseconds: 220),
              curve: Curves.easeOutCubic,
              child: AnimatedScale(
                scale: i == index ? 1.0 : 0.985,
                duration: const Duration(milliseconds: 240),
                curve: Curves.easeOutCubic,
                child: TickerMode(
                  enabled: i == index,
                  child: children[i],
                ),
              ),
            ),
          ),
      ],
    );
  }
}

class _FloatingGlassTopBar extends StatelessWidget
    implements PreferredSizeWidget {
  const _FloatingGlassTopBar({
    required this.app,
    required this.theme,
    required this.isDark,
    required this.glassOn,
    required this.badgeEyesState,
    required this.onOpenDevices,
  });

  final AppController app;
  final ThemeController theme;
  final bool isDark;
  final bool glassOn;
  final IdleEyesState badgeEyesState;
  final VoidCallback onOpenDevices;

  @override
  Size get preferredSize => const Size.fromHeight(62);

  @override
  Widget build(BuildContext context) {
    final cs = context.colorScheme;
    final topPad = MediaQuery.paddingOf(context).top;
    final pageBg = SurfaceLevel.page.colorOf(cs);

    final (statusLabel, statusDot, pulsing) = switch (app.linkState) {
      LinkState.ok => ('在线', cs.success, true),
      LinkState.connecting => ('连接中', cs.warning, true),
      LinkState.auth => ('需令牌', cs.warning, false),
      LinkState.err => ('离线', cs.error, false),
    };

    Widget devicePill = PressSurface(
      fill: glassOn
          ? Colors.transparent
          : SurfaceLevel.floatingOf(cs).colorOf(cs),
      shape: AppShape.full,
      padding: const EdgeInsets.fromLTRB(6, 5, 11, 5),
      minimum: const BoxConstraints(minHeight: 42),
      onPressed: () {
        HapticFeedback.selectionClick();
        onOpenDevices();
      },
      child: Row(
        mainAxisSize: MainAxisSize.min,
        children: [
          Container(
            width: 30,
            height: 30,
            decoration: BoxDecoration(
              color: const Color(0xFF0A0E17),
              borderRadius: BorderRadius.circular(15),
            ),
            child: ValueListenableBuilder(
              valueListenable: app.focusNotifier,
              builder: (_, focus, _) {
                final eyeState =
                    (badgeEyesState == IdleEyesState.normal &&
                        focus.state == 'running')
                    ? IdleEyesState.focus
                    : badgeEyesState;
                return IdleEyes(
                  variant: IdleEyesVariant.badge,
                  state: eyeState,
                );
              },
            ),
          ),
          const SizedBox(width: 9),
          Flexible(
            child: Column(
              mainAxisSize: MainAxisSize.min,
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Text(
                  app.activeProfile.name,
                  maxLines: 1,
                  overflow: TextOverflow.ellipsis,
                  style: AppTextStyle.footnote
                      .of(context, emphasized: true)
                      .copyWith(color: cs.onSurface),
                ),
                Row(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    PulsingDot(color: statusDot, active: pulsing, size: 6),
                    const SizedBox(width: 5),
                    Text(
                      statusLabel,
                      style: AppTextStyle.caption2
                          .of(context, emphasized: true)
                          .copyWith(color: cs.onSurfaceVariant),
                    ),
                  ],
                ),
              ],
            ),
          ),
          const SizedBox(width: 6),
          GlyphIcon(Glyphs.chevronDown, size: 14, color: cs.onSurfaceVariant),
        ],
      ),
    );

    if (glassOn) {
      devicePill = ElasticPress(
        child: LiquidGlass(
          style: LiquidGlassStyle.regular(cs),
          borderRadius: AppRadius.full,
          shadows: menuShadows(cs, 0.55),
          child: devicePill,
        ),
      );
    }

    final rightControls = GooSurface(
      glass: glassOn ? LiquidGlassStyle.regular(cs) : null,
      color: SurfaceLevel.floatingOf(cs).colorOf(cs),
      shadows: menuShadows(cs, 0.5),
      child: TonalButtonGroup(
        size: TonalButtonSize.bar,
        children: [
          IconButton(
            tooltip: isDark ? '浅色' : '深色',
            onPressed: () {
              HapticFeedback.selectionClick();
              theme.toggleLightDark(cs.brightness);
            },
            icon: GlyphIcon(
              isDark ? AppGlyphs.sun : AppGlyphs.moon,
              size: 19,
              color: cs.onSurface,
            ),
          ),
          IconButton(
            tooltip: '同步',
            onPressed: () {
              HapticFeedback.lightImpact();
              app.syncAll();
            },
            icon: GlyphIcon(
              AppGlyphs.refresh,
              size: 19,
              color: cs.onSurface,
            ),
          ),
        ],
      ),
    );

    return DecoratedBox(
      decoration: BoxDecoration(
        gradient: LinearGradient(
          begin: Alignment.topCenter,
          end: Alignment.bottomCenter,
          colors: [
            pageBg.withValues(alpha: isDark ? 0.85 : 0.82),
            pageBg.withValues(alpha: 0.0),
          ],
        ),
      ),
      child: Padding(
        padding: EdgeInsets.fromLTRB(16, topPad + 8, 16, 10),
        child: Row(
          mainAxisAlignment: MainAxisAlignment.spaceBetween,
          children: [
            Flexible(child: devicePill),
            const SizedBox(width: 10),
            rightControls,
          ],
        ),
      ),
    );
  }
}
