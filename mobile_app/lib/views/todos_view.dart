import 'dart:async';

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
  String? _selectedDate;
  int _priority = 0;
  bool _busyAdd = false;
  int? _armedDeleteId;

  // Schedule state
  int _viewWeek = 1;
  int _selectedDay = 0; // 0 = all week, 1..7 = Mon..Sun
  bool _busySchedule = false;

  final _titleCtrl = TextEditingController();
  final _searchCtrl = TextEditingController();

  @override
  void initState() {
    super.initState();
    _syncDefaultWeek();
  }

  void _syncDefaultWeek() {
    final s = widget.app.schedule;
    if (s == null) return;
    final w = s.currentWeek ?? calcScheduleWeek(s.startDate, s.maxWeek);
    _viewWeek = w > 0 ? w : 1;
  }

  @override
  void dispose() {
    _titleCtrl.dispose();
    _searchCtrl.dispose();
    super.dispose();
  }

  String _toDateKey(int y, int m, int d) =>
      '$y-${m.toString().padLeft(2, '0')}-${d.toString().padLeft(2, '0')}';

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
    setState(() {
      _calYear = y;
      _calMonth = m;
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
                              setState(() => _syncDefaultWeek());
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
    final allCells = <({String key, int day, bool inMonth})>[];
    for (var i = 0; i < startWday; i++) {
      final d = DateTime(_calYear, _calMonth, 1 - (startWday - i));
      allCells.add((
        key: _toDateKey(d.year, d.month, d.day),
        day: d.day,
        inMonth: false,
      ));
    }
    for (var d = 1; d <= daysInMonth; d++) {
      allCells.add((
        key: _toDateKey(_calYear, _calMonth, d),
        day: d,
        inMonth: true,
      ));
    }
    while (allCells.length % 7 != 0) {
      final nextDay = allCells.length - startWday - daysInMonth + 1;
      final d = DateTime(_calYear, _calMonth + 1, nextDay);
      allCells.add((
        key: _toDateKey(d.year, d.month, d.day),
        day: d.day,
        inMonth: false,
      ));
    }

    List<({String key, int day, bool inMonth})> cells = allCells;
    if (!_monthExpanded) {
      final focusKey = _selectedDate ?? todayKey;
      final idx = allCells.indexWhere((c) => c.key == focusKey);
      final row = idx >= 0 ? idx ~/ 7 : 0;
      cells = allCells.sublist(row * 7, row * 7 + 7);
    }

    final kw = _searchCtrl.text.trim().toLowerCase();
    final visible = todos.where((t) {
      if (_filter == 'open' && t.done) return false;
      if (_filter == 'done' && !t.done) return false;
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
                  onPressed: () => _shiftMonth(-1),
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
                  onPressed: () => _shiftMonth(1),
                ),
                const Spacer(),
                if (_selectedDate != null) ...[
                  SmallActionButton(
                    label: '全部',
                    onPressed: () => setState(() => _selectedDate = null),
                  ),
                  const SizedBox(width: 6),
                ],
                SmallActionButton(
                  label: _monthExpanded ? '周' : '月',
                  onPressed: () =>
                      setState(() => _monthExpanded = !_monthExpanded),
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
              child: GridView.count(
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
                            setState(
                              () => _selectedDate = isSel ? null : cell.key,
                            );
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
                                if (mk != null)
                                  Padding(
                                    padding: const EdgeInsets.only(top: 2),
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
                                            margin: const EdgeInsets.only(
                                              left: 2,
                                            ),
                                            decoration: BoxDecoration(
                                              color: isSel
                                                  ? cs.onPrimary.withValues(
                                                      alpha: 0.7,
                                                    )
                                                  : cs.success,
                                              shape: BoxShape.circle,
                                            ),
                                          ),
                                      ],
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
              glyph: AppGlyphs.plus,
              primary: true,
              onPressed: _busyAdd ? null : _handleAddTodo,
            ),
          ],
        ),
      ),
      const SizedBox(height: 12),

      // 3. Filter Pills + Todo List
      Row(
        children: [
          for (final f in [
            ('open', '进行中'),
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
          const Spacer(),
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
              PressSurface(
                fill: Colors.transparent,
                shape: const RoundedRectangleBorder(),
                padding: const EdgeInsets.symmetric(
                  horizontal: 14,
                  vertical: 11,
                ),
                onPressed: () => _handleToggle(item),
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
                          if (item.priority > 0 || item.dueTs > 0) ...[
                            const SizedBox(height: 3),
                            Row(
                              children: [
                                if (item.priority > 0)
                                  Container(
                                    width: 6,
                                    height: 6,
                                    margin: const EdgeInsets.only(right: 6),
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
                      glyph: _armedDeleteId == item.id ? null : AppGlyphs.trash,
                      destructive: true,
                      onPressed: () => _handleDelete(item.id),
                    ),
                  ],
                ),
              ),
          ],
        ),
    ];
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
    final shownItems = _selectedDay == 0
        ? activeItems
        : activeItems.where((it) => it.day == _selectedDay).toList();
    shownItems.sort((a, b) {
      final dc = a.day.compareTo(b.day);
      return dc != 0 ? dc : a.startNode.compareTo(b.startNode);
    });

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
                      ? () => setState(() => _viewWeek--)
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
                if (curWeek == _viewWeek) ...[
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
                      ? () => setState(() => _viewWeek++)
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
            const SizedBox(height: 12),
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
        ),
      ),
      const SizedBox(height: 12),
      if (shownItems.isEmpty)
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
                  final range = resolveItemTimeRange(
                    item,
                    sched?.nodes ?? kDefaultScheduleNodes,
                  );
                  final accent =
                      kSchedulePalette[item.colorIdx % kSchedulePalette.length];
                  return Padding(
                    padding: const EdgeInsets.symmetric(
                      horizontal: 14,
                      vertical: 12,
                    ),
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
                          label: '${item.startNode}-${item.startNode + item.step - 1}节',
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
}
