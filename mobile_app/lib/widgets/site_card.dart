import 'package:flutter/services.dart';
import 'package:flutter/widgets.dart';
import 'package:prism_ui/prism_ui.dart';

import '../core/icons/app_glyphs.dart';
import '../core/models/device_models.dart';
import 'common_widgets.dart';

class SiteCard extends StatefulWidget {
  const SiteCard({
    super.key,
    required this.summary,
    required this.onCast,
    required this.onRefresh,
    required this.onSaveUrl,
  });

  final SiteSummary? summary;
  final VoidCallback onCast;
  final Future<void> Function() onRefresh;
  final Future<void> Function(String url) onSaveUrl;

  @override
  State<SiteCard> createState() => _SiteCardState();
}

class _SiteCardState extends State<SiteCard> {
  final _urlCtrl = TextEditingController();
  bool _busySync = false;
  bool _cfgOpen = false;
  int _selectedIdx = -1;

  @override
  void initState() {
    super.initState();
    _urlCtrl.text = widget.summary?.siteUrl ?? '';
    _syncDefaultSelection();
  }

  @override
  void didUpdateWidget(covariant SiteCard oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (widget.summary?.siteUrl != oldWidget.summary?.siteUrl &&
        (widget.summary?.siteUrl.isNotEmpty ?? false)) {
      _urlCtrl.text = widget.summary!.siteUrl;
    }
    if (widget.summary?.github.levels.length !=
        oldWidget.summary?.github.levels.length) {
      _syncDefaultSelection();
    }
  }

  void _syncDefaultSelection() {
    final gh = widget.summary?.github;
    if (gh != null && gh.valid && gh.levels.isNotEmpty) {
      _selectedIdx = gh.levels.length - 1;
    } else {
      _selectedIdx = -1;
    }
  }

  @override
  void dispose() {
    _urlCtrl.dispose();
    super.dispose();
  }

  DateTime? _parseYmd(String s) {
    final m = RegExp(r'^(\d{4})-(\d{2})-(\d{2})').firstMatch(s.trim());
    if (m == null) return null;
    return DateTime.utc(
      int.parse(m.group(1)!),
      int.parse(m.group(2)!),
      int.parse(m.group(3)!),
    );
  }

  String _fmtYmd(DateTime d) =>
      '${d.year}-${d.month.toString().padLeft(2, '0')}-${d.day.toString().padLeft(2, '0')}';

  Future<void> _handleRefresh() async {
    if (_busySync) return;
    setState(() => _busySync = true);
    try {
      await widget.onRefresh();
    } finally {
      if (mounted) setState(() => _busySync = false);
    }
  }

  @override
  Widget build(BuildContext context) {
    final cs = context.colorScheme;
    final summary = widget.summary;
    final gh = summary?.github;
    final blog = summary?.blog;

    final levels = gh?.levels ?? const <int>[];
    var toDate = gh != null ? _parseYmd(gh.to) : null;
    if (toDate == null && gh != null && levels.isNotEmpty) {
      final fromDate = _parseYmd(gh.from);
      if (fromDate != null) {
        toDate = fromDate.add(Duration(days: levels.length - 1));
      }
    }
    const cols = 26;
    final cells = <({int idx, int level, String date})>[];
    if (gh != null && gh.valid && levels.isNotEmpty && toDate != null) {
      final lastIdx = levels.length - 1;
      final lastWday = toDate.weekday % 7;
      final lastPos = (cols - 1) * 7 + lastWday;
      for (var c = 0; c < cols; c++) {
        for (var r = 0; r < 7; r++) {
          final pos = c * 7 + r;
          final delta = lastPos - pos;
          final idx = lastIdx - delta;
          if (idx >= 0 && idx < levels.length) {
            cells.add((
              idx: idx,
              level: levels[idx].clamp(0, 4),
              date: _fmtYmd(toDate.subtract(Duration(days: delta))),
            ));
          } else {
            cells.add((idx: -1, level: 0, date: ''));
          }
        }
      }
    }

    Color heatColor(int lvl) {
      final base = cs.success;
      return switch (lvl) {
        1 => base.withValues(alpha: 0.28),
        2 => base.withValues(alpha: 0.54),
        3 => base.withValues(alpha: 0.80),
        4 => base,
        _ => cs.onSurface.withValues(alpha: 0.08),
      };
    }

    final selectedCell = _selectedIdx >= 0
        ? cells.where((c) => c.idx == _selectedIdx).firstOrNull
        : null;

    return SectionCard(
      glowColor: cs.success,
      glowAlignment: Alignment.topLeft,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          SectionHeader(
            title: gh != null && gh.valid && gh.username.isNotEmpty
                ? '@${gh.username}'
                : '站点动态',
            glyph: AppGlyphs.globe,
            glyphColor: cs.success,
            trailing: Row(
              mainAxisSize: MainAxisSize.min,
              children: [
                SmallActionButton(
                  glyph: AppGlyphs.edit,
                  onPressed: () => setState(() => _cfgOpen = !_cfgOpen),
                ),
                const SizedBox(width: 6),
                SmallActionButton(
                  glyph: AppGlyphs.monitor,
                  onPressed: widget.onCast,
                ),
                const SizedBox(width: 6),
                SmallActionButton(
                  glyph: AppGlyphs.refresh,
                  onPressed: _busySync ? null : _handleRefresh,
                ),
              ],
            ),
          ),
          if (_cfgOpen) ...[
            const SizedBox(height: 10),
            Row(
              children: [
                Expanded(
                  child: TextField(
                    controller: _urlCtrl,
                    decoration: const InputDecoration(hintText: 'https://...'),
                  ),
                ),
                const SizedBox(width: 8),
                SmallActionButton(
                  label: '保存',
                  primary: true,
                  onPressed: () async {
                    await widget.onSaveUrl(_urlCtrl.text);
                    if (mounted) setState(() => _cfgOpen = false);
                  },
                ),
              ],
            ),
          ],
          const SizedBox(height: 12),
          if (gh != null && gh.valid) ...[
            Row(
              children: [
                Expanded(
                  child: MetricTile(label: '全年', value: '${gh.total}'),
                ),
                const SizedBox(width: 8),
                Expanded(
                  child: MetricTile(label: '连更', value: '${gh.streakCurrent}d'),
                ),
                const SizedBox(width: 8),
                Expanded(
                  child: MetricTile(label: '今日', value: '${gh.todayCount}'),
                ),
              ],
            ),
            const SizedBox(height: 12),
            SingleChildScrollView(
              scrollDirection: Axis.horizontal,
              reverse: true,
              child: Row(
                children: [
                  for (var c = 0; c < cols; c++)
                    Padding(
                      padding: const EdgeInsets.only(right: 3.5),
                      child: Column(
                        children: [
                          for (var r = 0; r < 7; r++)
                            Padding(
                              padding: const EdgeInsets.only(bottom: 3.5),
                              child: GestureDetector(
                                onTap: cells[c * 7 + r].idx >= 0
                                    ? () {
                                        HapticFeedback.selectionClick();
                                        setState(
                                          () =>
                                              _selectedIdx = cells[c * 7 + r].idx,
                                        );
                                      }
                                    : null,
                                child: AnimatedContainer(
                                  duration: const Duration(milliseconds: 140),
                                  width: 10.5,
                                  height: 10.5,
                                  decoration: BoxDecoration(
                                    color: heatColor(cells[c * 7 + r].level),
                                    borderRadius: BorderRadius.circular(3),
                                    border:
                                        cells[c * 7 + r].idx >= 0 &&
                                            cells[c * 7 + r].idx == _selectedIdx
                                        ? Border.all(color: cs.primary, width: 1.5)
                                        : null,
                                  ),
                                ),
                              ),
                            ),
                        ],
                      ),
                    ),
                ],
              ),
            ),
            const SizedBox(height: 8),
            Row(
              children: [
                Text(
                  selectedCell != null
                      ? '${selectedCell.date} · L${selectedCell.level}'
                      : '—',
                  style: AppTextStyle.caption2
                      .of(context, emphasized: true)
                      .copyWith(
                        color: cs.onSurfaceVariant,
                        fontFeatures: const [FontFeature.tabularFigures()],
                      ),
                ),
                const Spacer(),
                for (var lvl = 0; lvl <= 4; lvl++)
                  Container(
                    width: 8,
                    height: 8,
                    margin: const EdgeInsets.only(left: 3),
                    decoration: BoxDecoration(
                      color: heatColor(lvl),
                      borderRadius: BorderRadius.circular(2),
                    ),
                  ),
              ],
            ),
          ] else
            Text(
              '未同步',
              style: AppTextStyle.caption1
                  .of(context)
                  .copyWith(color: cs.onSurfaceVariant),
            ),
          if (blog != null && blog.posts.isNotEmpty) ...[
            const SizedBox(height: 12),
            for (final post in blog.posts.take(3))
              Padding(
                padding: const EdgeInsets.only(top: 6),
                child: DecoratedBox(
                  decoration: ShapeDecoration(
                    color: context.raisedSurfaceLevel.colorOf(cs),
                    shape: AppShape.md,
                  ),
                  child: Padding(
                    padding: const EdgeInsets.symmetric(
                      horizontal: 11,
                      vertical: 8,
                    ),
                    child: Row(
                      children: [
                        Expanded(
                          child: Text(
                            post.title,
                            style: AppTextStyle.footnote
                                .of(context, emphasized: true)
                                .copyWith(color: cs.onSurface),
                            maxLines: 1,
                            overflow: TextOverflow.ellipsis,
                          ),
                        ),
                        if (post.date.isNotEmpty) ...[
                          const SizedBox(width: 8),
                          Text(
                            post.date.length >= 10
                                ? post.date.substring(5, 10)
                                : post.date,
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
                      ],
                    ),
                  ),
                ),
              ),
          ],
        ],
      ),
    );
  }
}
