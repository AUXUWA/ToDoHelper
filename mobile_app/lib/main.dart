import 'package:flutter/services.dart';
import 'package:flutter/widgets.dart';
import 'package:flutter_localizations/flutter_localizations.dart';
import 'package:prism_ui/prism_ui.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'core/glass/theme_controller.dart';
import 'core/state/app_controller.dart';
import 'l10n/app_ui_localizations.dart';
import 'shell/home_shell.dart';

Future<void> main() async {
  WidgetsFlutterBinding.ensureInitialized();
  SystemChrome.setEnabledSystemUIMode(SystemUiMode.edgeToEdge);
  final prefs = await SharedPreferences.getInstance();
  runApp(ToDoHelperApp(prefs: prefs));
}

class ToDoHelperApp extends StatefulWidget {
  const ToDoHelperApp({super.key, this.prefs});

  final SharedPreferences? prefs;

  @override
  State<ToDoHelperApp> createState() => _ToDoHelperAppState();
}

class _ToDoHelperAppState extends State<ToDoHelperApp> {
  late final ThemeController _themeController = ThemeController(
    prefs: widget.prefs,
  );
  late final AppController _appController = AppController(prefs: widget.prefs);

  @override
  void initState() {
    super.initState();
    _themeController.attachFrameMetrics();
  }

  @override
  void dispose() {
    _appController.dispose();
    _themeController.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: _themeController,
      builder: (context, _) {
        final lightTheme = _themeController.buildTheme(Brightness.light);
        final darkTheme = _themeController.buildTheme(Brightness.dark);
        return PrismApp(
          debugShowCheckedModeBanner: false,
          title: 'ToDoHelper',
          themeMode: _themeController.themeMode,
          theme: lightTheme,
          darkTheme: darkTheme,
          liquidGlass: _themeController.effectiveLiquidGlass,
          locale: const Locale('zh', 'CN'),
          supportedLocales: const [Locale('zh', 'CN'), Locale('en', 'US')],
          localizationsDelegates: const [
            AppUiLocalizations.delegate,
            GlobalWidgetsLocalizations.delegate,
          ],
          bannerTopInset: 68,
          builder: (context, child) {
            final size = MediaQuery.sizeOf(context);
            return ViewScope(
              size: size,
              isMobile: size.width < 600,
              child: child!,
            );
          },
          home: HomeShell(
            appController: _appController,
            themeController: _themeController,
          ),
        );
      },
    );
  }
}
