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
  bool _wasOnline = false;
  int _pendingCount = 0;
  int _lastSyncTick = -1;
  String? _armedDeleteBook;
  double _dragDx = 0;

  List<WordItem> _notebookItems = const [];
  final _searchCtrl = TextEditingController();
  bool _nbFormOpen = false;
  final _nbSpellCtrl = TextEditingController();
  final _nbPhonCtrl = TextEditingController();
  final _nbMeanCtrl = TextEditingController();
  final _nbExCtrl = TextEditingController();

  double _dailyNew = 15;
  double _dailyReview = 60;

  @override
  void initState() {
    super.initState();
    _wasOnline = widget.app.online;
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
    final nowOnline = widget.app.online;
    final cameOnline = !_wasOnline && nowOnline;
    _wasOnline = nowOnline;
    if (cameOnline) {
      unawaited(_loadFromDevice());
    } else if (nowOnline && widget.app.wordSyncTick != _lastSyncTick) {
      _lastSyncTick = widget.app.wordSyncTick;
      unawaited(_loadFromDevice());
    }
  }

  @override
  void dispose() {
    _searchCtrl.dispose();
    _nbSpellCtrl.dispose();
    _nbPhonCtrl.dispose();
    _nbMeanCtrl.dispose();
    _nbExCtrl.dispose();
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
          widget.app.notify('已同步 $synced 条离线评分', level: BannerLevel.success);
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
      (_queue.isNotEmpty && _cursor < _queue.length) ? _queue[_cursor] : null;

  bool get _queueFinished => _queue.isNotEmpty && _cursor >= _queue.length;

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
      _dragDx = 0;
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

  Future<void> _addManualNotebookWord() async {
    final sp = _nbSpellCtrl.text.trim();
    if (sp.isEmpty) {
      widget.app.notify('请输入单词拼写', level: BannerLevel.warning);
      return;
    }
    try {
      await widget.app.client.upsertNotebookWord(
        WordItem(
          spelling: sp,
          phonetic: _nbPhonCtrl.text.trim(),
          meaning: _nbMeanCtrl.text.trim(),
          example: _nbExCtrl.text.trim(),
          inNotebook: true,
        ),
      );
      _nbSpellCtrl.clear();
      _nbPhonCtrl.clear();
      _nbMeanCtrl.clear();
      _nbExCtrl.clear();
      setState(() => _nbFormOpen = false);
      widget.app.notify('已添加到生词本：$sp', level: BannerLevel.success);
      unawaited(_loadNotebook());
    } catch (e) {
      widget.app.notify(e.toString(), level: BannerLevel.error);
    }
  }

  Future<void> _deleteBook(WordBookInfo b) async {
    if (_armedDeleteBook != b.name) {
      HapticFeedback.selectionClick();
      setState(() => _armedDeleteBook = b.name);
      Timer(const Duration(seconds: 4), () {
        if (mounted && _armedDeleteBook == b.name) {
          setState(() => _armedDeleteBook = null);
        }
      });
      return;
    }
    setState(() => _armedDeleteBook = null);
    try {
      await widget.app.client.deleteWordBook(b.name);
      widget.app.notify('已删除词书：${b.title}', level: BannerLevel.success);
      await _loadFromDevice();
    } catch (e) {
      widget.app.notify(e.toString(), level: BannerLevel.error);
    }
  }

  Future<void> _openHistorySheet() async {
    if (!widget.app.online) {
      widget.app.notify('设备离线，无法读取历史', level: BannerLevel.warning);
      return;
    }
    List<Map<String, dynamic>> items = const [];
    try {
      items = await widget.app.client.getWordHistory(limit: 60);
    } catch (e) {
      widget.app.notify(e.toString(), level: BannerLevel.error);
      return;
    }
    if (!mounted) return;
    showSheet<void>(
      context: context,
      builder: (ctx) {
        final cs = ctx.colorScheme;
        return PrismScaffold(
          bar: const PreferredSize(
            preferredSize: Size.fromHeight(54),
            child: AppBar(title: Text('最近复习历史')),
          ),
          body: items.isEmpty
              ? Center(
                  child: Text(
                    '暂无复习记录',
                    style: AppTextStyle.footnote
                        .of(ctx)
                        .copyWith(color: cs.onSurfaceVariant),
                  ),
                )
              : ListView.separated(
                  padding: const EdgeInsets.fromLTRB(16, 10, 16, 28),
                  itemCount: items.length,
                  separatorBuilder: (_, _) => const SizedBox(height: 6),
                  itemBuilder: (_, idx) {
                    final it = items[idx];
                    final spelling = (it['spelling'] ?? '').toString();
                    final result = (it['result'] ?? '').toString();
                    final at = it['at'] is num ? (it['at'] as num).toInt() : 0;
                    final label = switch (result) {
                      'known' => '认识',
                      'fuzzy' => '模糊',
                      'unknown' => '忘记',
                      _ => result,
                    };
                    final badgeColor = switch (result) {
                      'known' => cs.success,
                      'fuzzy' => cs.warning,
                      'unknown' => cs.error,
                      _ => cs.onSurfaceVariant,
                    };
                    String timeStr = '';
                    if (at > 0) {
                      final dt = DateTime.fromMillisecondsSinceEpoch(at * 1000);
                      timeStr =
                          '${dt.month}/${dt.day} ${dt.hour.toString().padLeft(2, '0')}:${dt.minute.toString().padLeft(2, '0')}';
                    }
                    return SectionCard(
                      padding: const EdgeInsets.symmetric(
                        horizontal: 14,
                        vertical: 10,
                      ),
                      child: Row(
                        children: [
                          Expanded(
                            child: Text(
                              spelling,
                              style: AppTextStyle.subheadline
                                  .of(ctx, emphasized: true)
                                  .copyWith(color: cs.onSurface),
                            ),
                          ),
                          PillBadge(label: label, dotColor: badgeColor),
                          if (timeStr.isNotEmpty) ...[
                            const SizedBox(width: 8),
                            Text(
                              timeStr,
                              style: AppTextStyle.caption2
                                  .of(ctx)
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
                    );
                  },
                ),
        );
      },
    );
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
    final progress = _queue.isNotEmpty
        ? (_cursor / _queue.length).clamp(0.0, 1.0)
        : 0.0;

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
              label: _pendingCount > 0 ? '待传' : '进度',
              value: _pendingCount > 0
                  ? '$_pendingCount'
                  : '${_cursor.clamp(0, _queue.length)}/${_queue.length}',
              valueColor: _pendingCount > 0 ? cs.warning : null,
            ),
          ),
        ],
      ),
      if (_queue.isNotEmpty) ...[
        const SizedBox(height: 10),
        ClipRSuperellipse(
          borderRadius: AppRadius.full,
          child: SizedBox(
            height: 5,
            child: Stack(
              fit: StackFit.expand,
              children: [
                ColoredBox(color: cs.onSurface.withValues(alpha: 0.08)),
                FractionallySizedBox(
                  alignment: Alignment.centerLeft,
                  widthFactor: progress,
                  child: ColoredBox(
                    color: _queueFinished ? cs.success : cs.primary,
                  ),
                ),
              ],
            ),
          ),
        ),
      ],
      const SizedBox(height: 12),
      SectionCard(
        padding: const EdgeInsets.all(20),
        glowColor: _queueFinished ? cs.success : cs.primary,
        child: _queueFinished
            ? Padding(
                padding: const EdgeInsets.symmetric(vertical: 24),
                child: Column(
                  children: [
                    PillBadge(
                      label: '本轮已完成',
                      dotColor: cs.success,
                    ),
                    const SizedBox(height: 12),
                    Text(
                      '太棒了！今日队列已全部刷完',
                      style: AppTextStyle.title3
                          .of(context, emphasized: true)
                          .copyWith(color: cs.onSurface),
                    ),
                    const SizedBox(height: 6),
                    Text(
                      '已复习 ${_queue.length} 张词卡 · 连击 ${_stats?.streakDays ?? 0} 天',
                      style: AppTextStyle.footnote
                          .of(context)
                          .copyWith(color: cs.onSurfaceVariant),
                    ),
                    const SizedBox(height: 18),
                    Row(
                      mainAxisAlignment: MainAxisAlignment.center,
                      children: [
                        SmallActionButton(
                          label: '再来一轮',
                          onPressed: () => setState(() {
                            _cursor = 0;
                            _revealed = false;
                          }),
                        ),
                        const SizedBox(width: 10),
                        SmallActionButton(
                          label: '同步新队列',
                          glyph: AppGlyphs.refresh,
                          primary: true,
                          onPressed: _loading ? null : _loadFromDevice,
                        ),
                      ],
                    ),
                  ],
                ),
              )
            : card == null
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
                      const SizedBox(width: 6),
                      PillBadge(
                        label: '${_cursor + 1}/${_queue.length}',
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
                  const SizedBox(height: 20),
                  GestureDetector(
                    behavior: HitTestBehavior.opaque,
                    onTap: () {
                      HapticFeedback.selectionClick();
                      setState(() => _revealed = !_revealed);
                    },
                    onHorizontalDragUpdate: (d) {
                      setState(
                        () => _dragDx = (_dragDx + d.delta.dx).clamp(-90.0, 90.0),
                      );
                    },
                    onHorizontalDragEnd: (_) {
                      if (_dragDx > 56) {
                        unawaited(_handleGrade('known'));
                      } else if (_dragDx < -56) {
                        unawaited(_handleGrade('unknown'));
                      } else {
                        setState(() => _dragDx = 0);
                      }
                    },
                    onHorizontalDragCancel: () => setState(() => _dragDx = 0),
                    child: Transform.translate(
                      offset: Offset(_dragDx * 0.4, 0),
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
                            if (_dragDx.abs() > 24)
                              Padding(
                                padding: const EdgeInsets.only(bottom: 6),
                                child: PillBadge(
                                  label: _dragDx > 0 ? '右滑 · 认识' : '左滑 · 忘记',
                                  dotColor:
                                      _dragDx > 0 ? cs.success : cs.error,
                                ),
                              ),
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
                            const SizedBox(height: 18),
                            if (_revealed)
                              DecoratedBox(
                                decoration: ShapeDecoration(
                                  color: context.raisedSurfaceLevel.colorOf(cs),
                                  shape: AppShape.lg,
                                ),
                                child: Padding(
                                  padding: const EdgeInsets.all(14),
                                  child: Column(
                                    crossAxisAlignment:
                                        CrossAxisAlignment.start,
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
                              const Padding(
                                padding: EdgeInsets.symmetric(vertical: 16),
                                child: PillBadge(label: '轻触释义 · 左右滑动评分'),
                              ),
                          ],
                        ),
                      ),
                    ),
                  ),
                  const SizedBox(height: 20),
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
      const SizedBox(height: 10),
      Row(
        mainAxisAlignment: MainAxisAlignment.end,
        children: [
          SmallActionButton(
            label: '复习历史',
            glyph: AppGlyphs.clock,
            onPressed: _openHistorySheet,
          ),
        ],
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
                  if (b.isActive)
                    const Padding(
                      padding: EdgeInsets.only(right: 6),
                      child: SelectionCheck(),
                    ),
                  if (!b.isBuiltin && !b.isNotebook)
                    SmallActionButton(
                      label: _armedDeleteBook == b.name ? '确认删' : null,
                      glyph:
                          _armedDeleteBook == b.name ? null : AppGlyphs.trash,
                      destructive: true,
                      onPressed: () => _deleteBook(b),
                    ),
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
              label: _nbFormOpen ? '收起' : '添加',
              glyph: _nbFormOpen ? null : AppGlyphs.plus,
              primary: !_nbFormOpen,
              onPressed: () => setState(() => _nbFormOpen = !_nbFormOpen),
            ),
            const SizedBox(width: 6),
            SmallActionButton(
              glyph: AppGlyphs.clock,
              onPressed: _openHistorySheet,
            ),
            const SizedBox(width: 6),
            SmallActionButton(
              glyph: AppGlyphs.refresh,
              onPressed: _loadNotebook,
            ),
          ],
        ),
      ),
      if (_nbFormOpen) ...[
        const SizedBox(height: 10),
        SectionCard(
          glowColor: cs.primary,
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              const SectionHeader(title: '手动添加生词', glyph: AppGlyphs.plus),
              const SizedBox(height: 10),
              TextField(
                controller: _nbSpellCtrl,
                decoration: const InputDecoration(hintText: '单词拼写（必填）'),
              ),
              const SizedBox(height: 8),
              TextField(
                controller: _nbPhonCtrl,
                decoration: const InputDecoration(hintText: '音标（可选，如 /əˈbændən/）'),
              ),
              const SizedBox(height: 8),
              TextField(
                controller: _nbMeanCtrl,
                decoration: const InputDecoration(hintText: '中文释义'),
              ),
              const SizedBox(height: 8),
              TextField(
                controller: _nbExCtrl,
                decoration: const InputDecoration(hintText: '例句（可选）'),
              ),
              const SizedBox(height: 12),
              FilledButton(
                onPressed: _addManualNotebookWord,
                child: const Text('存入生词本'),
              ),
            ],
          ),
        ),
      ],
      const SizedBox(height: 12),
      if (_notebookItems.isEmpty)
        SectionCard(
          padding: const EdgeInsets.symmetric(vertical: 28),
          child: Center(
            child: Text(
              '生词本为空',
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
