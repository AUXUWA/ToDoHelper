import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/services.dart';
import 'package:flutter/widgets.dart';
import 'package:prism_ui/icons/icons.dart';
import 'package:prism_ui/prism_ui.dart';

import '../core/icons/app_glyphs.dart';
import '../core/models/device_models.dart';
import '../core/parsers/schedule_parser.dart';
import '../core/state/app_controller.dart';
import '../widgets/common_widgets.dart';

class TodosView extends StatefulWidget {
  const TodosView({super.key, required this.app});

  final AppController app;

  @override
  State<TodosView> createState() => _TodosViewState();
}

class _TodosViewState extends State<TodosView> {
  String _subTab = 'todo'; // todo | schedule
  String _filter = 'open'; // all | open | done
  bool _monthExpanded = false;
  int _calYear = DateTime.now().year;
  int _calMonth = DateTime.now().month;
  late DateTime _weekCursor = _todayDateOnly();
  String? _selectedDate;
  int _priority = 0;
  bool _busyAdd = false;
  int? _armedDeleteId;

  // Schedule state
  int _viewWeek = 1;
  int _selectedDay = 0; // 0 = all week, 1..7 = Mon..Sun
  bool _busySchedule = false;
  bool _weekSynced = false;
  bool _userChangedWeek = false;
  bool _gridMode = true;
  bool? _weekendOverride;

  final _titleCtrl = TextEditingController();
  final _searchCtrl = TextEditingController();

  static DateTime _todayDateOnly() {
    final n = DateTime.now();
    return DateTime(n.year, n.month, n.day);
  }

  @override
  void initState() {
    super.initState();
    widget.app.addListener(_onAppChanged);
    _syncDefaultWeek();
  }

  @override
  void didUpdateWidget(covariant TodosView oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (oldWidget.app != widget.app) {
      oldWidget.app.removeListener(_onAppChanged);
      widget.app.addListener(_onAppChanged);
      _weekSynced = false;
      _syncDefaultWeek();
    } else if (!_weekSynced && !_userChangedWeek) {
      _syncDefaultWeek();
    }
  }

  void _onAppChanged() {
    if (!mounted) return;
    if (!_weekSynced && !_userChangedWeek && widget.app.schedule != null) {
      setState(() => _syncDefaultWeek());
    }
  }

  void _syncDefaultWeek({bool force = false}) {
    final s = widget.app.schedule;
    if (s == null) return;
    if (!force && (_weekSynced || _userChangedWeek)) return;
    final w = s.currentWeek ?? calcScheduleWeek(s.startDate, s.maxWeek);
    if (w > 0) {
      _viewWeek = w.clamp(1, s.maxWeek);
      _weekSynced = true;
    } else if (force) {
      _viewWeek = 1;
    }
  }

  @override
  void dispose() {
    widget.app.removeListener(_onAppChanged);
    _titleCtrl.dispose();
    _searchCtrl.dispose();
    super.dispose();
  }

  String _toDateKey(int y, int m, int d) =>
      '$y-${m.toString().padLeft(2, '0')}-${d.toString().padLeft(2, '0')}';

  DateTime? _parseDateKey(String? key) {
    if (key == null || key.isEmpty) return null;
    final parts = key.split('-').map(int.tryParse).toList();
    if (parts.length != 3 || parts.any((e) => e == null)) return null;
    return DateTime(parts[0]!, parts[1]!, parts[2]!);
  }

  String? _dateKeyFromTs(int ts) {
    if (ts <= 0) return null;
    final d = DateTime.fromMillisecondsSinceEpoch(ts * 1000);
    return _toDateKey(d.year, d.month, d.day);
  }

  int _dateKeyToTs(String? key) {
    if (key == null || key.isEmpty) return 0;
    final parts = key.split('-').map(int.tryParse).toList();
    if (parts.length != 3 || parts.any((e) => e == null)) return 0;
    return DateTime(parts[0]!, parts[1]!, parts[2]!, 18, 0)
            .millisecondsSinceEpoch ~/
        1000;
  }

  void _shiftMonth(int delta) {
    var m = _calMonth + delta;
    var y = _calYear;
    while (m < 1) {
      m += 12;
      y--;
    }
    while (m > 12) {
      m -= 12;
      y++;
    }
    final today = _todayDateOnly();
    setState(() {
      _calYear = y;
      _calMonth = m;
      if (_weekCursor.year != y || _weekCursor.month != m) {
        _weekCursor = (y == today.year && m == today.month)
            ? today
            : DateTime(y, m, 1);
      }
    });
  }

  void _shiftWeek(int delta) {
    final next = _weekCursor.add(Duration(days: 7 * delta));
    setState(() {
      _weekCursor = next;
      _calYear = next.year;
      _calMonth = next.month;
    });
  }

  void _toggleMonthExpanded() {
    setState(() {
      _monthExpanded = !_monthExpanded;
      if (!_monthExpanded) {
        final sel = _parseDateKey(_selectedDate);
        final today = _todayDateOnly();
        if (sel != null) {
          _weekCursor = sel;
          _calYear = sel.year;
          _calMonth = sel.month;
        } else if (_calYear == today.year && _calMonth == today.month) {
          _weekCursor = today;
        } else if (_weekCursor.year != _calYear ||
            _weekCursor.month != _calMonth) {
          _weekCursor = DateTime(_calYear, _calMonth, 1);
        }
      }
    });
  }

  void _jumpToToday() {
    final today = _todayDateOnly();
    final todayKey = _toDateKey(today.year, today.month, today.day);
    HapticFeedback.selectionClick();
    setState(() {
      _calYear = today.year;
      _calMonth = today.month;
      _weekCursor = today;
      if (_selectedDate != null) {
        _selectedDate = todayKey;
      }
    });
  }

  Future<void> _handleAddTodo() async {
    final title = _titleCtrl.text.trim();
    if (title.isEmpty || _busyAdd) return;
    HapticFeedback.lightImpact();
    setState(() => _busyAdd = true);
    try {
      await widget.app.client.addTodo(
        title: title,
        dueTs: _dateKeyToTs(_selectedDate),
        priority: _priority,
      );
      _titleCtrl.clear();
      _priority = 0;
      await widget.app.reloadTodos();
      widget.app.notify('已添加', level: BannerLevel.success);
    } catch (e) {
      widget.app.notify(e.toString(), level: BannerLevel.error);
    } finally {
      if (mounted) setState(() => _busyAdd = false);
    }
  }

  Future<void> _handleToggle(TodoItem item) async {
    HapticFeedback.selectionClick();
    try {
      await widget.app.client.toggleTodo(item.id, !item.done);
      await widget.app.reloadTodos();
    } catch (e) {
      widget.app.notify(e.toString(), level: BannerLevel.error);
    }
  }

  Future<void> _handleDelete(int id) async {
    if (_armedDeleteId != id) {
      HapticFeedback.selectionClick();
      setState(() => _armedDeleteId = id);
      Timer(const Duration(seconds: 3), () {
        if (mounted && _armedDeleteId == id) {
          setState(() => _armedDeleteId = null);
        }
      });
      return;
    }
    setState(() => _armedDeleteId = null);
    try {
      await widget.app.client.deleteTodo(id);
      await widget.app.reloadTodos();
      widget.app.notify('已删除', level: BannerLevel.success);
    } catch (e) {
      widget.app.notify(e.toString(), level: BannerLevel.error);
    }
  }

  void _openTodoEditorSheet(TodoItem? existing) {
    final titleCtrl = TextEditingController(text: existing?.title ?? '');
    final descCtrl = TextEditingController(text: existing?.desc ?? '');
    DateTime? initDt;
    if (existing != null && existing.dueTs > 0) {
      initDt = DateTime.fromMillisecondsSinceEpoch(existing.dueTs * 1000);
    } else if (existing == null && _selectedDate != null) {
      final parsed = _parseDateKey(_selectedDate);
      if (parsed != null) {
        initDt = DateTime(parsed.year, parsed.month, parsed.day, 18, 0);
      }
    }
    final dateCtrl = TextEditingController(
      text: initDt != null
          ? _toDateKey(initDt.year, initDt.month, initDt.day)
          : '',
    );
    final timeCtrl = TextEditingController(
      text: initDt != null
          ? '${initDt.hour.toString().padLeft(2, '0')}:${initDt.minute.toString().padLeft(2, '0')}'
          : '18:00',
    );
    var pri = existing?.priority ?? _priority;
    var repeat = existing?.repeat ?? 'none';
    var saving = false;

    int parseDueTs() {
      final dStr = dateCtrl.text.trim();
      if (dStr.isEmpty) return 0;
      final d = _parseDateKey(dStr);
      if (d == null) return 0;
      var hh = 18;
      var mm = 0;
      final tParts = timeCtrl.text.trim().split(':');
      if (tParts.length == 2) {
        hh = (int.tryParse(tParts[0]) ?? 18).clamp(0, 23);
        mm = (int.tryParse(tParts[1]) ?? 0).clamp(0, 59);
      }
      return DateTime(d.year, d.month, d.day, hh, mm).millisecondsSinceEpoch ~/
          1000;
    }

    showSheet<void>(
      context: context,
      builder: (ctx) => StatefulBuilder(
        builder: (ctx, setS) {
          final cs = ctx.colorScheme;
          return PrismScaffold(
            bar: PreferredSize(
              preferredSize: const Size.fromHeight(54),
              child: AppBar(
                title: Text(existing == null ? '新建待办' : '编辑待办'),
                actions: [
                  if (existing != null) ...[
                    SmallActionButton(
                      glyph: AppGlyphs.trash,
                      destructive: true,
                      onPressed: saving
                          ? null
                          : () async {
                              setS(() => saving = true);
                              try {
                                await widget.app.client.deleteTodo(existing.id);
                                await widget.app.reloadTodos();
                                if (ctx.mounted) Navigator.of(ctx).pop();
                                widget.app.notify(
                                  '已删除',
                                  level: BannerLevel.success,
                                );
                              } catch (e) {
                                widget.app.notify(
                                  e.toString(),
                                  level: BannerLevel.error,
                                );
                              } finally {
                                if (ctx.mounted) setS(() => saving = false);
                              }
                            },
                    ),
                    const SizedBox(width: 12),
                  ],
                ],
              ),
            ),
            body: SingleChildScrollView(
              padding: const EdgeInsets.fromLTRB(16, 12, 16, 28),
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  TextField(
                    controller: titleCtrl,
                    decoration: const InputDecoration(hintText: '待办标题（必填）'),
                  ),
                  const SizedBox(height: 10),
                  TextField(
                    controller: descCtrl,
                    maxLines: 3,
                    decoration: const InputDecoration(hintText: '备注详情（可选）'),
                  ),
                  const SizedBox(height: 12),
                  Row(
                    children: [
                      Expanded(
                        flex: 3,
                        child: TextField(
                          controller: dateCtrl,
                          decoration: const InputDecoration(
                            hintText: '截止日期 YYYY-MM-DD',
                          ),
                        ),
                      ),
                      const SizedBox(width: 8),
                      Expanded(
                        flex: 2,
                        child: TextField(
                          controller: timeCtrl,
                          decoration: const InputDecoration(hintText: 'HH:MM'),
                        ),
                      ),
                    ],
                  ),
                  const SizedBox(height: 8),
                  Wrap(
                    spacing: 6,
                    runSpacing: 6,
                    children: [
                      SmallActionButton(
                        label: '今天 18:00',
                        onPressed: () {
                          final n = DateTime.now();
                          dateCtrl.text = _toDateKey(n.year, n.month, n.day);
                          timeCtrl.text = '18:00';
                          setS(() {});
                        },
                      ),
                      SmallActionButton(
                        label: '明天 09:00',
                        onPressed: () {
                          final n = DateTime.now().add(const Duration(days: 1));
                          dateCtrl.text = _toDateKey(n.year, n.month, n.day);
                          timeCtrl.text = '09:00';
                          setS(() {});
                        },
                      ),
                      SmallActionButton(
                        label: '无截止',
                        onPressed: () {
                          dateCtrl.clear();
                          setS(() {});
                        },
                      ),
                    ],
                  ),
                  const SizedBox(height: 12),
                  Text(
                    '优先级',
                    style: AppTextStyle.caption1
                        .of(ctx, emphasized: true)
                        .copyWith(color: cs.onSurfaceVariant),
                  ),
                  const SizedBox(height: 6),
                  Row(
                    children: [
                      for (final p in const [
                        (0, '普通'),
                        (1, '重要'),
                        (2, '紧急'),
                      ]) ...[
                        Expanded(
                          child: ChoiceTile(
                            label: p.$2,
                            compact: true,
                            selected: pri == p.$1,
                            onPressed: () => setS(() => pri = p.$1),
                          ),
                        ),
                        if (p.$1 < 2) const SizedBox(width: 8),
                      ],
                    ],
                  ),
                  const SizedBox(height: 12),
                  Text(
                    '重复周期',
                    style: AppTextStyle.caption1
                        .of(ctx, emphasized: true)
                        .copyWith(color: cs.onSurfaceVariant),
                  ),
                  const SizedBox(height: 6),
                  Row(
                    children: [
                      for (final r in const [
                        ('none', '不重复'),
                        ('daily', '每日'),
                        ('weekdays', '工作日'),
                        ('weekly', '每周'),
                      ]) ...[
                        Expanded(
                          child: ChoiceTile(
                            label: r.$2,
                            compact: true,
                            selected: repeat == r.$1,
                            onPressed: () => setS(() => repeat = r.$1),
                          ),
                        ),
                        if (r.$1 != 'weekly') const SizedBox(width: 6),
                      ],
                    ],
                  ),
                  const SizedBox(height: 16),
                  FilledButton(
                    onPressed: saving
                        ? null
                        : () async {
                            final title = titleCtrl.text.trim();
                            if (title.isEmpty) {
                              widget.app.notify(
                                '请输入待办标题',
                                level: BannerLevel.warning,
                              );
                              return;
                            }
                            setS(() => saving = true);
                            try {
                              final dueTs = parseDueTs();
                              if (existing == null) {
                                await widget.app.client.addTodo(
                                  title: title,
                                  desc: descCtrl.text.trim(),
                                  dueTs: dueTs,
                                  priority: pri,
                                  repeat: repeat,
                                );
                              } else {
                                await widget.app.client.updateTodo(
                                  existing.copyWith(
                                    title: title,
                                    desc: descCtrl.text.trim(),
                                    dueTs: dueTs,
                                    priority: pri,
                                    repeat: repeat,
                                  ),
                                );
                              }
                              await widget.app.reloadTodos();
                              if (ctx.mounted) Navigator.of(ctx).pop();
                              widget.app.notify(
                                existing == null ? '已添加' : '已保存修改',
                                level: BannerLevel.success,
                              );
                            } catch (e) {
                              widget.app.notify(
                                e.toString(),
                                level: BannerLevel.error,
                              );
                            } finally {
                              if (ctx.mounted) setS(() => saving = false);
                            }
                          },
                    child: Text(saving ? '保存中…' : '保存待办'),
                  ),
                ],
              ),
            ),
          );
        },
      ),
    ).whenComplete(() {
      titleCtrl.dispose();
      descCtrl.dispose();
      dateCtrl.dispose();
      timeCtrl.dispose();
    });
  }

  void _openCourseEditorSheet(ScheduleItem? existing) {
    final sched = widget.app.schedule ??
        ScheduleData(nodes: kDefaultScheduleNodes);
    final nameCtrl = TextEditingController(text: existing?.name ?? '');
    final roomCtrl = TextEditingController(text: existing?.room ?? '');
    final teacherCtrl = TextEditingController(text: existing?.teacher ?? '');
    var day = existing?.day ?? 1;
    var startNode = existing?.startNode ?? 1;
    var step = existing?.step ?? 2;
    var startWeek = existing?.startWeek ?? 1;
    var endWeek = existing?.endWeek ?? sched.maxWeek.clamp(1, 20);
    var weekType = existing?.weekType ?? 0;
    var colorIdx = existing?.colorIdx ?? (sched.items.length % 8);
    var saving = false;

    showSheet<void>(
      context: context,
      builder: (ctx) => StatefulBuilder(
        builder: (ctx, setS) => PrismScaffold(
          bar: PreferredSize(
            preferredSize: const Size.fromHeight(54),
            child: AppBar(title: Text(existing == null ? '新增课程' : '编辑课程')),
          ),
          body: SingleChildScrollView(
            padding: const EdgeInsets.fromLTRB(16, 12, 16, 28),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                TextField(
                  controller: nameCtrl,
                  decoration: const InputDecoration(hintText: '课程名称（必填）'),
                ),
                const SizedBox(height: 8),
                Row(
                  children: [
                    Expanded(
                      child: TextField(
                        controller: roomCtrl,
                        decoration: const InputDecoration(hintText: '教室'),
                      ),
                    ),
                    const SizedBox(width: 8),
                    Expanded(
                      child: TextField(
                        controller: teacherCtrl,
                        decoration: const InputDecoration(hintText: '教师'),
                      ),
                    ),
                  ],
                ),
                const SizedBox(height: 12),
                Row(
                  children: [
                    for (var d = 1; d <= 7; d++)
                      Expanded(
                        child: Padding(
                          padding: EdgeInsets.only(right: d < 7 ? 4 : 0),
                          child: ChoiceTile(
                            label: kWeekdayShort[d - 1],
                            compact: true,
                            selected: day == d,
                            onPressed: () => setS(() => day = d),
                          ),
                        ),
                      ),
                  ],
                ),
                const SizedBox(height: 12),
                Row(
                  children: [
                    Text(
                      '第 $startNode 节起 · 连上 $step 节',
                      style: AppTextStyle.footnote
                          .of(ctx, emphasized: true)
                          .copyWith(color: ctx.colorScheme.onSurface),
                    ),
                    const Spacer(),
                    SmallActionButton(
                      label: '节-',
                      onPressed: startNode > 1
                          ? () => setS(() => startNode--)
                          : null,
                    ),
                    const SizedBox(width: 4),
                    SmallActionButton(
                      label: '节+',
                      onPressed: startNode < 12
                          ? () => setS(() => startNode++)
                          : null,
                    ),
                    const SizedBox(width: 8),
                    SmallActionButton(
                      label: '长-',
                      onPressed: step > 1 ? () => setS(() => step--) : null,
                    ),
                    const SizedBox(width: 4),
                    SmallActionButton(
                      label: '长+',
                      onPressed: step < 4 ? () => setS(() => step++) : null,
                    ),
                  ],
                ),
                const SizedBox(height: 10),
                Row(
                  children: [
                    Text(
                      '第 $startWeek–$endWeek 周',
                      style: AppTextStyle.footnote
                          .of(ctx, emphasized: true)
                          .copyWith(color: ctx.colorScheme.onSurface),
                    ),
                    const Spacer(),
                    SmallActionButton(
                      label: '起-',
                      onPressed: startWeek > 1
                          ? () => setS(() => startWeek--)
                          : null,
                    ),
                    const SizedBox(width: 4),
                    SmallActionButton(
                      label: '起+',
                      onPressed: startWeek < endWeek
                          ? () => setS(() => startWeek++)
                          : null,
                    ),
                    const SizedBox(width: 8),
                    SmallActionButton(
                      label: '止-',
                      onPressed: endWeek > startWeek
                          ? () => setS(() => endWeek--)
                          : null,
                    ),
                    const SizedBox(width: 4),
                    SmallActionButton(
                      label: '止+',
                      onPressed: endWeek < 30
                          ? () => setS(() => endWeek++)
                          : null,
                    ),
                  ],
                ),
                const SizedBox(height: 10),
                Row(
                  children: [
                    for (final wt in const [(0, '全周'), (1, '单周'), (2, '双周')]) ...[
                      Expanded(
                        child: ChoiceTile(
                          label: wt.$2,
                          compact: true,
                          selected: weekType == wt.$1,
                          onPressed: () => setS(() => weekType = wt.$1),
                        ),
                      ),
                      if (wt.$1 < 2) const SizedBox(width: 6),
                    ],
                  ],
                ),
                const SizedBox(height: 12),
                Row(
                  mainAxisAlignment: MainAxisAlignment.spaceBetween,
                  children: [
                    for (var c = 0; c < kSchedulePalette.length; c++)
                      GestureDetector(
                        onTap: () => setS(() => colorIdx = c),
                        child: Container(
                          width: 28,
                          height: 28,
                          decoration: BoxDecoration(
                            color: kSchedulePalette[c],
                            shape: BoxShape.circle,
                            border: colorIdx == c
                                ? Border.all(
                                    color: ctx.colorScheme.onSurface,
                                    width: 2.2,
                                  )
                                : null,
                          ),
                        ),
                      ),
                  ],
                ),
                const SizedBox(height: 16),
                FilledButton(
                  onPressed: saving
                      ? null
                      : () async {
                          final name = nameCtrl.text.trim();
                          if (name.isEmpty) {
                            widget.app.notify(
                              '请输入课程名称',
                              level: BannerLevel.warning,
                            );
                            return;
                          }
                          setS(() => saving = true);
                          try {
                            final nextItems = List<ScheduleItem>.from(
                              sched.items,
                            );
                            if (existing != null) {
                              final idx = nextItems.indexWhere(
                                (it) => it.id == existing.id,
                              );
                              final updatedItem = ScheduleItem(
                                id: existing.id,
                                name: name,
                                room: roomCtrl.text.trim(),
                                teacher: teacherCtrl.text.trim(),
                                day: day,
                                startNode: startNode,
                                step: step,
                                startWeek: startWeek,
                                endWeek: endWeek,
                                weekType: weekType,
                                colorIdx: colorIdx,
                              );
                              if (idx >= 0) {
                                nextItems[idx] = updatedItem;
                              } else {
                                nextItems.add(updatedItem);
                              }
                            } else {
                              final nextId = nextItems.isEmpty
                                  ? 1
                                  : nextItems
                                            .map((e) => e.id)
                                            .reduce(math.max) +
                                        1;
                              nextItems.add(
                                ScheduleItem(
                                  id: nextId,
                                  name: name,
                                  room: roomCtrl.text.trim(),
                                  teacher: teacherCtrl.text.trim(),
                                  day: day,
                                  startNode: startNode,
                                  step: step,
                                  startWeek: startWeek,
                                  endWeek: endWeek,
                                  weekType: weekType,
                                  colorIdx: colorIdx,
                                ),
                              );
                            }
                            final saved = await widget.app.client.saveSchedule(
                              sched.copyWith(
                                nodes: sched.nodes.isEmpty
                                    ? kDefaultScheduleNodes
                                    : sched.nodes,
                                items: nextItems,
                              ),
                            );
                            widget.app.updateSchedule(saved);
                            if (ctx.mounted) Navigator.of(ctx).pop();
                            widget.app.notify(
                              existing == null ? '已新增课程' : '已更新课程',
                              level: BannerLevel.success,
                            );
                          } catch (e) {
                            widget.app.notify(
                              e.toString(),
                              level: BannerLevel.error,
                            );
                          } finally {
                            if (ctx.mounted) setS(() => saving = false);
                          }
                        },
                  child: Text(saving ? '同步中…' : '保存课程'),
                ),
              ],
            ),
          ),
        ),
      ),
    ).whenComplete(() {
      nameCtrl.dispose();
      roomCtrl.dispose();
      teacherCtrl.dispose();
    });
  }

  void _openTermSettingsSheet() {
    final sched = widget.app.schedule ??
        ScheduleData(nodes: kDefaultScheduleNodes);
    final termCtrl = TextEditingController(text: sched.termName);
    final startCtrl = TextEditingController(text: sched.startDate);
    var maxWeek = sched.maxWeek;
    var showWeekend = sched.showWeekend;
    var armedClear = false;
    var busy = false;

    showSheet<void>(
      context: context,
      builder: (ctx) => StatefulBuilder(
        builder: (ctx, setS) => PrismScaffold(
          bar: const PreferredSize(
            preferredSize: Size.fromHeight(54),
            child: AppBar(title: Text('学期与课表设置')),
          ),
          body: SingleChildScrollView(
            padding: const EdgeInsets.fromLTRB(16, 12, 16, 28),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                TextField(
                  controller: termCtrl,
                  decoration: const InputDecoration(hintText: '学期名称（如 2026 春）'),
                ),
                const SizedBox(height: 10),
                TextField(
                  controller: startCtrl,
                  decoration: const InputDecoration(
                    hintText: '第一周开学日期 YYYY-MM-DD',
                  ),
                ),
                const SizedBox(height: 12),
                Row(
                  children: [
                    Text(
                      '总周数：$maxWeek 周',
                      style: AppTextStyle.subheadline
                          .of(ctx, emphasized: true)
                          .copyWith(color: ctx.colorScheme.onSurface),
                    ),
                    const Spacer(),
                    SmallActionButton(
                      label: '-',
                      onPressed: maxWeek > 1
                          ? () => setS(() => maxWeek--)
                          : null,
                    ),
                    const SizedBox(width: 6),
                    SmallActionButton(
                      label: '+',
                      onPressed: maxWeek < 30
                          ? () => setS(() => maxWeek++)
                          : null,
                    ),
                  ],
                ),
                const SizedBox(height: 10),
                Row(
                  children: [
                    Text(
                      '显示周末（7天）',
                      style: AppTextStyle.subheadline
                          .of(ctx, emphasized: true)
                          .copyWith(color: ctx.colorScheme.onSurface),
                    ),
                    const Spacer(),
                    Switch(
                      value: showWeekend,
                      onChanged: (v) => setS(() => showWeekend = v),
                      semanticLabel: '显示周末',
                    ),
                  ],
                ),
                const SizedBox(height: 16),
                FilledButton(
                  onPressed: busy
                      ? null
                      : () async {
                          setS(() => busy = true);
                          try {
                            final saved = await widget.app.client.saveSchedule(
                              sched.copyWith(
                                termName: termCtrl.text.trim().isEmpty
                                    ? '默认学期'
                                    : termCtrl.text.trim(),
                                startDate: startCtrl.text.trim(),
                                maxWeek: maxWeek,
                                showWeekend: showWeekend,
                                nodes: sched.nodes.isEmpty
                                    ? kDefaultScheduleNodes
                                    : sched.nodes,
                              ),
                            );
                            widget.app.updateSchedule(saved);
                            if (mounted) {
                              setState(() {
                                _weekendOverride = null;
                                _weekSynced = false;
                                _userChangedWeek = false;
                                _syncDefaultWeek(force: true);
                              });
                            }
                            if (ctx.mounted) Navigator.of(ctx).pop();
                            widget.app.notify(
                              '学期设置已保存',
                              level: BannerLevel.success,
                            );
                          } catch (e) {
                            widget.app.notify(
                              e.toString(),
                              level: BannerLevel.error,
                            );
                          } finally {
                            if (ctx.mounted) setS(() => busy = false);
                          }
                        },
                  child: Text(busy ? '保存中…' : '保存学期设置'),
                ),
                const SizedBox(height: 12),
                SmallActionButton(
                  label: armedClear ? '再点一次确认清空全部课表' : '清空课表',
                  glyph: AppGlyphs.trash,
                  destructive: true,
                  onPressed: busy
                      ? null
                      : () async {
                          if (!armedClear) {
                            setS(() => armedClear = true);
                            return;
                          }
                          setS(() => busy = true);
                          try {
                            await widget.app.client.clearSchedule();
                            widget.app.updateSchedule(const ScheduleData());
                            if (ctx.mounted) Navigator.of(ctx).pop();
                            widget.app.notify(
                              '课表已清空',
                              level: BannerLevel.success,
                            );
                          } catch (e) {
                            widget.app.notify(
                              e.toString(),
                              level: BannerLevel.error,
                            );
                          } finally {
                            if (ctx.mounted) setS(() => busy = false);
                          }
                        },
                ),
              ],
            ),
          ),
        ),
      ),
    ).whenComplete(() {
      termCtrl.dispose();
      startCtrl.dispose();
    });
  }

  void _openImportSheet() {
    final ctrl = TextEditingController();
    showSheet<void>(
      context: context,
      builder: (ctx) => StatefulBuilder(
        builder: (ctx, setSheetState) => PrismScaffold(
          bar: PreferredSize(
            preferredSize: const Size.fromHeight(54),
            child: AppBar(
              title: const Text('导入课表'),
              actions: [
                SmallActionButton(
                  label: '粘贴',
                  glyph: Glyphs.copy,
                  onPressed: () async {
                    final data = await Clipboard.getData(Clipboard.kTextPlain);
                    if (data?.text != null && data!.text!.isNotEmpty) {
                      ctrl.text = data.text!;
                      setSheetState(() {});
                    }
                  },
                ),
                const SizedBox(width: 12),
              ],
            ),
          ),
          body: Padding(
            padding: const EdgeInsets.fromLTRB(16, 12, 16, 28),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                Expanded(
                  child: TextField(
                    controller: ctrl,
                    maxLines: null,
                    expands: true,
                    decoration: const InputDecoration(
                      hintText: '.wakeup_schedule / .ics / JSON',
                    ),
                  ),
                ),
                const SizedBox(height: 12),
                FilledButton(
                  onPressed: _busySchedule
                      ? null
                      : () async {
                          final text = ctrl.text.trim();
                          if (text.isEmpty) return;
                          setSheetState(() => _busySchedule = true);
                          try {
                            final parsed = parseScheduleText(text);
                            final saved = await widget.app.client.saveSchedule(
                              parsed,
                            );
                            widget.app.updateSchedule(saved);
                            if (mounted) {
                              setState(() {
                                _userChangedWeek = false;
                                _weekSynced = false;
                                _weekendOverride = null;
                                _syncDefaultWeek(force: true);
                              });
                            }
                            if (ctx.mounted) Navigator.of(ctx).pop();
                            widget.app.notify(
                              '已同步 ${saved.items.length} 节课',
                              level: BannerLevel.success,
                            );
                          } catch (e) {
                            widget.app.notify(
                              e.toString(),
                              level: BannerLevel.error,
                            );
                          } finally {
                            _busySchedule = false;
                            if (ctx.mounted) setSheetState(() {});
                          }
                        },
                  child: Text(_busySchedule ? '同步中…' : '解析并同步'),
                ),
              ],
            ),
          ),
        ),
      ),
    ).whenComplete(ctrl.dispose);
  }

  @override
  Widget build(BuildContext context) {
    final app = widget.app;
    final topPad = MediaQuery.paddingOf(context).top;
    final bottomInset = BottomInsetScope.of(context);
    final scheduleCount = app.schedule?.items.length ?? 0;

    return ListView(
      padding: EdgeInsets.fromLTRB(16, topPad + 6, 16, bottomInset + 22),
      children: [
        Padding(
          padding: const EdgeInsets.symmetric(vertical: 10),
          child: SegmentedControl<String>(
            value: _subTab,
            segments: [
              const ('todo', '待办'),
              ('schedule', scheduleCount > 0 ? '课表 · $scheduleCount' : '课表'),
            ],
            onChanged: (v) {
              HapticFeedback.selectionClick();
              setState(() => _subTab = v);
            },
          ),
        ),
        const SizedBox(height: 8),
        if (_subTab == 'todo')
          ..._buildTodoContent(context)
        else
          ..._buildScheduleContent(context),
      ],
    );
  }

  List<Widget> _buildTodoContent(BuildContext context) {
    final cs = context.colorScheme;
    final todos = widget.app.todos;
    final now = DateTime.now();
    final todayKey = _toDateKey(now.year, now.month, now.day);

    final marks = <String, ({int open, int done})>{};
    for (final t in todos) {
      final k = _dateKeyFromTs(t.dueTs);
      if (k == null) continue;
      final cur = marks[k] ?? (open: 0, done: 0);
      marks[k] = t.done
          ? (open: cur.open, done: cur.done + 1)
          : (open: cur.open + 1, done: cur.done);
    }

    final firstDay = DateTime(_calYear, _calMonth, 1);
    final startWday = firstDay.weekday % 7;
    final daysInMonth = DateTime(_calYear, _calMonth + 1, 0).day;
    final List<({String key, int day, bool inMonth, DateTime date})> cells;
    if (_monthExpanded) {
      final allCells = <({String key, int day, bool inMonth, DateTime date})>[];
      for (var i = 0; i < startWday; i++) {
        final d = DateTime(_calYear, _calMonth, 1 - (startWday - i));
        allCells.add((
          key: _toDateKey(d.year, d.month, d.day),
          day: d.day,
          inMonth: false,
          date: d,
        ));
      }
      for (var d = 1; d <= daysInMonth; d++) {
        final dt = DateTime(_calYear, _calMonth, d);
        allCells.add((
          key: _toDateKey(_calYear, _calMonth, d),
          day: d,
          inMonth: true,
          date: dt,
        ));
      }
      while (allCells.length % 7 != 0) {
        final nextDay = allCells.length - startWday - daysInMonth + 1;
        final d = DateTime(_calYear, _calMonth + 1, nextDay);
        allCells.add((
          key: _toDateKey(d.year, d.month, d.day),
          day: d.day,
          inMonth: false,
          date: d,
        ));
      }
      cells = allCells;
    } else {
      final weekStart = _weekCursor.subtract(
        Duration(days: _weekCursor.weekday % 7),
      );
      cells = [
        for (var i = 0; i < 7; i++)
          () {
            final d = weekStart.add(Duration(days: i));
            return (
              key: _toDateKey(d.year, d.month, d.day),
              day: d.day,
              inMonth: d.year == _calYear && d.month == _calMonth,
              date: d,
            );
          }(),
      ];
    }

    final showTodayBtn =
        !cells.any((c) => c.key == todayKey) ||
        (_monthExpanded && (_calYear != now.year || _calMonth != now.month)) ||
        (_selectedDate != null && _selectedDate != todayKey);

    final kw = _searchCtrl.text.trim().toLowerCase();
    final nowSec = now.millisecondsSinceEpoch ~/ 1000;
    final visible = todos.where((t) {
      if (_filter == 'open' && t.done) return false;
      if (_filter == 'done' && !t.done) return false;
      if (_filter == 'today') {
        if (t.done) return false;
        if (_dateKeyFromTs(t.dueTs) != todayKey) return false;
      }
      if (_selectedDate != null && _dateKeyFromTs(t.dueTs) != _selectedDate) {
        return false;
      }
      if (kw.isEmpty) return true;
      return t.title.toLowerCase().contains(kw) ||
          t.desc.toLowerCase().contains(kw);
    }).toList();

    final priColor = switch (_priority) {
      2 => cs.error,
      1 => cs.warning,
      _ => cs.onSurfaceVariant,
    };

    return [
      // 1. Compact Week/Month Calendar Strip
      SectionCard(
        padding: const EdgeInsets.fromLTRB(14, 12, 14, 12),
        child: Column(
          children: [
            Row(
              children: [
                SmallActionButton(
                  glyph: Glyphs.chevronBack,
                  onPressed: () =>
                      _monthExpanded ? _shiftMonth(-1) : _shiftWeek(-1),
                ),
                const SizedBox(width: 6),
                Text(
                  '$_calYear.${_calMonth.toString().padLeft(2, '0')}',
                  style: AppTextStyle.callout
                      .of(context, emphasized: true)
                      .copyWith(
                        color: cs.onSurface,
                        fontFeatures: const [FontFeature.tabularFigures()],
                      ),
                ),
                const SizedBox(width: 6),
                SmallActionButton(
                  glyph: Glyphs.chevronForward,
                  onPressed: () =>
                      _monthExpanded ? _shiftMonth(1) : _shiftWeek(1),
                ),
                const Spacer(),
                if (showTodayBtn) ...[
                  SmallActionButton(
                    label: '今',
                    onPressed: _jumpToToday,
                  ),
                  const SizedBox(width: 6),
                ],
                if (_selectedDate != null) ...[
                  SmallActionButton(
                    label: '全部',
                    onPressed: () => setState(() => _selectedDate = null),
                  ),
                  const SizedBox(width: 6),
                ],
                SmallActionButton(
                  label: _monthExpanded ? '周' : '月',
                  onPressed: _toggleMonthExpanded,
                ),
              ],
            ),
            const SizedBox(height: 10),
            Row(
              children: [
                for (final w in ['日', '一', '二', '三', '四', '五', '六'])
                  Expanded(
                    child: Text(
                      w,
                      textAlign: TextAlign.center,
                      style: AppTextStyle.caption2
                          .of(context, emphasized: true)
                          .copyWith(color: cs.onSurfaceVariant),
                    ),
                  ),
              ],
            ),
            const SizedBox(height: 6),
            AnimatedSize(
              duration: const Duration(milliseconds: 240),
              curve: Curves.easeOutCubic,
              alignment: Alignment.topCenter,
              child: GridView.count(
                padding: EdgeInsets.zero,
                primary: false,
                crossAxisCount: 7,
                shrinkWrap: true,
                physics: const NeverScrollableScrollPhysics(),
                crossAxisSpacing: 4,
                mainAxisSpacing: 4,
                children: [
                  for (final cell in cells)
                    Builder(
                      builder: (context) {
                        final isToday = cell.key == todayKey;
                        final isSel = cell.key == _selectedDate;
                        final mk = marks[cell.key];
                        return GestureDetector(
                          onTap: () {
                            HapticFeedback.selectionClick();
                            setState(() {
                              if (isSel) {
                                _selectedDate = null;
                              } else {
                                _selectedDate = cell.key;
                                _weekCursor = cell.date;
                                _calYear = cell.date.year;
                                _calMonth = cell.date.month;
                              }
                            });
                          },
                          child: AnimatedContainer(
                            duration: const Duration(milliseconds: 160),
                            decoration: ShapeDecoration(
                              color: isSel
                                  ? cs.primary
                                  : isToday
                                  ? cs.primaryContainer
                                  : Colors.transparent,
                              shape: AppShape.md,
                            ),
                            child: Column(
                              mainAxisAlignment: MainAxisAlignment.center,
                              children: [
                                Text(
                                  '${cell.day}',
                                  style: AppTextStyle.footnote
                                      .of(context, emphasized: isSel || isToday)
                                      .copyWith(
                                        color: isSel
                                            ? cs.onPrimary
                                            : isToday
                                            ? cs.onPrimaryContainer
                                            : cell.inMonth
                                            ? cs.onSurface
                                            : cs.onSurfaceVariant.withValues(
                                                alpha: 0.35,
                                              ),
                                        fontFeatures: const [
                                          FontFeature.tabularFigures(),
                                        ],
                                      ),
                                ),
                                SizedBox(
                                  height: 7,
                                  child: mk == null
                                      ? null
                                      : Padding(
                                          padding: const EdgeInsets.only(
                                            top: 2,
                                          ),
                                          child: Row(
                                            mainAxisAlignment:
                                                MainAxisAlignment.center,
                                            children: [
                                              if (mk.open > 0)
                                                Container(
                                                  width: 4.5,
                                                  height: 4.5,
                                                  decoration: BoxDecoration(
                                                    color: isSel
                                                        ? cs.onPrimary
                                                        : cs.warning,
                                                    shape: BoxShape.circle,
                                                  ),
                                                ),
                                              if (mk.done > 0)
                                                Container(
                                                  width: 4.5,
                                                  height: 4.5,
                                                  margin: EdgeInsets.only(
                                                    left: mk.open > 0 ? 2 : 0,
                                                  ),
                                                  decoration: BoxDecoration(
                                                    color: isSel
                                                        ? cs.onPrimary
                                                              .withValues(
                                                                alpha: 0.7,
                                                              )
                                                        : cs.success,
                                                    shape: BoxShape.circle,
                                                  ),
                                                ),
                                            ],
                                          ),
                                        ),
                                ),
                              ],
                            ),
                          ),
                        );
                      },
                    ),
                ],
              ),
            ),
          ],
        ),
      ),
      const SizedBox(height: 12),

      // 2. Single-Row Inline Quick Composer
      SectionCard(
        padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 10),
        child: Row(
          children: [
            GestureDetector(
              onTap: () {
                HapticFeedback.selectionClick();
                setState(() => _priority = (_priority + 1) % 3);
              },
              child: Container(
                width: 30,
                height: 30,
                decoration: BoxDecoration(
                  color: priColor.withValues(alpha: 0.16),
                  shape: BoxShape.circle,
                ),
                child: Center(
                  child: Container(
                    width: 9,
                    height: 9,
                    decoration: BoxDecoration(
                      color: priColor,
                      shape: BoxShape.circle,
                    ),
                  ),
                ),
              ),
            ),
            const SizedBox(width: 8),
            Expanded(
              child: TextField(
                controller: _titleCtrl,
                decoration: InputDecoration.collapsed(
                  hintText: _selectedDate != null
                      ? '$_selectedDate 新待办…'
                      : '添加待办…',
                ),
                onSubmitted: (_) => _handleAddTodo(),
              ),
            ),
            const SizedBox(width: 8),
            SmallActionButton(
              glyph: AppGlyphs.edit,
              onPressed: () => _openTodoEditorSheet(null),
            ),
            const SizedBox(width: 6),
            SmallActionButton(
              glyph: AppGlyphs.plus,
              primary: true,
              onPressed: _busyAdd ? null : _handleAddTodo,
            ),
          ],
        ),
      ),
      const SizedBox(height: 10),

      // 2.5 Search Bar with Clear Button
      SectionCard(
        padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 8),
        child: Row(
          children: [
            Expanded(
              child: TextField(
                controller: _searchCtrl,
                decoration: const InputDecoration.collapsed(
                  hintText: '搜索待办标题或备注…',
                ),
                onChanged: (_) => setState(() {}),
              ),
            ),
            if (_searchCtrl.text.isNotEmpty)
              SmallActionButton(
                glyph: Glyphs.close,
                onPressed: () {
                  _searchCtrl.clear();
                  setState(() {});
                },
              ),
          ],
        ),
      ),
      const SizedBox(height: 10),

      // 3. Filter Pills + Todo List
      Row(
        children: [
          Expanded(
            child: SingleChildScrollView(
              scrollDirection: Axis.horizontal,
              child: Row(
                children: [
                  for (final f in [
                    ('open', '进行中'),
                    ('today', '今日到期'),
                    ('all', '全部'),
                    ('done', '已完成'),
                  ]) ...[
                    SmallActionButton(
                      label: f.$2,
                      primary: _filter == f.$1,
                      onPressed: () => setState(() => _filter = f.$1),
                    ),
                    const SizedBox(width: 6),
                  ],
                ],
              ),
            ),
          ),
          const SizedBox(width: 6),
          PillBadge(label: '${visible.length}'),
        ],
      ),
      const SizedBox(height: 10),
      if (visible.isEmpty)
        SectionCard(
          padding: const EdgeInsets.symmetric(vertical: 28),
          child: Center(
            child: Text(
              '空空如也',
              style: AppTextStyle.footnote
                  .of(context)
                  .copyWith(color: cs.onSurfaceVariant),
            ),
          ),
        )
      else
        GroupedSection(
          children: [
            for (final item in visible)
              Builder(
                builder: (context) {
                  final overdue =
                      !item.done && item.dueTs > 0 && item.dueTs < nowSec;
                  final repeatLabel = switch (item.repeat) {
                    'daily' => '每日',
                    'weekdays' => '工作日',
                    'weekly' => '每周',
                    _ => '',
                  };
                  return PressSurface(
                    fill: Colors.transparent,
                    shape: const RoundedRectangleBorder(),
                    padding: const EdgeInsets.symmetric(
                      horizontal: 14,
                      vertical: 11,
                    ),
                    onPressed: () => _openTodoEditorSheet(item),
                    child: Row(
                      children: [
                        Checkbox(
                          value: item.done,
                          onChanged: (_) => _handleToggle(item),
                        ),
                        const SizedBox(width: 10),
                        Expanded(
                          child: Column(
                            crossAxisAlignment: CrossAxisAlignment.start,
                            children: [
                              Text(
                                item.title,
                                style: AppTextStyle.subheadline
                                    .of(context, emphasized: !item.done)
                                    .copyWith(
                                      color: item.done
                                          ? cs.onSurfaceVariant
                                          : cs.onSurface,
                                      decoration: item.done
                                          ? TextDecoration.lineThrough
                                          : null,
                                    ),
                              ),
                              if (item.desc.isNotEmpty) ...[
                                const SizedBox(height: 2),
                                Text(
                                  item.desc,
                                  maxLines: 1,
                                  overflow: TextOverflow.ellipsis,
                                  style: AppTextStyle.caption1
                                      .of(context)
                                      .copyWith(color: cs.onSurfaceVariant),
                                ),
                              ],
                              if (item.priority > 0 ||
                                  item.dueTs > 0 ||
                                  repeatLabel.isNotEmpty ||
                                  overdue) ...[
                                const SizedBox(height: 4),
                                Wrap(
                                  spacing: 6,
                                  runSpacing: 4,
                                  crossAxisAlignment: WrapCrossAlignment.center,
                                  children: [
                                    if (item.priority > 0)
                                      Container(
                                        width: 6,
                                        height: 6,
                                        decoration: BoxDecoration(
                                          color: item.priority == 2
                                              ? cs.error
                                              : cs.warning,
                                          shape: BoxShape.circle,
                                        ),
                                      ),
                                    if (item.dueTs > 0)
                                      Text(
                                        _dateKeyFromTs(item.dueTs) ?? '',
                                        style: AppTextStyle.caption2
                                            .of(context, emphasized: overdue)
                                            .copyWith(
                                              color: overdue
                                                  ? cs.error
                                                  : cs.onSurfaceVariant,
                                              fontFeatures: const [
                                                FontFeature.tabularFigures(),
                                              ],
                                            ),
                                      ),
                                    if (overdue)
                                      PillBadge(
                                        label: '逾期',
                                        backgroundColor: cs.errorContainer,
                                        foregroundColor: cs.onErrorContainer,
                                      ),
                                    if (repeatLabel.isNotEmpty)
                                      PillBadge(label: repeatLabel),
                                  ],
                                ),
                              ],
                            ],
                          ),
                        ),
                        SmallActionButton(
                          glyph: AppGlyphs.timer,
                          onPressed: () => widget.app.runFocus(
                            () => widget.app.client.startFocus(
                              minutes: 25,
                              todoId: item.id,
                              label: item.title,
                            ),
                            okMessage: '专注 · ${item.title}',
                          ),
                        ),
                        const SizedBox(width: 6),
                        SmallActionButton(
                          label: _armedDeleteId == item.id ? '删' : null,
                          glyph:
                              _armedDeleteId == item.id ? null : AppGlyphs.trash,
                          destructive: true,
                          onPressed: () => _handleDelete(item.id),
                        ),
                      ],
                    ),
                  );
                },
              ),
          ],
        ),
    ];
  }

  void _showCourseDetailSheet(ScheduleItem item, List<ScheduleNode> nodes) {
    final range = resolveItemTimeRange(item, nodes);
    final accent = kSchedulePalette[item.colorIdx % kSchedulePalette.length];
    final endNode = item.startNode + item.step - 1;
    final weekTypeText = switch (item.weekType) {
      1 => '单周',
      2 => '双周',
      _ => '全周',
    };
    final dayLabel = '周${kWeekdayShort[(item.day - 1).clamp(0, 6)]}';

    showSheet<void>(
      context: context,
      builder: (ctx) {
        final cs = ctx.colorScheme;
        final dark = cs.brightness == Brightness.dark;
        final badgeBg = dark
            ? accent.withValues(alpha: 0.22)
            : Color.alphaBlend(accent.withValues(alpha: 0.16), cs.surface);
        final badgeFg = dark
            ? Color.lerp(accent, Colors.white, 0.72)!
            : Color.lerp(accent, const Color(0xFF0F172A), 0.56)!;

        return PrismScaffold(
          bar: PreferredSize(
            preferredSize: const Size.fromHeight(54),
            child: AppBar(
              title: Text(item.name),
              actions: [
                PillBadge(
                  label: '$dayLabel · ${item.startNode}-$endNode节',
                  backgroundColor: badgeBg,
                  foregroundColor: badgeFg,
                ),
                const SizedBox(width: 12),
              ],
            ),
          ),
          body: SingleChildScrollView(
            padding: const EdgeInsets.fromLTRB(16, 12, 16, 28),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                SectionCard(
                  padding: const EdgeInsets.all(14),
                  glowColor: accent,
                  child: Row(
                    children: [
                      Container(
                        width: 4,
                        height: 40,
                        decoration: BoxDecoration(
                          color: accent,
                          borderRadius: BorderRadius.circular(4),
                        ),
                      ),
                      const SizedBox(width: 12),
                      Expanded(
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.start,
                          children: [
                            Text(
                              item.name,
                              style: AppTextStyle.title3
                                  .of(ctx, emphasized: true)
                                  .copyWith(color: cs.onSurface),
                            ),
                            const SizedBox(height: 3),
                            Text(
                              '$dayLabel · 第 ${item.startNode}–$endNode 节 · ${range.start}–${range.end}',
                              style: AppTextStyle.footnote
                                  .of(ctx)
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
                    ],
                  ),
                ),
                const SizedBox(height: 12),
                GroupedSection(
                  children: [
                    _detailRow(
                      ctx,
                      label: '星期节次',
                      value: '$dayLabel · 第 ${item.startNode}–$endNode 节',
                    ),
                    _detailRow(
                      ctx,
                      label: '上下课时间',
                      value: '${range.start} – ${range.end}',
                    ),
                    _detailRow(
                      ctx,
                      label: '教室',
                      value: item.room.isNotEmpty ? item.room : '未标注',
                    ),
                    _detailRow(
                      ctx,
                      label: '教师',
                      value: item.teacher.isNotEmpty ? item.teacher : '未标注',
                    ),
                    _detailRow(
                      ctx,
                      label: '周次',
                      value:
                          '第 ${item.startWeek}–${item.endWeek} 周 · $weekTypeText',
                    ),
                  ],
                ),
                const SizedBox(height: 14),
                Row(
                  children: [
                    Expanded(
                      child: FilledButton(
                        onPressed: () {
                          Navigator.of(ctx).pop();
                          _openCourseEditorSheet(item);
                        },
                        child: const Text('编辑课程'),
                      ),
                    ),
                    const SizedBox(width: 8),
                    SmallActionButton(
                      label: '删除',
                      glyph: AppGlyphs.trash,
                      destructive: true,
                      onPressed: () async {
                        final cur = widget.app.schedule;
                        if (cur == null) return;
                        try {
                          final nextItems = cur.items
                              .where((e) => e.id != item.id)
                              .toList();
                          final saved = await widget.app.client.saveSchedule(
                            cur.copyWith(items: nextItems),
                          );
                          widget.app.updateSchedule(saved);
                          if (ctx.mounted) Navigator.of(ctx).pop();
                          widget.app.notify('已删除课程', level: BannerLevel.success);
                        } catch (e) {
                          widget.app.notify(
                            e.toString(),
                            level: BannerLevel.error,
                          );
                        }
                      },
                    ),
                  ],
                ),
              ],
            ),
          ),
        );
      },
    );
  }

  Widget _detailRow(
    BuildContext context, {
    required String label,
    required String value,
  }) {
    final cs = context.colorScheme;
    return Padding(
      padding: const EdgeInsets.symmetric(horizontal: 14, vertical: 12),
      child: Row(
        children: [
          Text(
            label,
            style: AppTextStyle.subheadline
                .of(context)
                .copyWith(color: cs.onSurfaceVariant),
          ),
          const SizedBox(width: 12),
          Expanded(
            child: Text(
              value,
              textAlign: TextAlign.right,
              style: AppTextStyle.subheadline
                  .of(context, emphasized: true)
                  .copyWith(
                    color: cs.onSurface,
                    fontFeatures: const [FontFeature.tabularFigures()],
                  ),
            ),
          ),
        ],
      ),
    );
  }

  DateTime? _weekMondayFor(ScheduleData? sched, int week) {
    if (sched == null) return null;
    final norm = normalizeDateStr(sched.startDate);
    if (norm.isEmpty) return null;
    final parts = norm.split('-').map(int.tryParse).toList();
    if (parts.length != 3 || parts.any((e) => e == null)) return null;
    final termStart = DateTime(parts[0]!, parts[1]!, parts[2]!);
    final termMon = termStart.subtract(Duration(days: termStart.weekday - 1));
    return termMon.add(Duration(days: (week - 1) * 7));
  }

  List<Widget> _buildScheduleContent(BuildContext context) {
    final cs = context.colorScheme;
    final sched = widget.app.schedule;
    final maxWeek = sched?.maxWeek ?? 20;
    final curWeek = sched != null
        ? (sched.currentWeek ?? calcScheduleWeek(sched.startDate, sched.maxWeek))
        : 0;
    final activeItems = (sched?.items ?? const <ScheduleItem>[])
        .where((it) => isItemActiveInWeek(it, _viewWeek))
        .toList();
    final autoWeekend =
        (sched?.showWeekend ?? false) || activeItems.any((it) => it.day > 5);
    final showWeekend = _weekendOverride ?? autoWeekend;
    final dayCount = showWeekend ? 7 : 5;

    final shownItems = _selectedDay == 0
        ? activeItems
        : activeItems.where((it) => it.day == _selectedDay).toList();
    shownItems.sort((a, b) {
      final dc = a.day.compareTo(b.day);
      return dc != 0 ? dc : a.startNode.compareTo(b.startNode);
    });

    final baseNodes = (sched?.nodes.isNotEmpty ?? false)
        ? sched!.nodes
        : kDefaultScheduleNodes;

    return [
      SectionCard(
        padding: const EdgeInsets.all(14),
        child: Column(
          children: [
            Row(
              children: [
                SmallActionButton(
                  glyph: Glyphs.chevronBack,
                  onPressed: _viewWeek > 1
                      ? () => setState(() {
                          _userChangedWeek = true;
                          _viewWeek--;
                        })
                      : null,
                ),
                const SizedBox(width: 8),
                Text(
                  '第 $_viewWeek 周',
                  style: AppTextStyle.callout
                      .of(context, emphasized: true)
                      .copyWith(
                        color: cs.onSurface,
                        fontFeatures: const [FontFeature.tabularFigures()],
                      ),
                ),
                if (curWeek > 0 && curWeek == _viewWeek) ...[
                  const SizedBox(width: 6),
                  PillBadge(
                    label: '本周',
                    backgroundColor: cs.primaryContainer,
                    foregroundColor: cs.onPrimaryContainer,
                  ),
                ],
                const SizedBox(width: 8),
                SmallActionButton(
                  glyph: Glyphs.chevronForward,
                  onPressed: _viewWeek < maxWeek
                      ? () => setState(() {
                          _userChangedWeek = true;
                          _viewWeek++;
                        })
                      : null,
                ),
                const Spacer(),
                SmallActionButton(
                  glyph: AppGlyphs.monitor,
                  onPressed: () => widget.app.setControl(
                    {'page': 'calendar'},
                    okMessage: '课表屏',
                  ),
                ),
                const SizedBox(width: 6),
                SmallActionButton(
                  label: '导入',
                  primary: true,
                  onPressed: _openImportSheet,
                ),
              ],
            ),
            const SizedBox(height: 10),
            Row(
              children: [
                Expanded(
                  child: Row(
                    children: [
                      Flexible(
                        child: Text(
                          (sched?.termName.isNotEmpty ?? false)
                              ? '${sched!.termName} · ${activeItems.length}节'
                              : '${activeItems.length} 节课',
                          maxLines: 1,
                          overflow: TextOverflow.ellipsis,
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
                      if (curWeek > 0 && curWeek != _viewWeek) ...[
                        const SizedBox(width: 6),
                        SmallActionButton(
                          label: '本周',
                          onPressed: () => setState(() {
                            _userChangedWeek = true;
                            _viewWeek = curWeek.clamp(1, maxWeek);
                          }),
                        ),
                      ],
                    ],
                  ),
                ),
                const SizedBox(width: 6),
                SmallActionButton(
                  glyph: AppGlyphs.plus,
                  onPressed: () => _openCourseEditorSheet(null),
                ),
                const SizedBox(width: 6),
                SmallActionButton(
                  glyph: AppGlyphs.edit,
                  onPressed: _openTermSettingsSheet,
                ),
                const SizedBox(width: 6),
                if (_gridMode) ...[
                  SmallActionButton(
                    label: showWeekend ? '7天' : '5天',
                    onPressed: () =>
                        setState(() => _weekendOverride = !showWeekend),
                  ),
                  const SizedBox(width: 6),
                ],
                SmallActionButton(
                  glyph: _gridMode ? AppGlyphs.list : AppGlyphs.grid,
                  label: _gridMode ? '列表' : '格子',
                  onPressed: () => setState(() => _gridMode = !_gridMode),
                ),
              ],
            ),
            if (!_gridMode) ...[
              const SizedBox(height: 10),
              Row(
                children: [
                  for (var d = 0; d <= 7; d++)
                    Expanded(
                      child: Padding(
                        padding: EdgeInsets.only(right: d < 7 ? 4 : 0),
                        child: GestureDetector(
                          onTap: () {
                            HapticFeedback.selectionClick();
                            setState(() => _selectedDay = d);
                          },
                          child: AnimatedContainer(
                            duration: const Duration(milliseconds: 160),
                            height: 32,
                            decoration: ShapeDecoration(
                              color: _selectedDay == d
                                  ? cs.primary
                                  : context.raisedSurfaceLevel.colorOf(cs),
                              shape: AppShape.full,
                            ),
                            child: Center(
                              child: Text(
                                d == 0 ? '全' : kWeekdayShort[d - 1],
                                style: AppTextStyle.caption1
                                    .of(context, emphasized: true)
                                    .copyWith(
                                      color: _selectedDay == d
                                          ? cs.onPrimary
                                          : cs.onSurfaceVariant,
                                    ),
                              ),
                            ),
                          ),
                        ),
                      ),
                    ),
                ],
              ),
            ],
          ],
        ),
      ),
      const SizedBox(height: 12),
      if (_gridMode)
        _buildScheduleGrid(
          context,
          sched: sched,
          baseNodes: baseNodes,
          activeItems: activeItems,
          dayCount: dayCount,
          curWeek: curWeek,
        )
      else if (shownItems.isEmpty)
        SectionCard(
          padding: const EdgeInsets.symmetric(vertical: 28),
          child: Center(
            child: Text(
              '无课程',
              style: AppTextStyle.footnote
                  .of(context)
                  .copyWith(color: cs.onSurfaceVariant),
            ),
          ),
        )
      else
        GroupedSection(
          children: [
            for (final item in shownItems)
              Builder(
                builder: (context) {
                  final range = resolveItemTimeRange(item, baseNodes);
                  final accent =
                      kSchedulePalette[item.colorIdx % kSchedulePalette.length];
                  return PressSurface(
                    fill: Colors.transparent,
                    shape: const RoundedRectangleBorder(),
                    padding: const EdgeInsets.symmetric(
                      horizontal: 14,
                      vertical: 12,
                    ),
                    onPressed: () {
                      HapticFeedback.selectionClick();
                      _showCourseDetailSheet(item, baseNodes);
                    },
                    child: Row(
                      children: [
                        Container(
                          width: 4,
                          height: 38,
                          decoration: BoxDecoration(
                            color: accent,
                            borderRadius: BorderRadius.circular(4),
                          ),
                        ),
                        const SizedBox(width: 12),
                        Expanded(
                          child: Column(
                            crossAxisAlignment: CrossAxisAlignment.start,
                            children: [
                              Text(
                                item.name,
                                style: AppTextStyle.subheadline
                                    .of(context, emphasized: true)
                                    .copyWith(color: cs.onSurface),
                              ),
                              const SizedBox(height: 2),
                              Text(
                                [
                                  '周${kWeekdayShort[(item.day - 1).clamp(0, 6)]}',
                                  '${range.start}–${range.end}',
                                  if (item.room.isNotEmpty) item.room,
                                ].join(' · '),
                                style: AppTextStyle.caption1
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
                        PillBadge(
                          label:
                              '${item.startNode}-${item.startNode + item.step - 1}节',
                        ),
                      ],
                    ),
                  );
                },
              ),
          ],
        ),
    ];
  }

  Widget _buildScheduleGrid(
    BuildContext context, {
    required ScheduleData? sched,
    required List<ScheduleNode> baseNodes,
    required List<ScheduleItem> activeItems,
    required int dayCount,
    required int curWeek,
  }) {
    final cs = context.colorScheme;
    final dark = cs.brightness == Brightness.dark;
    const double axisWidth = 36.0;
    const double slotHeight = 52.0;

    final rawNodeCount = sched?.nodeCount ?? 12;
    var maxCourseEnd = 0;
    for (final it in activeItems) {
      final end = it.startNode + it.step - 1;
      if (end > maxCourseEnd) maxCourseEnd = end;
    }
    final int displayNodes;
    if (maxCourseEnd > 12) {
      displayNodes = maxCourseEnd.clamp(1, kScheduleMaxNodes);
    } else if (rawNodeCount <= 10) {
      displayNodes = math.max(rawNodeCount, maxCourseEnd).clamp(8, 12);
    } else {
      displayNodes = maxCourseEnd <= 10 ? 10 : math.min(rawNodeCount, 12);
    }

    final nodes = List<ScheduleNode>.generate(displayNodes, (i) {
      if (i < baseNodes.length) return baseNodes[i];
      if (i < kDefaultScheduleNodes.length) return kDefaultScheduleNodes[i];
      return ScheduleNode(node: i + 1, start: '', end: '');
    });

    final weekMonday = _weekMondayFor(sched, _viewWeek);
    final todayWeekday = DateTime.now().weekday; // 1=Mon..7=Sun
    final highlightToday = curWeek > 0 && _viewWeek == curWeek;
    final gridItems = activeItems
        .where(
          (it) =>
              it.day >= 1 &&
              it.day <= dayCount &&
              it.startNode >= 1 &&
              it.startNode <= displayNodes,
        )
        .toList();

    final hairLineColor = cs.onSurface.withValues(alpha: dark ? 0.08 : 0.07);
    final breakLineColor = cs.primary.withValues(alpha: dark ? 0.28 : 0.20);
    final breakBandColor = cs.primary.withValues(alpha: dark ? 0.06 : 0.04);
    final totalHeight = displayNodes * slotHeight;

    return SectionCard(
      padding: const EdgeInsets.fromLTRB(8, 10, 8, 10),
      child: Column(
        children: [
          // Header row: Month/Node corner + Mon..Fri/Sun
          Row(
            children: [
              SizedBox(
                width: axisWidth,
                child: Text(
                  weekMonday != null ? '${weekMonday.month}月' : '节',
                  textAlign: TextAlign.center,
                  style: AppTextStyle.caption2
                      .of(context, emphasized: true)
                      .copyWith(
                        color: cs.onSurfaceVariant,
                        fontFeatures: const [FontFeature.tabularFigures()],
                      ),
                ),
              ),
              Expanded(
                child: Row(
                  children: [
                    for (var d = 0; d < dayCount; d++)
                      Expanded(
                        child: Builder(
                          builder: (context) {
                            final dayNum = d + 1;
                            final isToday =
                                highlightToday && dayNum == todayWeekday;
                            final colDate = weekMonday?.add(Duration(days: d));
                            return Container(
                              margin: const EdgeInsets.symmetric(horizontal: 1.5),
                              padding: const EdgeInsets.symmetric(vertical: 4),
                              decoration: ShapeDecoration(
                                color: isToday
                                    ? cs.primary
                                    : Colors.transparent,
                                shape: AppShape.md,
                              ),
                              child: Column(
                                mainAxisSize: MainAxisSize.min,
                                children: [
                                  Text(
                                    '周${kWeekdayShort[d]}',
                                    maxLines: 1,
                                    style: AppTextStyle.caption2
                                        .of(context, emphasized: true)
                                        .copyWith(
                                          color: isToday
                                              ? cs.onPrimary
                                              : cs.onSurfaceVariant,
                                        ),
                                  ),
                                  if (colDate != null)
                                    Text(
                                      '${colDate.day}',
                                      maxLines: 1,
                                      style: AppTextStyle.caption2
                                          .of(context)
                                          .copyWith(
                                            fontSize: 9.5,
                                            height: 1.15,
                                            color: isToday
                                                ? cs.onPrimary.withValues(
                                                    alpha: 0.85,
                                                  )
                                                : cs.onSurfaceVariant
                                                      .withValues(alpha: 0.65),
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
                ),
              ),
            ],
          ),
          const SizedBox(height: 6),
          SizedBox(height: 0.6, child: ColoredBox(color: hairLineColor)),
          // Timetable body: Left node axis + Right Stack grid
          Row(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              SizedBox(
                width: axisWidth,
                height: totalHeight,
                child: Column(
                  children: [
                    for (var i = 0; i < displayNodes; i++)
                      SizedBox(
                        height: slotHeight,
                        child: Column(
                          mainAxisAlignment: MainAxisAlignment.center,
                          children: [
                            Text(
                              '${nodes[i].node}',
                              style: AppTextStyle.caption2
                                  .of(context, emphasized: true)
                                  .copyWith(
                                    color: cs.onSurface,
                                    fontFeatures: const [
                                      FontFeature.tabularFigures(),
                                    ],
                                  ),
                            ),
                            if (nodes[i].start.isNotEmpty)
                              Text(
                                nodes[i].start,
                                style: AppTextStyle.caption2
                                    .of(context)
                                    .copyWith(
                                      fontSize: 9.0,
                                      height: 1.15,
                                      color: cs.onSurfaceVariant.withValues(
                                        alpha: 0.72,
                                      ),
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
              Expanded(
                child: LayoutBuilder(
                  builder: (context, constraints) {
                    final gridWidth = constraints.maxWidth;
                    final colWidth = gridWidth / dayCount;
                    return SizedBox(
                      height: totalHeight,
                      child: Stack(
                        clipBehavior: Clip.none,
                        children: [
                          // Subtle today column tint
                          if (highlightToday && todayWeekday <= dayCount)
                            Positioned(
                              left: (todayWeekday - 1) * colWidth,
                              top: 0,
                              width: colWidth,
                              height: totalHeight,
                              child: ColoredBox(
                                color: cs.primary.withValues(
                                  alpha: dark ? 0.06 : 0.04,
                                ),
                              ),
                            ),
                          // Vertical column dividers
                          for (var c = 1; c < dayCount; c++)
                            Positioned(
                              left: c * colWidth,
                              top: 0,
                              bottom: 0,
                              width: 0.6,
                              child: ColoredBox(color: hairLineColor),
                            ),
                          // Horizontal row dividers (emphasize lunch after 4 & evening after 8)
                          for (var r = 1; r < displayNodes; r++)
                            if (r == 4 || r == 8)
                              Positioned(
                                left: 0,
                                right: 0,
                                top: r * slotHeight - 1.5,
                                height: 3,
                                child: DecoratedBox(
                                  decoration: BoxDecoration(
                                    color: breakBandColor,
                                    border: Border(
                                      bottom: BorderSide(
                                        color: breakLineColor,
                                        width: 0.9,
                                      ),
                                    ),
                                  ),
                                ),
                              )
                            else
                              Positioned(
                                left: 0,
                                right: 0,
                                top: r * slotHeight,
                                height: 0.6,
                                child: ColoredBox(color: hairLineColor),
                              ),
                          // Course blocks
                          for (final item in gridItems)
                            _buildGridCourseTile(
                              context,
                              item: item,
                              baseNodes: baseNodes,
                              colWidth: colWidth,
                              slotHeight: slotHeight,
                              displayNodes: displayNodes,
                              dayCount: dayCount,
                            ),
                          // Empty week subtle overlay
                          if (gridItems.isEmpty)
                            Center(
                              child: PillBadge(
                                label: sched == null ? '暂无课表' : '本周无课程',
                              ),
                            ),
                        ],
                      ),
                    );
                  },
                ),
              ),
            ],
          ),
        ],
      ),
    );
  }

  Widget _buildGridCourseTile(
    BuildContext context, {
    required ScheduleItem item,
    required List<ScheduleNode> baseNodes,
    required double colWidth,
    required double slotHeight,
    required int displayNodes,
    required int dayCount,
  }) {
    final cs = context.colorScheme;
    final dark = cs.brightness == Brightness.dark;
    final accent = kSchedulePalette[item.colorIdx % kSchedulePalette.length];
    final effectiveStep = math.min(
      item.step,
      displayNodes - item.startNode + 1,
    );
    final left = (item.day - 1) * colWidth + 2.0;
    final top = (item.startNode - 1) * slotHeight + 2.0;
    final width = math.max(0.0, colWidth - 4.0);
    final height = math.max(0.0, effectiveStep * slotHeight - 4.0);

    final bgColor = dark
        ? accent.withValues(alpha: 0.22)
        : Color.alphaBlend(accent.withValues(alpha: 0.16), cs.surface);
    final borderColor = accent.withValues(alpha: dark ? 0.50 : 0.42);
    final titleColor = dark
        ? Color.lerp(accent, Colors.white, 0.76)!
        : Color.lerp(accent, const Color(0xFF0F172A), 0.62)!;
    final roomColor = dark
        ? Color.lerp(accent, Colors.white, 0.54)!
        : Color.lerp(accent, const Color(0xFF334155), 0.48)!;

    final hasRoom = item.room.isNotEmpty;
    final nameMaxLines = effectiveStep <= 1
        ? (hasRoom ? 1 : 2)
        : (effectiveStep == 2 ? (hasRoom ? 3 : 4) : (hasRoom ? 5 : 6));

    return Positioned(
      left: left,
      top: top,
      width: width,
      height: height,
      child: ElasticPress(
        child: GestureDetector(
          onTap: () {
            HapticFeedback.selectionClick();
            _showCourseDetailSheet(item, baseNodes);
          },
          child: ClipRSuperellipse(
            borderRadius: AppRadius.all(8),
            child: DecoratedBox(
              decoration: ShapeDecoration(
                color: bgColor,
                shape: RoundedSuperellipseBorder(
                  borderRadius: AppRadius.all(8),
                  side: BorderSide(color: borderColor, width: 0.9),
                ),
              ),
              child: Row(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  Container(width: 2.5, color: accent),
                  Expanded(
                    child: Padding(
                      padding: const EdgeInsets.symmetric(
                        horizontal: 4,
                        vertical: 4,
                      ),
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.start,
                        children: [
                          Expanded(
                            child: Text(
                              item.name,
                              maxLines: nameMaxLines,
                              overflow: TextOverflow.ellipsis,
                              style: AppTextStyle.caption2
                                  .of(context, emphasized: true)
                                  .copyWith(
                                    fontSize: dayCount == 7 ? 10.0 : 11.0,
                                    height: 1.18,
                                    color: titleColor,
                                  ),
                            ),
                          ),
                          if (hasRoom)
                            Text(
                              item.room,
                              maxLines: 1,
                              overflow: TextOverflow.ellipsis,
                              style: AppTextStyle.caption2
                                  .of(context)
                                  .copyWith(
                                    fontSize: dayCount == 7 ? 8.8 : 9.4,
                                    height: 1.12,
                                    color: roomColor,
                                  ),
                            ),
                        ],
                      ),
                    ),
                  ),
                ],
              ),
            ),
          ),
        ),
      ),
    );
  }
}
