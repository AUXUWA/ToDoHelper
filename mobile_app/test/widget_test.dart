import 'package:flutter/widgets.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:prism_ui/prism_ui.dart';
import 'package:todohelper_mobile/core/api/device_client.dart';
import 'package:todohelper_mobile/core/glass/optical_glass_frame_gate.dart';
import 'package:todohelper_mobile/core/parsers/schedule_parser.dart';
import 'package:todohelper_mobile/main.dart';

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
  });
}
