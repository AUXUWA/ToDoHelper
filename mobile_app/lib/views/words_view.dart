import 'dart:async';

import 'package:flutter/services.dart';
import 'package:flutter/widgets.dart';
import 'package:prism_ui/prism_ui.dart';

import '../core/icons/app_glyphs.dart';
import '../core/models/device_models.dart';
import '../core/state/app_controller.dart';
import '../widgets/common_widgets.dart';

class WordsView extends StatefulWidget {
  const WordsView({super.key, required this.app});

  final AppController app;

  @override
  State<WordsView> createState() => _WordsViewState();
}

class _WordsViewState extends State<WordsView> {
  String _sub = 'study'; // study | books | notebook | plan
  WordStats? _stats;
  List<WordBookInfo> _books = const [];
  List<WordItem> _queue = const [];
  int _cursor = 0;
  bool _revealed = false;
  bool _loading = false;
  bool _usingCache = false;
  int _pendingCount = 0;
  int _lastSyncTick = -1;

  List<WordItem> _notebookItems = const [];
  final _searchCtrl = TextEditingController();
  double _dailyNew = 15;
  double _dailyReview = 60;

  @override
  void initState() {
    super.initState();
    _queue = widget.app.wordOffline.loadTodayCache();
    _pendingCount = widget.app.wordOffline.loadPendingReviews().length;
    if (widget.app.online) {
      unawaited(_loadFromDevice());
    } else {
      _usingCache = true;
    }
  }

  @override
  void didUpdateWidget(covariant WordsView oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (widget.app.online && widget.app.wordSyncTick != _lastSyncTick) {
      _lastSyncTick = widget.app.wordSyncTick;
      unawaited(_loadFromDevice());
    }
  }

  @override
  void dispose() {
    _searchCtrl.dispose();
    super.dispose();
  }

  Future<void> _loadFromDevice() async {
    if (_loading) return;
    setState(() => _loading = true);
    try {
      final pending = widget.app.wordOffline.loadPendingReviews();
      if (pending.isNotEmpty) {
        final synced = await widget.app.client.syncWordReviews(pending);
        await widget.app.wordOffline.clearPendingReviews();
        _pendingCount = 0;
        if (synced > 0) {
          widget.app.notify('已同步 $synced 条', level: BannerLevel.success);
        }
      }
      final today = await widget.app.client.getTodayWords(limit: 80);
      final books = await widget.app.client.getWordBooks();
      if (!mounted) return;
      await widget.app.wordOffline.saveTodayCache(
        book: today.book,
        bookTitle: today.bookTitle,
        items: today.items,
      );
      setState(() {
        _queue = List<WordItem>.from(today.items);
        _cursor = 0;
        _revealed = false;
        _usingCache = false;
        _books = books;
        if (today.stats != null) {
          _stats = today.stats;
          _dailyNew = today.stats!.dailyNew.toDouble().clamp(5, 100);
          _dailyReview = today.stats!.dailyReviewMax.toDouble().clamp(10, 200);
        }
      });
    } catch (_) {
      if (!mounted) return;
      setState(() {
        _queue = widget.app.wordOffline.loadTodayCache();
        _usingCache = true;
      });
    } finally {
      if (mounted) setState(() => _loading = false);
    }
  }

  Future<void> _loadNotebook() async {
    if (!widget.app.online) return;
    try {
      final res = await widget.app.client.browseWordBook(
        'notebook',
        limit: 50,
        query: _searchCtrl.text.trim(),
      );
      if (mounted) setState(() => _notebookItems = res.items);
    } catch (_) {}
  }

  WordItem? get _currentCard =>
      _queue.isNotEmpty ? _queue[_cursor % _queue.length] : null;

  Future<void> _handleGrade(String grade) async {
    final card = _currentCard;
    if (card == null) return;
    HapticFeedback.lightImpact();
    final nextQueue = List<WordItem>.from(_queue);
    if (card.requeueCount < 3 && (grade == 'unknown' || grade == 'fuzzy')) {
      final gap = grade == 'unknown' ? 3 : 6;
      final pos = (_cursor + 1 + gap).clamp(0, nextQueue.length);
      nextQueue.insert(
        pos,
        card.copyWith(isRequeue: true, requeueCount: card.requeueCount + 1),
      );
    }
    setState(() {
      _queue = nextQueue;
      _cursor++;
      _revealed = false;
    });
    if (card.isRequeue) return;

    if (widget.app.online) {
      try {
        final r = await widget.app.client.reviewWord(card.spelling, grade);
        if (mounted && _stats != null) {
          setState(() {
            _stats = _stats!.copyWith(
              todayReviewed: r.todayReviewed,
              streakDays: r.streakDays,
            );
          });
        }
        return;
      } catch (_) {}
    }
    final list = await widget.app.wordOffline.enqueueReview(
      card.spelling,
      grade,
    );
    if (mounted) {
      setState(() {
        _pendingCount = list.length;
        _usingCache = true;
      });
    }
  }

  Future<void> _toggleStar(WordItem item) async {
    if (!widget.app.online) {
      widget.app.notify('设备离线', level: BannerLevel.warning);
      return;
    }
    try {
      if (item.inNotebook) {
        await widget.app.client.removeNotebookWord(item.spelling);
        widget.app.notify('已移出', level: BannerLevel.success);
      } else {
        await widget.app.client.upsertNotebookWord(item);
        widget.app.notify('已收藏', level: BannerLevel.success);
      }
      setState(() {
        _queue = _queue
            .map(
              (w) => w.spelling.toLowerCase() == item.spelling.toLowerCase()
                  ? w.copyWith(inNotebook: !item.inNotebook)
                  : w,
            )
            .toList();
      });
      if (_sub == 'notebook') unawaited(_loadNotebook());
    } catch (e) {
      widget.app.notify(e.toString(), level: BannerLevel.error);
    }
  }

  @override
  Widget build(BuildContext context) {
    final topPad = MediaQuery.paddingOf(context).top;
    final bottomInset = BottomInsetScope.of(context);

    return ListView(
      padding: EdgeInsets.fromLTRB(16, topPad + 6, 16, bottomInset + 22),
      children: [
        Padding(
          padding: const EdgeInsets.symmetric(vertical: 10),
          child: SegmentedControl<String>(
            value: _sub,
            segments: const [
              ('study', '背词'),
              ('books', '词书'),
              ('notebook', '生词'),
              ('plan', '配额'),
            ],
            onChanged: (v) {
              HapticFeedback.selectionClick();
              setState(() => _sub = v);
              if (v == 'notebook') unawaited(_loadNotebook());
            },
          ),
        ),
        const SizedBox(height: 8),
        if (_sub == 'study') ..._buildStudy(context),
        if (_sub == 'books') ..._buildBooks(context),
        if (_sub == 'notebook') ..._buildNotebook(context),
        if (_sub == 'plan') ..._buildPlan(context),
      ],
    );
  }

  List<Widget> _buildStudy(BuildContext context) {
    final cs = context.colorScheme;
    final card = _currentCard;

    return [
      Row(
        children: [
          Expanded(
            child: MetricTile(
              label: '今日',
              value:
                  '${_stats?.todayReviewed ?? 0}/${_stats?.dailyCount ?? 15}',
            ),
          ),
          const SizedBox(width: 8),
          Expanded(
            child: MetricTile(
              label: '连击',
              value: '${_stats?.streakDays ?? 0}d',
            ),
          ),
          const SizedBox(width: 8),
          Expanded(
            child: MetricTile(
              label: _pendingCount > 0 ? '待传' : '队列',
              value: _pendingCount > 0 ? '$_pendingCount' : '${_queue.length}',
              valueColor: _pendingCount > 0 ? cs.warning : null,
            ),
          ),
        ],
      ),
      const SizedBox(height: 12),
      SectionCard(
        padding: const EdgeInsets.all(20),
        glowColor: cs.primary,
        child: card == null
            ? Padding(
                padding: const EdgeInsets.symmetric(vertical: 28),
                child: Column(
                  children: [
                    Text(
                      _loading ? '同步中…' : '暂无词卡',
                      style: AppTextStyle.callout
                          .of(context, emphasized: true)
                          .copyWith(color: cs.onSurfaceVariant),
                    ),
                    const SizedBox(height: 12),
                    SmallActionButton(
                      label: '同步',
                      glyph: AppGlyphs.refresh,
                      primary: true,
                      onPressed: _loading ? null : _loadFromDevice,
                    ),
                  ],
                ),
              )
            : Column(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  Row(
                    children: [
                      PillBadge(
                        label: _usingCache
                            ? '离线'
                            : (_stats?.bookTitle.isNotEmpty ?? false)
                            ? _stats!.bookTitle
                            : '词库',
                        backgroundColor: _usingCache
                            ? cs.warningContainer
                            : null,
                        foregroundColor: _usingCache
                            ? cs.onWarningContainer
                            : null,
                      ),
                      const Spacer(),
                      SmallActionButton(
                        glyph: AppGlyphs.speaker,
                        onPressed: () => widget.app.client
                            .speakVoice(text: card.spelling, lang: 'en')
                            .then(
                              (_) => widget.app.notify(
                                '朗读 ${card.spelling}',
                                level: BannerLevel.success,
                              ),
                            )
                            .catchError(
                              (Object e) => widget.app.notify(
                                e.toString(),
                                level: BannerLevel.error,
                              ),
                            ),
                      ),
                      const SizedBox(width: 6),
                      SmallActionButton(
                        glyph: AppGlyphs.star,
                        primary: card.inNotebook,
                        onPressed: () => _toggleStar(card),
                      ),
                      const SizedBox(width: 6),
                      SmallActionButton(
                        glyph: AppGlyphs.monitor,
                        onPressed: () => widget.app.client
                            .pushWordToDesktop(card, speak: true)
                            .then(
                              (_) => widget.app.notify(
                                '已推屏',
                                level: BannerLevel.success,
                              ),
                            )
                            .catchError(
                              (Object e) => widget.app.notify(
                                e.toString(),
                                level: BannerLevel.error,
                              ),
                            ),
                      ),
                    ],
                  ),
                  const SizedBox(height: 24),
                  GestureDetector(
                    behavior: HitTestBehavior.opaque,
                    onTap: () {
                      HapticFeedback.selectionClick();
                      setState(() => _revealed = !_revealed);
                    },
                    child: AnimatedSwitcher(
                      duration: const Duration(milliseconds: 220),
                      switchInCurve: Curves.easeOutCubic,
                      transitionBuilder: (child, anim) => FadeTransition(
                        opacity: anim,
                        child: ScaleTransition(
                          scale: Tween<double>(begin: 0.96, end: 1.0).animate(
                            anim,
                          ),
                          child: child,
                        ),
                      ),
                      child: Column(
                        key: ValueKey('${card.spelling}:$_revealed'),
                        children: [
                          Text(
                            card.spelling,
                            textAlign: TextAlign.center,
                            style: AppTextStyle.display
                                .of(context, emphasized: true)
                                .copyWith(fontSize: 36, color: cs.onSurface),
                          ),
                          if (card.phonetic.isNotEmpty) ...[
                            const SizedBox(height: 6),
                            Text(
                              card.phonetic,
                              style: AppTextStyle.subheadline
                                  .of(context)
                                  .copyWith(color: cs.primary),
                            ),
                          ],
                          const SizedBox(height: 20),
                          if (_revealed)
                            DecoratedBox(
                              decoration: ShapeDecoration(
                                color: context.raisedSurfaceLevel.colorOf(cs),
                                shape: AppShape.lg,
                              ),
                              child: Padding(
                                padding: const EdgeInsets.all(14),
                                child: Column(
                                  crossAxisAlignment: CrossAxisAlignment.start,
                                  children: [
                                    Text(
                                      card.meaning.isNotEmpty
                                          ? card.meaning
                                          : '—',
                                      style: AppTextStyle.callout
                                          .of(context, emphasized: true)
                                          .copyWith(color: cs.onSurface),
                                    ),
                                    if (card.example.isNotEmpty) ...[
                                      const SizedBox(height: 8),
                                      Text(
                                        card.example,
                                        style: AppTextStyle.footnote
                                            .of(context)
                                            .copyWith(
                                              color: cs.onSurfaceVariant,
                                            ),
                                      ),
                                    ],
                                    if (card.exampleCn.isNotEmpty) ...[
                                      const SizedBox(height: 4),
                                      Text(
                                        card.exampleCn,
                                        style: AppTextStyle.caption1
                                            .of(context)
                                            .copyWith(
                                              color: cs.onSurfaceVariant,
                                            ),
                                      ),
                                    ],
                                  ],
                                ),
                              ),
                            )
                          else
                            Padding(
                              padding: const EdgeInsets.symmetric(vertical: 18),
                              child: PillBadge(label: '轻触释义'),
                            ),
                        ],
                      ),
                    ),
                  ),
                  const SizedBox(height: 22),
                  Row(
                    children: [
                      Expanded(
                        child: SmallActionButton(
                          label: '忘记',
                          destructive: true,
                          onPressed: () => _handleGrade('unknown'),
                        ),
                      ),
                      const SizedBox(width: 8),
                      Expanded(
                        child: SmallActionButton(
                          label: '模糊',
                          onPressed: () => _handleGrade('fuzzy'),
                        ),
                      ),
                      const SizedBox(width: 8),
                      Expanded(
                        child: SmallActionButton(
                          label: '认识',
                          primary: true,
                          onPressed: () => _handleGrade('known'),
                        ),
                      ),
                    ],
                  ),
                ],
              ),
      ),
    ];
  }

  List<Widget> _buildBooks(BuildContext context) {
    final cs = context.colorScheme;
    if (_books.isEmpty) {
      return [
        SectionCard(
          padding: const EdgeInsets.symmetric(vertical: 28),
          child: Center(
            child: SmallActionButton(
              label: '刷新词书',
              glyph: AppGlyphs.refresh,
              onPressed: _loadFromDevice,
            ),
          ),
        ),
      ];
    }
    return [
      GroupedSection(
        children: [
          for (final b in _books)
            PressSurface(
              fill: Colors.transparent,
              shape: const RoundedRectangleBorder(),
              padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 13),
              onPressed: () async {
                HapticFeedback.selectionClick();
                try {
                  await widget.app.client.selectWordBook(b.name);
                  widget.app.notify(b.title, level: BannerLevel.success);
                  await _loadFromDevice();
                } catch (e) {
                  widget.app.notify(e.toString(), level: BannerLevel.error);
                }
              },
              child: Row(
                children: [
                  Expanded(
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        Text(
                          b.title,
                          style: AppTextStyle.subheadline
                              .of(context, emphasized: true)
                              .copyWith(color: cs.onSurface),
                        ),
                        const SizedBox(height: 2),
                        Text(
                          '${b.wordCount} 词 · ${formatBytes(b.fileSize)}',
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
                  ),
                  if (b.isActive) const SelectionCheck(),
                ],
              ),
            ),
        ],
      ),
    ];
  }

  List<Widget> _buildNotebook(BuildContext context) {
    final cs = context.colorScheme;
    return [
      SectionCard(
        padding: const EdgeInsets.symmetric(horizontal: 14, vertical: 10),
        child: Row(
          children: [
            Expanded(
              child: TextField(
                controller: _searchCtrl,
                decoration: const InputDecoration.collapsed(hintText: '搜索生词…'),
                onSubmitted: (_) => _loadNotebook(),
              ),
            ),
            SmallActionButton(
              glyph: AppGlyphs.refresh,
              onPressed: _loadNotebook,
            ),
          ],
        ),
      ),
      const SizedBox(height: 12),
      if (_notebookItems.isEmpty)
        SectionCard(
          padding: const EdgeInsets.symmetric(vertical: 28),
          child: Center(
            child: Text(
              '空',
              style: AppTextStyle.footnote
                  .of(context)
                  .copyWith(color: cs.onSurfaceVariant),
            ),
          ),
        )
      else
        GroupedSection(
          children: [
            for (final w in _notebookItems)
              Padding(
                padding: const EdgeInsets.symmetric(
                  horizontal: 14,
                  vertical: 11,
                ),
                child: Row(
                  children: [
                    Expanded(
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.start,
                        children: [
                          Text(
                            w.spelling,
                            style: AppTextStyle.subheadline
                                .of(context, emphasized: true)
                                .copyWith(color: cs.onSurface),
                          ),
                          if (w.meaning.isNotEmpty)
                            Text(
                              w.meaning,
                              maxLines: 1,
                              overflow: TextOverflow.ellipsis,
                              style: AppTextStyle.caption1
                                  .of(context)
                                  .copyWith(color: cs.onSurfaceVariant),
                            ),
                        ],
                      ),
                    ),
                    SmallActionButton(
                      glyph: AppGlyphs.trash,
                      destructive: true,
                      onPressed: () => _toggleStar(w.copyWith(inNotebook: true)),
                    ),
                  ],
                ),
              ),
          ],
        ),
    ];
  }

  List<Widget> _buildPlan(BuildContext context) {
    final cs = context.colorScheme;
    return [
      SectionCard(
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Row(
              children: [
                Text(
                  '每日新词',
                  style: AppTextStyle.subheadline
                      .of(context)
                      .copyWith(color: cs.onSurface),
                ),
                const Spacer(),
                Text(
                  '${_dailyNew.round()}',
                  style: AppTextStyle.headline
                      .of(context, emphasized: true)
                      .copyWith(
                        color: cs.primary,
                        fontFeatures: const [FontFeature.tabularFigures()],
                      ),
                ),
              ],
            ),
            Slider(
              value: _dailyNew,
              min: 5,
              max: 100,
              divisions: 19,
              onChanged: (v) => setState(() => _dailyNew = v),
            ),
            const SizedBox(height: 10),
            Row(
              children: [
                Text(
                  '复习上限',
                  style: AppTextStyle.subheadline
                      .of(context)
                      .copyWith(color: cs.onSurface),
                ),
                const Spacer(),
                Text(
                  '${_dailyReview.round()}',
                  style: AppTextStyle.headline
                      .of(context, emphasized: true)
                      .copyWith(
                        color: cs.primary,
                        fontFeatures: const [FontFeature.tabularFigures()],
                      ),
                ),
              ],
            ),
            Slider(
              value: _dailyReview,
              min: 10,
              max: 200,
              divisions: 19,
              onChanged: (v) => setState(() => _dailyReview = v),
            ),
            const SizedBox(height: 14),
            ElasticPress(
              child: FilledButton(
                onPressed: () async {
                  HapticFeedback.lightImpact();
                  try {
                    await widget.app.client.updateWordConfig({
                      'daily_new': _dailyNew.round(),
                      'daily_review_max': _dailyReview.round(),
                    });
                    widget.app.notify('已保存', level: BannerLevel.success);
                    await _loadFromDevice();
                  } catch (e) {
                    widget.app.notify(e.toString(), level: BannerLevel.error);
                  }
                },
                child: const Text('保存'),
              ),
            ),
          ],
        ),
      ),
    ];
  }
}
