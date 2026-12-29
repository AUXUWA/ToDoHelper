import 'package:flutter/widgets.dart';
import 'package:flutter_localizations/flutter_localizations.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:prism_ui/prism_ui.dart';
import 'package:todohelper_mobile/core/api/device_client.dart';
import 'package:todohelper_mobile/core/glass/optical_glass_frame_gate.dart';
import 'package:todohelper_mobile/core/glass/theme_controller.dart';
import 'package:todohelper_mobile/core/models/device_models.dart';
import 'package:todohelper_mobile/core/parsers/schedule_parser.dart';
import 'package:todohelper_mobile/core/state/app_controller.dart';
import 'package:todohelper_mobile/l10n/app_ui_localizations.dart';
import 'package:todohelper_mobile/main.dart';
import 'package:todohelper_mobile/views/todos_view.dart';
import 'package:todohelper_mobile/widgets/common_widgets.dart';

void main() {
  test('OpticalGlassFrameGate keeps ultra on 60fps and downgrades on sustained jank', () {
    final gate = OpticalGlassFrameGate(
      frameBudgetMs: 16.67,
      confirmationWindows: 2,
    );
    // Warmup + healthy 60fps frames
    for (var i = 0; i < 80; i++) {
      gate.onFrame(8.0);
    }
    expect(gate.isDowngraded, isFalse);

    // 2 consecutive slow windows trigger downgrade
    for (var i = 0; i < 120; i++) {
      gate.onFrame(28.0);
    }
    expect(gate.isDowngraded, isTrue);

    gate.reset();
    expect(gate.isDowngraded, isFalse);
  });

  test('schedule_parser parses WakeUp 5-line format and ICS calendar', () {
    const wakeupSample = '''
{"courseLen":45}
[{"node":1,"startTime":"08:00","endTime":"08:45"},{"node":2,"startTime":"08:55","endTime":"09:40"}]
{"tableName":"2026秋","startDate":"2026-09-07","maxWeek":16,"nodes":12}
[{"id":1,"courseName":"嵌入式系统"}]
[{"id":1,"day":1,"startNode":1,"step":2,"startWeek":1,"endWeek":16,"type":0,"room":"主楼302","teacher":"王老师"}]
''';
    final s1 = parseScheduleText(wakeupSample);
    expect(s1.termName, '2026秋');
    expect(s1.items.length, 1);
    expect(s1.items.first.name, '嵌入式系统');
    expect(s1.items.first.room, '主楼302');

    const icsSample = '''
BEGIN:VCALENDAR
BEGIN:VEVENT
SUMMARY:数字信号处理
DTSTART:20260908T100000
DTEND:20260908T114000
RRULE:FREQ=WEEKLY;COUNT=16
LOCATION:教二105
END:VEVENT
END:VCALENDAR
''';
    final s2 = parseScheduleText(icsSample);
    expect(s2.items.length, 1);
    expect(s2.items.first.name, '数字信号处理');
    expect(s2.items.first.room, '教二105');
  });

  test('normalizeBaseUrl defaults LAN hosts to http and public hosts to https', () {
    expect(normalizeBaseUrl('todohelper.local'), 'http://todohelper.local');
    expect(normalizeBaseUrl('192.168.1.50/'), 'http://192.168.1.50');
    expect(normalizeBaseUrl('relay.example.com'), 'https://relay.example.com');
  });

  testWidgets('ToDoHelperApp mounts PrismApp + LiquidGlassHost + NavigationDock', (
    tester,
  ) async {
    tester.view.physicalSize = const Size(412 * 2, 915 * 2);
    tester.view.devicePixelRatio = 2.0;
    addTearDown(tester.view.reset);

    await tester.pumpWidget(const ToDoHelperApp());
    await tester.pump(const Duration(milliseconds: 100));
    expect(tester.takeException(), isNull, reason: 'initial RemoteView render');

    expect(find.byType(PrismApp), findsOneWidget);
    expect(find.byType(LiquidGlassHost), findsWidgets);
    expect(find.byType(NavigationDock), findsOneWidget);
    expect(find.text('遥控'), findsWidgets);
    expect(find.text('日程'), findsWidgets);
    expect(find.text('词库'), findsWidgets);
    expect(find.text('AI'), findsWidgets);
    expect(find.text('设备'), findsWidgets);

    // Switch across tabs to ensure all 5 views build cleanly without exceptions
    for (final label in ['日程', '词库', 'AI', '设备', '遥控']) {
      await tester.tap(find.text(label).last, warnIfMissed: false);
      await tester.pump(const Duration(milliseconds: 220));
      expect(tester.takeException(), isNull, reason: 'tab $label render');
    }

    // Verify every GridView across all views explicitly sets EdgeInsets.zero and primary: false
    final gridViews = tester
        .widgetList<GridView>(find.byType(GridView, skipOffstage: false))
        .toList();
    expect(gridViews.length, greaterThanOrEqualTo(4));
    for (final gv in gridViews) {
      expect(gv.padding, EdgeInsets.zero);
      expect(gv.primary, isFalse);
    }

    // Also switch AI view to 语音播报 so its 4x2 TTS GridView is mounted & verified
    await tester.tap(find.text('AI').last, warnIfMissed: false);
    await tester.pump(const Duration(milliseconds: 220));
    await tester.tap(find.text('语音播报'), warnIfMissed: false);
    await tester.pump(const Duration(milliseconds: 160));
    expect(tester.takeException(), isNull);
    for (final gv in tester.widgetList<GridView>(find.byType(GridView))) {
      expect(gv.padding, EdgeInsets.zero);
      expect(gv.primary, isFalse);
    }
  });

  testWidgets('TodosView calendar baseline/week paging and grid timetable render cleanly', (
    tester,
  ) async {
    tester.view.physicalSize = const Size(412 * 2, 915 * 2);
    tester.view.devicePixelRatio = 2.0;
    addTearDown(tester.view.reset);

    final app = AppController();
    addTearDown(app.dispose);
    final now = DateTime.now();
    final todayTs = DateTime(now.year, now.month, now.day, 18).millisecondsSinceEpoch ~/ 1000;
    app.todos = [
      TodoItem(id: 1, title: '提交实验报告', dueTs: todayTs, priority: 2),
    ];

    final themeCtrl = ThemeController();
    addTearDown(themeCtrl.dispose);

    await tester.pumpWidget(
      PrismApp(
        theme: themeCtrl.buildTheme(Brightness.light),
        locale: const Locale('zh', 'CN'),
        supportedLocales: const [Locale('zh', 'CN'), Locale('en', 'US')],
        localizationsDelegates: const [
          AppUiLocalizations.delegate,
          GlobalWidgetsLocalizations.delegate,
        ],
        builder: (context, child) {
          final size = MediaQuery.sizeOf(context);
          return ViewScope(
            size: size,
            isMobile: size.width < 600,
            child: child!,
          );
        },
        home: PrismScaffold(
          bar: const PreferredSize(
            preferredSize: Size.fromHeight(54),
            child: AppBar(title: Text('日程')),
          ),
          body: TodosView(app: app),
        ),
      ),
    );
    await tester.pump(const Duration(milliseconds: 100));
    expect(tester.takeException(), isNull);

    // Calendar GridView must have EdgeInsets.zero (no ~100px top padding)
    final calGrid = tester.widget<GridView>(find.byType(GridView));
    expect(calGrid.padding, EdgeInsets.zero);
    expect(calGrid.primary, isFalse);

    // Date numbers in the same week row must share the exact same Y baseline
    // even when one date has todo dots and another does not.
    final weekStart = DateTime(now.year, now.month, now.day).subtract(
      Duration(days: DateTime(now.year, now.month, now.day).weekday % 7),
    );
    final d0 = weekStart.day;
    final d1 = weekStart.add(const Duration(days: 1)).day;
    final y0 = tester.getTopLeft(find.text('$d0').first).dy;
    final y1 = tester.getTopLeft(find.text('$d1').first).dy;
    expect((y0 - y1).abs(), lessThan(0.5));

    // Week view forward paging moves by 7 days and reveals '今' button
    final nextWeekDay = weekStart.add(const Duration(days: 7)).day;
    await tester.tap(find.byType(SmallActionButton).at(1));
    await tester.pump(const Duration(milliseconds: 160));
    expect(find.text('$nextWeekDay'), findsWidgets);
    expect(find.text('今'), findsOneWidget);
    await tester.tap(find.text('今'));
    await tester.pump(const Duration(milliseconds: 160));
    expect(find.text('今'), findsNothing);

    // Async schedule arrival should auto-sync _viewWeek to currentWeek (5)
    app.updateSchedule(
      ScheduleData(
        termName: '2026秋',
        startDate: '2026-09-07',
        maxWeek: 16,
        nodeCount: 12,
        currentWeek: 5,
        showWeekend: false,
        nodes: kDefaultScheduleNodes.take(12).toList(),
        items: const [
          ScheduleItem(
            id: 1,
            name: '高等数学',
            room: '教一201',
            teacher: '李教授',
            day: 1,
            startNode: 1,
            step: 2,
            startWeek: 1,
            endWeek: 16,
            colorIdx: 0,
          ),
          ScheduleItem(
            id: 2,
            name: '嵌入式系统设计',
            room: '实验楼305',
            teacher: '王老师',
            day: 3,
            startNode: 5,
            step: 2,
            startWeek: 1,
            endWeek: 16,
            colorIdx: 1,
          ),
        ],
      ),
    );
    await tester.pump(const Duration(milliseconds: 100));

    // Switch to 课表 subtab -> default classic grid view on 第 5 周
    await tester.tap(find.textContaining('课表'));
    await tester.pump(const Duration(milliseconds: 160));
    expect(tester.takeException(), isNull);
    expect(find.text('第 5 周'), findsOneWidget);
    expect(find.text('本周'), findsOneWidget);
    expect(find.text('高等数学'), findsOneWidget);
    expect(find.text('教一201'), findsOneWidget);

    // Tap course block to open detail bottom sheet
    await tester.tap(find.text('高等数学'));
    await tester.pump(const Duration(milliseconds: 300));
    expect(tester.takeException(), isNull);
    expect(find.text('李教授'), findsOneWidget);
    expect(find.text('第 1–16 周 · 全周'), findsOneWidget);

    // Dismiss sheet & toggle 5天/7天 and 列表/格子
    Navigator.of(tester.element(find.text('李教授'))).pop();
    await tester.pump(const Duration(milliseconds: 250));
    await tester.tap(find.text('5天'));
    await tester.pump(const Duration(milliseconds: 100));
    expect(find.text('周六'), findsOneWidget);
    expect(find.text('周日'), findsOneWidget);
    await tester.tap(find.text('列表'));
    await tester.pump(const Duration(milliseconds: 100));
    expect(tester.takeException(), isNull);
  });

  testWidgets('MetricTile scales long MAC address without truncation', (
    tester,
  ) async {
    final themeCtrl = ThemeController();
    addTearDown(themeCtrl.dispose);
    await tester.pumpWidget(
      PrismApp(
        theme: themeCtrl.buildTheme(Brightness.light),
        home: const SizedBox(
          width: 150,
          child: MetricTile(label: 'MAC', value: 'AA:BB:CC:DD:EE:FF'),
        ),
      ),
    );
    expect(tester.takeException(), isNull);
    expect(find.byType(FittedBox), findsOneWidget);
    expect(find.text('AA:BB:CC:DD:EE:FF'), findsOneWidget);
  });
}
