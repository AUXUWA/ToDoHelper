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
  bool _fullYear = false;
  bool _postsExpanded = false;
  int _selectedIdx = -1;

  static const double _cellSize = 10.5;
  static const double _cellGap = 3.5;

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

  void _showPostDetail(BuildContext context, SiteBlogPost post) {
    final cs = context.colorScheme;
    final fullUrl = post.url.startsWith('http')
        ? post.url
        : (widget.summary?.siteUrl.isNotEmpty == true && post.url.isNotEmpty
              ? '${widget.summary!.siteUrl.replaceAll(RegExp(r'/+$'), '')}/${post.url.replaceFirst(RegExp(r'^/+'), '')}'
              : post.url);

    showSheet<void>(
      context: context,
      builder: (ctx) => Padding(
        padding: const EdgeInsets.fromLTRB(20, 8, 20, 24),
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Wrap(
              spacing: 6,
              runSpacing: 6,
              children: [
                if (post.pinned)
                  PillBadge(
                    label: '置顶',
                    backgroundColor: cs.primaryContainer,
                    foregroundColor: cs.onPrimaryContainer,
                  ),
                if (post.category.isNotEmpty)
                  PillBadge(label: post.category),
                if (post.date.isNotEmpty)
                  PillBadge(label: post.date),
              ],
            ),
            const SizedBox(height: 10),
            Text(
              post.title,
              style: AppTextStyle.title3
                  .of(ctx, emphasized: true)
                  .copyWith(color: cs.onSurface),
            ),
            const SizedBox(height: 10),
            Text(
              post.description.isNotEmpty ? post.description : '（该文章暂无摘要）',
              style: AppTextStyle.body
                  .of(ctx)
                  .copyWith(color: cs.onSurfaceVariant, height: 1.5),
            ),
            if (fullUrl.isNotEmpty) ...[
              const SizedBox(height: 14),
              FilledButton(
                onPressed: () async {
                  await Clipboard.setData(ClipboardData(text: fullUrl));
                  if (ctx.mounted) {
                    Navigator.of(ctx).pop();
                    BannerHost.maybeOf(context)?.show(
                      '文章链接已复制',
                      level: BannerLevel.success,
                    );
                  }
                },
                child: const Text('复制文章链接'),
              ),
            ],
          ],
        ),
      ),
    );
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
    final cols = _fullYear ? 52 : 26;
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

    final palette = [
      cs.onSurface.withValues(alpha: 0.08),
      cs.success.withValues(alpha: 0.28),
      cs.success.withValues(alpha: 0.54),
      cs.success.withValues(alpha: 0.80),
      cs.success,
    ];

    final selectedCell = _selectedIdx >= 0
        ? cells.where((c) => c.idx == _selectedIdx).firstOrNull
        : null;

    const pitch = _cellSize + _cellGap;
    final canvasW = cols * pitch - _cellGap;
    const canvasH = 7 * pitch - _cellGap;

    final visiblePosts = blog == null
        ? const <SiteBlogPost>[]
        : (_postsExpanded ? blog.posts : blog.posts.take(3).toList());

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
                if (gh != null && gh.valid) ...[
                  SmallActionButton(
                    label: _fullYear ? '全年' : '近6月',
                    onPressed: () => setState(() => _fullYear = !_fullYear),
                  ),
                  const SizedBox(width: 6),
                ],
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
          if (gh != null && gh.valid && cells.isNotEmpty) ...[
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
              child: RepaintBoundary(
                child: GestureDetector(
                  behavior: HitTestBehavior.opaque,
                  onTapDown: (details) {
                    final col = (details.localPosition.dx / pitch).floor();
                    final row = (details.localPosition.dy / pitch).floor();
                    if (col < 0 || col >= cols || row < 0 || row >= 7) return;
                    final picked = cells[col * 7 + row];
                    if (picked.idx >= 0) {
                      HapticFeedback.selectionClick();
                      setState(() => _selectedIdx = picked.idx);
                    }
                  },
                  child: CustomPaint(
                    size: Size(canvasW, canvasH),
                    painter: _HeatmapPainter(
                      cols: cols,
                      cells: cells,
                      selectedIdx: _selectedIdx,
                      palette: palette,
                      selectColor: cs.primary,
                      cellSize: _cellSize,
                      pitch: pitch,
                    ),
                  ),
                ),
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
                      color: palette[lvl],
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
            Row(
              children: [
                Text(
                  '博客文章 (${blog.totalPosts > 0 ? blog.totalPosts : blog.posts.length})',
                  style: AppTextStyle.caption1
                      .of(context, emphasized: true)
                      .copyWith(color: cs.onSurfaceVariant),
                ),
                const Spacer(),
                if (blog.posts.length > 3)
                  SmallActionButton(
                    label: _postsExpanded
                        ? '收起'
                        : '展开全部 (${blog.posts.length})',
                    onPressed: () =>
                        setState(() => _postsExpanded = !_postsExpanded),
                  ),
              ],
            ),
            for (final post in visiblePosts)
              Padding(
                padding: const EdgeInsets.only(top: 6),
                child: PressSurface(
                  fill: context.raisedSurfaceLevel.colorOf(cs),
                  shape: AppShape.md,
                  padding: const EdgeInsets.symmetric(
                    horizontal: 11,
                    vertical: 9,
                  ),
                  onPressed: () => _showPostDetail(context, post),
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      Row(
                        children: [
                          if (post.pinned) ...[
                            PillBadge(
                              label: '置顶',
                              backgroundColor: cs.primaryContainer,
                              foregroundColor: cs.onPrimaryContainer,
                            ),
                            const SizedBox(width: 5),
                          ],
                          if (post.category.isNotEmpty) ...[
                            PillBadge(label: post.category),
                            const SizedBox(width: 6),
                          ],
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
                      if (_postsExpanded && post.description.isNotEmpty) ...[
                        const SizedBox(height: 4),
                        Text(
                          post.description,
                          maxLines: 2,
                          overflow: TextOverflow.ellipsis,
                          style: AppTextStyle.caption1
                              .of(context)
                              .copyWith(color: cs.onSurfaceVariant),
                        ),
                      ],
                    ],
                  ),
                ),
              ),
          ],
        ],
      ),
    );
  }
}

class _HeatmapPainter extends CustomPainter {
  const _HeatmapPainter({
    required this.cols,
    required this.cells,
    required this.selectedIdx,
    required this.palette,
    required this.selectColor,
    required this.cellSize,
    required this.pitch,
  });

  final int cols;
  final List<({int idx, int level, String date})> cells;
  final int selectedIdx;
  final List<Color> palette;
  final Color selectColor;
  final double cellSize;
  final double pitch;

  @override
  void paint(Canvas canvas, Size size) {
    final fillPaint = Paint()..style = PaintingStyle.fill;
    final radius = const Radius.circular(3);

    Rect? selectedRect;
    for (var c = 0; c < cols; c++) {
      for (var r = 0; r < 7; r++) {
        final cell = cells[c * 7 + r];
        final rect = Rect.fromLTWH(c * pitch, r * pitch, cellSize, cellSize);
        fillPaint.color = cell.idx >= 0
            ? palette[cell.level.clamp(0, 4)]
            : palette[0].withValues(alpha: 0.35);
        canvas.drawRRect(RRect.fromRectAndRadius(rect, radius), fillPaint);
        if (cell.idx >= 0 && cell.idx == selectedIdx) {
          selectedRect = rect;
        }
      }
    }
    if (selectedRect != null) {
      final strokePaint = Paint()
        ..style = PaintingStyle.stroke
        ..strokeWidth = 1.5
        ..color = selectColor;
      canvas.drawRRect(RRect.fromRectAndRadius(selectedRect, radius), strokePaint);
    }
  }

  @override
  bool shouldRepaint(covariant _HeatmapPainter old) =>
      old.cols != cols ||
      old.selectedIdx != selectedIdx ||
      old.cells != cells ||
      old.selectColor != selectColor;
}
