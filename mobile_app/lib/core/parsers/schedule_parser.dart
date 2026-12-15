import 'dart:convert';
import 'dart:math' as math;

import 'package:flutter/widgets.dart';

import '../models/device_models.dart';

const int kScheduleMaxNodes = 14;
const int kScheduleMaxItems = 96;

const List<Color> kSchedulePalette = [
  Color(0xFF4EA8DE), // 0: Sky Blue
  Color(0xFF30D158), // 1: Emerald
  Color(0xFFF2994A), // 2: Amber
  Color(0xFFBF5AF2), // 3: Violet
  Color(0xFFFF453A), // 4: Coral
  Color(0xFF64D2FF), // 5: Cyan
  Color(0xFFFFD60A), // 6: Gold
  Color(0xFFFF6B8B), // 7: Rose
];

const List<ScheduleNode> kDefaultScheduleNodes = [
  ScheduleNode(node: 1, start: '08:00', end: '08:45'),
  ScheduleNode(node: 2, start: '08:55', end: '09:40'),
  ScheduleNode(node: 3, start: '10:00', end: '10:45'),
  ScheduleNode(node: 4, start: '10:55', end: '11:40'),
  ScheduleNode(node: 5, start: '14:00', end: '14:45'),
  ScheduleNode(node: 6, start: '14:55', end: '15:40'),
  ScheduleNode(node: 7, start: '16:00', end: '16:45'),
  ScheduleNode(node: 8, start: '16:55', end: '17:40'),
  ScheduleNode(node: 9, start: '19:00', end: '19:45'),
  ScheduleNode(node: 10, start: '19:55', end: '20:40'),
  ScheduleNode(node: 11, start: '20:50', end: '21:35'),
  ScheduleNode(node: 12, start: '21:40', end: '22:25'),
  ScheduleNode(node: 13, start: '22:30', end: '23:15'),
  ScheduleNode(node: 14, start: '23:20', end: '23:59'),
];

const List<String> kWeekdayShort = ['一', '二', '三', '四', '五', '六', '日'];

ScheduleData createEmptySchedule() => ScheduleData(
  termName: '默认学期',
  startDate: '',
  maxWeek: 20,
  nodeCount: 12,
  showWeekend: false,
  nodes: kDefaultScheduleNodes.take(12).toList(),
  items: const [],
);

int hashCourseColor(String name) {
  var h = 2166136261;
  for (var i = 0; i < name.length; i++) {
    h ^= name.codeUnitAt(i);
    h = (h * 16777619) & 0xFFFFFFFF;
  }
  return h % kSchedulePalette.length;
}

int parseHhMmToMin(String? raw) {
  if (raw == null) return -1;
  final m = RegExp(r'^(\d{1,2}):(\d{1,2})$').firstMatch(raw.trim());
  if (m == null) return -1;
  final hh = int.tryParse(m.group(1)!) ?? -1;
  final mm = int.tryParse(m.group(2)!) ?? -1;
  if (hh < 0 || hh > 23 || mm < 0 || mm > 59) return -1;
  return hh * 60 + mm;
}

String padHhMm(String? raw, [String fallback = '08:00']) {
  if (raw == null || raw.trim().isEmpty) return fallback;
  final m = RegExp(r'^(\d{1,2}):(\d{1,2})').firstMatch(raw.trim());
  if (m == null) return fallback;
  final hh = (int.tryParse(m.group(1)!) ?? 0).clamp(0, 23);
  final mm = (int.tryParse(m.group(2)!) ?? 0).clamp(0, 59);
  final res =
      '${hh.toString().padLeft(2, '0')}:${mm.toString().padLeft(2, '0')}';
  return res == '00:00' ? fallback : res;
}

String normalizeDateStr(String? raw) {
  if (raw == null) return '';
  final m = RegExp(r'(\d{4})[-/](\d{1,2})[-/](\d{1,2})').firstMatch(raw.trim());
  if (m == null) return '';
  final mo = int.parse(m.group(2)!).toString().padLeft(2, '0');
  final d = int.parse(m.group(3)!).toString().padLeft(2, '0');
  return '${m.group(1)}-$mo-$d';
}

int calcScheduleWeek(String startDate, int maxWeek, [DateTime? now]) {
  final norm = normalizeDateStr(startDate);
  if (norm.isEmpty) return 0;
  final parts = norm.split('-').map(int.parse).toList();
  final startUtc = DateTime.utc(parts[0], parts[1], parts[2]);
  final ref = now ?? DateTime.now();
  final nowUtc = DateTime.utc(ref.year, ref.month, ref.day);
  final diffDays = nowUtc.difference(startUtc).inDays;
  if (diffDays < 0) return 0;
  final week = diffDays ~/ 7 + 1;
  if (week > math.max(1, maxWeek)) return 0;
  return week;
}

bool isItemActiveInWeek(ScheduleItem item, int week) {
  if (week <= 0) return true;
  if (week < item.startWeek || week > item.endWeek) return false;
  if (item.weekType == 1 && week % 2 == 0) return false;
  if (item.weekType == 2 && week % 2 == 1) return false;
  return true;
}

({String start, String end}) resolveItemTimeRange(
  ScheduleItem item,
  List<ScheduleNode> nodes,
) {
  final cs = item.customStart.trim();
  final ce = item.customEnd.trim();
  if (cs.isNotEmpty && ce.isNotEmpty) return (start: cs, end: ce);
  final list = nodes.isEmpty ? kDefaultScheduleNodes : nodes;
  final sIdx = (item.startNode - 1).clamp(0, list.length - 1);
  final eIdx = (item.startNode + item.step - 2).clamp(sIdx, list.length - 1);
  return (start: list[sIdx].start, end: list[eIdx].end);
}

ScheduleItem _clampItem(
  Map<String, dynamic> raw,
  int fallbackId,
  int maxNodes,
) {
  final nameRaw = (raw['name'] ?? '未命名课程').toString().trim();
  final name = nameRaw.isEmpty ? '未命名课程' : nameRaw;
  final startNode = _toInt(raw['start_node'], 1).clamp(1, maxNodes);
  final step = _toInt(raw['step'], 1).clamp(1, maxNodes - startNode + 1);
  final startWeek = _toInt(raw['start_week'], 1).clamp(1, 30);
  final endWeek = _toInt(raw['end_week'], startWeek).clamp(startWeek, 30);
  final day = _toInt(raw['day'], 1).clamp(1, 7);
  final wt = _toInt(raw['week_type']);
  final weekType = (wt == 1 || wt == 2) ? wt : 0;
  final rawColor = raw['color_idx'];
  final colorIdx =
      rawColor is num && rawColor >= 0 && rawColor < kSchedulePalette.length
      ? rawColor.toInt()
      : hashCourseColor(name);

  String clip(String s, int max) => s.length <= max ? s : s.substring(0, max);

  return ScheduleItem(
    id: _toInt(raw['id']) > 0 ? _toInt(raw['id']) : fallbackId,
    name: clip(name, 48),
    room: clip((raw['room'] ?? '').toString().trim(), 32),
    teacher: clip((raw['teacher'] ?? '').toString().trim(), 32),
    day: day,
    startNode: startNode,
    step: step,
    startWeek: startWeek,
    endWeek: endWeek,
    weekType: weekType,
    colorIdx: colorIdx,
    customStart: raw['custom_start'] != null
        ? padHhMm(raw['custom_start'].toString(), '')
        : '',
    customEnd: raw['custom_end'] != null
        ? padHhMm(raw['custom_end'].toString(), '')
        : '',
  );
}

List<ScheduleNode> _buildNodes(List<dynamic> rawNodes, int? nodeCountHint) {
  final byNum = <int, ({String start, String end})>{};
  var maxValid = 0;
  for (var i = 0; i < rawNodes.length; i++) {
    final src = rawNodes[i];
    if (src is! Map) continue;
    final nNum = _toInt(src['node'], i + 1);
    if (nNum < 1 || nNum > kScheduleMaxNodes) continue;
    final st = padHhMm((src['start'] ?? src['startTime'] ?? '').toString(), '');
    final et = padHhMm((src['end'] ?? src['endTime'] ?? '').toString(), '');
    if (st.isNotEmpty && et.isNotEmpty && et.compareTo(st) > 0) {
      byNum[nNum] = (start: st, end: et);
      if (nNum > maxValid) maxValid = nNum;
    }
  }
  final count = (nodeCountHint ?? (maxValid > 0 ? maxValid : 12)).clamp(
    1,
    kScheduleMaxNodes,
  );
  return [
    for (var i = 0; i < count; i++)
      ScheduleNode(
        node: i + 1,
        start: byNum[i + 1]?.start ?? kDefaultScheduleNodes[i].start,
        end: byNum[i + 1]?.end ?? kDefaultScheduleNodes[i].end,
      ),
  ];
}

List<ScheduleItem> _mapWakeupRows(
  List<Map<String, dynamic>> rows,
  Map<String, int> colorMap,
  int maxNodes,
  int maxWeek,
) {
  final items = <ScheduleItem>[];
  var nextId = 1;
  for (final r in rows) {
    if (items.length >= kScheduleMaxItems) break;
    final cid = (r['id'] ?? '').toString();
    final name = (r['courseName'] ?? r['name'] ?? '').toString().trim();
    if (name.isEmpty && cid.isEmpty) continue;
    final displayName = name.isNotEmpty
        ? name
        : '课程 ${cid.isNotEmpty ? cid : nextId}';
    final colorIdx = colorMap.putIfAbsent(
      displayName,
      () => hashCourseColor(displayName),
    );
    final startNode = _toInt(
      r['startNode'] ?? r['start_node'],
      1,
    ).clamp(1, maxNodes);
    final step = _toInt(r['step'], 2).clamp(1, maxNodes - startNode + 1);
    final startWeek = _toInt(r['startWeek'] ?? r['start_week'], 1).clamp(1, 30);
    final endWeek = _toInt(
      r['endWeek'] ?? r['end_week'],
      maxWeek,
    ).clamp(startWeek, maxWeek);
    final wt = _toInt(r['type'] ?? r['week_type']);
    final ownTime = r['ownTime'] == true;
    items.add(
      _clampItem(
        {
          'id': nextId++,
          'name': displayName,
          'room': (r['room'] ?? '').toString(),
          'teacher': (r['teacher'] ?? '').toString(),
          'day': _toInt(r['day'], 1),
          'start_node': startNode,
          'step': step,
          'start_week': startWeek,
          'end_week': endWeek,
          'week_type': (wt == 1 || wt == 2) ? wt : 0,
          'color_idx': colorIdx,
          'custom_start': ownTime
              ? (r['startTime'] ?? '').toString()
              : (r['custom_start'] ?? '').toString(),
          'custom_end': ownTime
              ? (r['endTime'] ?? '').toString()
              : (r['custom_end'] ?? '').toString(),
        },
        nextId,
        maxNodes,
      ),
    );
  }
  return items;
}

String _unescapeIcs(String s) => s
    .replaceAll(RegExp(r'\\n', caseSensitive: false), '\n')
    .replaceAll(r'\,', ',')
    .replaceAll(r'\;', ';')
    .replaceAll(r'\\', r'\');

({DateTime dt, DateTime dayUtc, int hh, int mm})? _parseIcsDt(String val) {
  final m = RegExp(
    r'^(\d{4})(\d{2})(\d{2})(?:T(\d{2})(\d{2})(\d{2})(Z)?)?',
  ).firstMatch(val.trim());
  if (m == null) return null;
  final y = int.parse(m.group(1)!);
  final mo = int.parse(m.group(2)!);
  final d = int.parse(m.group(3)!);
  final hh = m.group(4) != null ? int.parse(m.group(4)!) : 0;
  final mm = m.group(5) != null ? int.parse(m.group(5)!) : 0;
  final ss = m.group(6) != null ? int.parse(m.group(6)!) : 0;
  final isUtc = m.group(7) != null;
  final raw = DateTime.utc(y, mo, d, hh, mm, ss);
  final dt = isUtc ? raw.add(const Duration(hours: 8)) : raw;
  return (
    dt: dt,
    dayUtc: DateTime.utc(dt.year, dt.month, dt.day),
    hh: dt.hour,
    mm: dt.minute,
  );
}

ScheduleData _parseIcsSchedule(String text) {
  final unfolded = text.replaceAll(RegExp(r'\r?\n[ \t]'), '');
  final rawLines = unfolded.split(RegExp(r'\r?\n'));
  final events = <Map<String, dynamic>>[];
  Map<String, dynamic>? cur;
  var inAlarm = false;

  for (final raw in rawLines) {
    final line = raw.trim();
    if (line.isEmpty) continue;
    if (line == 'BEGIN:VEVENT') {
      cur = {};
      inAlarm = false;
      continue;
    }
    if (line == 'END:VEVENT') {
      if (cur != null && cur['summary'] != null && cur['dtstart'] != null) {
        events.add(cur);
      }
      cur = null;
      inAlarm = false;
      continue;
    }
    if (cur == null) continue;
    if (line == 'BEGIN:VALARM') {
      inAlarm = true;
      continue;
    }
    if (line == 'END:VALARM') {
      inAlarm = false;
      continue;
    }
    if (inAlarm) continue;
    final ci = line.indexOf(':');
    if (ci < 0) continue;
    final key = line.substring(0, ci).split(';').first.toUpperCase();
    final val = line.substring(ci + 1);
    if (key == 'SUMMARY') {
      cur['summary'] = _unescapeIcs(val).trim();
    } else if (key == 'DTSTART') {
      cur['dtstart'] = _parseIcsDt(val);
    } else if (key == 'DTEND') {
      cur['dtend'] = _parseIcsDt(val);
    } else if (key == 'RRULE') {
      cur['rrule'] = val;
    } else if (key == 'LOCATION') {
      cur['location'] = _unescapeIcs(val).trim();
    } else if (key == 'DESCRIPTION') {
      cur['description'] = _unescapeIcs(val);
    }
  }
  if (events.isEmpty) {
    throw const FormatException('ICS 文件中未找到有效课程事件');
  }

  var minDay = (events.first['dtstart'] as ({DateTime dt, DateTime dayUtc, int hh, int mm})).dayUtc;
  for (final ev in events) {
    final d = (ev['dtstart'] as ({DateTime dt, DateTime dayUtc, int hh, int mm})).dayUtc;
    if (d.isBefore(minDay)) minDay = d;
  }
  final termMon = minDay.subtract(Duration(days: minDay.weekday - 1));
  final startDate =
      '${termMon.year}-${termMon.month.toString().padLeft(2, '0')}-${termMon.day.toString().padLeft(2, '0')}';

  final items = <ScheduleItem>[];
  var maxEndW = 16;
  var maxEndNode = 10;

  for (final ev in events) {
    if (items.length >= kScheduleMaxItems) break;
    final ds = ev['dtstart'] as ({DateTime dt, DateTime dayUtc, int hh, int mm});
    final de = ev['dtend'] as ({DateTime dt, DateTime dayUtc, int hh, int mm})?;
    final day = ds.dayUtc.weekday; // 1=Mon..7=Sun
    final sw = (ds.dayUtc.difference(termMon).inDays ~/ 7 + 1).clamp(1, 30);
    var ew = sw;
    var interval = 1;
    final rrule = ev['rrule'] as String?;
    if (rrule != null) {
      final im = RegExp(r'INTERVAL=(\d+)', caseSensitive: false).firstMatch(rrule);
      if (im != null) interval = math.max(1, int.parse(im.group(1)!));
      final um = RegExp(r'UNTIL=([0-9TZ]+)', caseSensitive: false).firstMatch(rrule);
      final cm = RegExp(r'COUNT=(\d+)', caseSensitive: false).firstMatch(rrule);
      if (um != null) {
        final udt = _parseIcsDt(um.group(1)!);
        if (udt != null && !udt.dt.isBefore(ds.dt)) {
          var last = ds.dt;
          final stepDur = Duration(days: interval * 7);
          while (!last.add(stepDur).isAfter(udt.dt)) {
            last = last.add(stepDur);
          }
          final lastDay = DateTime.utc(last.year, last.month, last.day);
          ew = (lastDay.difference(termMon).inDays ~/ 7 + 1).clamp(sw, 30);
        }
      } else if (cm != null) {
        final count = math.max(1, int.parse(cm.group(1)!));
        ew = (sw + (count - 1) * interval).clamp(sw, 30);
      }
    }
    final wt = interval == 2 ? (sw.isOdd ? 1 : 2) : 0;
    var snode = 1;
    var step = 2;
    var room = '';
    var teacher = '';
    final desc = ev['description'] as String?;
    final dlines = desc != null ? desc.split(RegExp(r'\r?\n')) : const <String>[];
    final nm = dlines.isNotEmpty
        ? RegExp(r'第\s*(\d+)\s*(?:[-~到至]\s*(\d+))?\s*节').firstMatch(dlines[0])
        : null;
    if (nm != null) {
      snode = int.parse(nm.group(1)!).clamp(1, kScheduleMaxNodes);
      final enode = nm.group(2) != null
          ? int.parse(nm.group(2)!).clamp(snode, kScheduleMaxNodes)
          : snode;
      step = (enode - snode + 1).clamp(1, 6);
      room = dlines.length > 1 ? dlines[1].trim() : '';
      teacher = dlines.length > 2 ? dlines[2].trim() : '';
    } else {
      final startMin = ds.hh * 60 + ds.mm;
      var best = 1;
      var bestDiff = 1 << 30;
      for (var i = 0; i < kDefaultScheduleNodes.length; i++) {
        final nMin = parseHhMmToMin(kDefaultScheduleNodes[i].start);
        if (nMin >= 0 && (nMin - startMin).abs() < bestDiff) {
          bestDiff = (nMin - startMin).abs();
          best = i + 1;
        }
      }
      snode = best;
      if (de != null) {
        final dur = (de.hh * 60 + de.mm) - startMin;
        step = (dur / 50).round().clamp(1, 6);
      }
      room = (ev['location'] ?? '').toString();
    }
    if (ew > maxEndW) maxEndW = ew;
    if (snode + step - 1 > maxEndNode) maxEndNode = snode + step - 1;
    final summary = ev['summary'].toString();
    items.add(
      _clampItem(
        {
          'id': items.length + 1,
          'name': summary,
          'room': room,
          'teacher': teacher,
          'day': day,
          'start_node': snode,
          'step': step,
          'start_week': sw,
          'end_week': ew,
          'week_type': wt,
          'color_idx': hashCourseColor(summary),
        },
        items.length + 1,
        kScheduleMaxNodes,
      ),
    );
  }
  final nc = maxEndNode.clamp(12, kScheduleMaxNodes);
  return ScheduleData(
    termName: '导入课表',
    startDate: startDate,
    maxWeek: maxEndW.clamp(1, 30),
    nodeCount: nc,
    showWeekend: items.any((it) => it.day > 5),
    nodes: kDefaultScheduleNodes.take(nc).toList(),
    items: items,
  );
}

/// Parses WakeUp 5-line `.wakeup_schedule`, `.ics` iCalendar, native JSON,
/// or flat course array into [ScheduleData].
ScheduleData parseScheduleText(String rawText) {
  final text = rawText.replaceFirst(RegExp(r'^\uFEFF'), '').trim();
  if (text.isEmpty) {
    throw const FormatException('导入内容为空');
  }
  if (RegExp(r'BEGIN:VCALENDAR', caseSensitive: false).hasMatch(text)) {
    return _parseIcsSchedule(text);
  }

  final lines = text
      .split(RegExp(r'\r?\n'))
      .map((l) => l.trim())
      .where((l) => l.isNotEmpty)
      .toList();

  // Format A: WakeUp 5-line JSON lines
  if (lines.length >= 5 && lines[0].startsWith('{') && lines[1].startsWith('[')) {
    final nodesArr = jsonDecode(lines[1]) as List<dynamic>;
    final tableCfg = jsonDecode(lines[2]) as Map<String, dynamic>;
    final courseDefs = (jsonDecode(lines[3]) as List<dynamic>)
        .whereType<Map<String, dynamic>>()
        .toList();
    final courseEntries = (jsonDecode(lines[4]) as List<dynamic>)
        .whereType<Map<String, dynamic>>()
        .toList();

    final maxWeek = _toInt(tableCfg['maxWeek'], 20).clamp(1, 30);
    final hint = _toInt(tableCfg['nodes']);
    final nodes = _buildNodes(nodesArr, hint >= 1 ? hint : null);

    final defById = <String, Map<String, dynamic>>{};
    final colorMap = <String, int>{};
    for (final def in courseDefs) {
      final id = (def['id'] ?? '').toString();
      final name = (def['courseName'] ?? '').toString().trim();
      if (id.isNotEmpty) defById[id] = def;
      if (name.isNotEmpty) {
        colorMap.putIfAbsent(name, () => hashCourseColor(name));
      }
    }

    final merged = <Map<String, dynamic>>[];
    for (final entry in courseEntries) {
      final def = defById[(entry['id'] ?? '').toString()];
      merged.add({
        ...?def,
        ...entry,
        'courseName':
            def?['courseName'] ?? entry['courseName'] ?? entry['name'] ?? '',
      });
    }

    final items = _mapWakeupRows(merged, colorMap, nodes.length, maxWeek);
    final rawTerm = (tableCfg['tableName'] ?? 'WakeUp 课表').toString().trim();
    return ScheduleData(
      termName: rawTerm.isEmpty
          ? 'WakeUp 课表'
          : (rawTerm.length > 32 ? rawTerm.substring(0, 32) : rawTerm),
      startDate: normalizeDateStr((tableCfg['startDate'] ?? '').toString()),
      maxWeek: maxWeek,
      nodeCount: nodes.length,
      showWeekend:
          tableCfg['showSat'] == true ||
          tableCfg['showSun'] == true ||
          items.any((it) => it.day > 5),
      nodes: nodes,
      items: items,
    );
  }

  // Format B / C: JSON object or flat array
  final parsed = jsonDecode(text);
  if (parsed is List) {
    final colorMap = <String, int>{};
    final items = _mapWakeupRows(
      parsed.whereType<Map<String, dynamic>>().toList(),
      colorMap,
      12,
      20,
    );
    return ScheduleData(
      termName: '导入课表',
      startDate: '',
      maxWeek: 20,
      nodeCount: 12,
      showWeekend: items.any((it) => it.day > 5),
      nodes: kDefaultScheduleNodes.take(12).toList(),
      items: items,
    );
  }

  if (parsed is Map<String, dynamic>) {
    final rawNodes = parsed['nodes'] is List ? parsed['nodes'] as List : const [];
    final maxWeek = _toInt(parsed['max_week'] ?? parsed['maxWeek'], 20).clamp(1, 30);
    final ncHint = _toInt(parsed['node_count'] ?? parsed['nodeCount']);
    final nodes = _buildNodes(rawNodes, ncHint >= 1 ? ncHint : null);
    final rawItems = parsed['items'] is List
        ? parsed['items'] as List
        : parsed['courses'] is List
        ? parsed['courses'] as List
        : const [];
    final colorMap = <String, int>{};
    final items = _mapWakeupRows(
      rawItems.whereType<Map<String, dynamic>>().toList(),
      colorMap,
      nodes.length,
      maxWeek,
    );
    final rawTerm = (parsed['term_name'] ?? parsed['termName'] ?? '我的课表')
        .toString()
        .trim();
    return ScheduleData(
      termName: rawTerm.isEmpty
          ? '我的课表'
          : (rawTerm.length > 32 ? rawTerm.substring(0, 32) : rawTerm),
      startDate: normalizeDateStr(
        (parsed['start_date'] ?? parsed['startDate'] ?? '').toString(),
      ),
      maxWeek: maxWeek,
      nodeCount: nodes.length,
      showWeekend: parsed.containsKey('show_weekend')
          ? parsed['show_weekend'] == true
          : items.any((it) => it.day > 5),
      nodes: nodes,
      items: items,
    );
  }

  throw const FormatException('无法识别的课表格式，请使用 .wakeup_schedule、.ics 或 JSON');
}

int _toInt(Object? v, [int fallback = 0]) {
  if (v is int) return v;
  if (v is num) return v.toInt();
  if (v is String) return int.tryParse(v.trim()) ?? fallback;
  return fallback;
}
