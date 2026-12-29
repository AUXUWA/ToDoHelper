import 'dart:async';

import 'package:flutter/services.dart';
import 'package:flutter/widgets.dart';
import 'package:prism_ui/icons/icons.dart';
import 'package:prism_ui/prism_ui.dart';

import '../core/api/device_client.dart';
import '../core/icons/app_glyphs.dart';
import '../core/models/device_models.dart';
import '../core/state/app_controller.dart';
import '../widgets/common_widgets.dart';

class AiVoiceView extends StatefulWidget {
  const AiVoiceView({super.key, required this.app});

  final AppController app;

  @override
  State<AiVoiceView> createState() => _AiVoiceViewState();
}

class _AiVoiceViewState extends State<AiVoiceView> {
  String _mode = 'chat'; // chat | tts
  String _tone = 'calm';
  String _lang = 'zh';
  String _split = 'cut5';
  bool _chatBusy = false;
  bool _speaking = false;
  List<AiMessage> _messages = const [];

  final _promptCtrl = TextEditingController();
  final _ttsCtrl = TextEditingController();
  final _scrollCtrl = ScrollController();

  static const _tones = [
    ('calm', '平稳'),
    ('tsundere', '傲娇'),
    ('angry', '生气'),
    ('surprised', '惊讶'),
    ('proud', '得意'),
    ('mock', '嘲讽'),
    ('command', '命令'),
    ('quip', '吐槽'),
  ];

  static const _langs = [
    ('zh', '中文'),
    ('ja', '日文'),
    ('en', '英文'),
    ('auto', '自动'),
  ];

  static const _splits = [
    ('cut5', '标点切分'),
    ('cut3', '中文句号'),
    ('cut4', '英文句号'),
    ('cut2', '凑50字'),
    ('cut1', '凑4句'),
    ('cut0', '不切分'),
  ];

  static const _quickPrompts = [
    '今天有什么课？',
    '今日待办',
    '开启 25 分钟专注',
    '讲个冷笑话',
  ];

  @override
  void initState() {
    super.initState();
    unawaited(_loadHistory());
  }

  @override
  void dispose() {
    _promptCtrl.dispose();
    _ttsCtrl.dispose();
    _scrollCtrl.dispose();
    super.dispose();
  }

  void _scrollToBottom() {
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (!mounted || !_scrollCtrl.hasClients) return;
      _scrollCtrl.animateTo(
        _scrollCtrl.position.maxScrollExtent,
        duration: const Duration(milliseconds: 220),
        curve: Curves.easeOutCubic,
      );
    });
  }

  Future<void> _loadHistory() async {
    try {
      final list = await widget.app.client.getAiHistory();
      if (mounted) {
        setState(
          () => _messages = list.where((m) => m.role != 'system').toList(),
        );
        _scrollToBottom();
      }
    } catch (_) {}
  }

  Future<void> _sendChat() async {
    final text = _promptCtrl.text.trim();
    if (text.isEmpty || _chatBusy) return;
    HapticFeedback.lightImpact();
    _promptCtrl.clear();

    final assistantIdx = _messages.length + 1;
    setState(() {
      _messages = [
        ..._messages,
        AiMessage(role: 'user', content: text),
        const AiMessage(role: 'assistant', content: ''),
      ];
      _chatBusy = true;
    });
    _scrollToBottom();

    final buf = StringBuffer();
    try {
      final reply = await widget.app.client.streamAiChat(
        text,
        onChunk: (chunk) {
          buf.write(chunk);
          if (!mounted) return;
          setState(() {
            if (assistantIdx < _messages.length) {
              final next = List<AiMessage>.from(_messages);
              next[assistantIdx] = AiMessage(
                role: 'assistant',
                content: buf.toString(),
              );
              _messages = next;
            }
          });
          _scrollToBottom();
        },
      );
      if (mounted && buf.isEmpty) {
        setState(() {
          if (assistantIdx < _messages.length) {
            final next = List<AiMessage>.from(_messages);
            next[assistantIdx] = AiMessage(role: 'assistant', content: reply);
            _messages = next;
          }
        });
      }
    } on ApiError catch (e) {
      // Fallback to non-streaming POST /api/v1/ai/chat if streaming endpoint unavailable
      if (buf.isEmpty && (e.status == 404 || e.status == 405 || e.status == 501)) {
        try {
          final reply = await widget.app.client.sendAiChat(text);
          if (mounted) {
            setState(() {
              if (assistantIdx < _messages.length) {
                final next = List<AiMessage>.from(_messages);
                next[assistantIdx] = AiMessage(role: 'assistant', content: reply);
                _messages = next;
              }
            });
          }
        } catch (fallbackErr) {
          _handleChatError(assistantIdx, fallbackErr);
        }
      } else {
        _handleChatError(assistantIdx, e);
      }
    } catch (e) {
      _handleChatError(assistantIdx, e);
    } finally {
      if (mounted) {
        setState(() => _chatBusy = false);
        _scrollToBottom();
      }
    }
  }

  void _handleChatError(int assistantIdx, Object err) {
    if (mounted) {
      setState(() {
        if (assistantIdx < _messages.length &&
            _messages[assistantIdx].content.isEmpty) {
          final next = List<AiMessage>.from(_messages)..removeAt(assistantIdx);
          _messages = next;
        }
      });
    }
    widget.app.notify(err.toString(), level: BannerLevel.error);
  }

  Future<void> _abortChat() async {
    HapticFeedback.selectionClick();
    try {
      await widget.app.client.abortAi();
      widget.app.notify('已请求停止生成', level: BannerLevel.info);
    } catch (e) {
      widget.app.notify(e.toString(), level: BannerLevel.error);
    }
  }

  Future<void> _clearHistory() async {
    try {
      await widget.app.client.clearAiHistory();
      if (mounted) setState(() => _messages = const []);
      widget.app.notify('已清空', level: BannerLevel.success);
    } catch (e) {
      widget.app.notify(e.toString(), level: BannerLevel.error);
    }
  }

  Future<void> _speak() async {
    final text = _ttsCtrl.text.trim();
    if (text.isEmpty || _speaking) return;
    HapticFeedback.lightImpact();
    setState(() => _speaking = true);
    try {
      await widget.app.client.speakVoice(
        text: text,
        tone: _tone,
        lang: _lang,
        split: _split,
      );
      _ttsCtrl.clear();
      widget.app.notify('已播报', level: BannerLevel.success);
    } catch (e) {
      widget.app.notify(e.toString(), level: BannerLevel.error);
    } finally {
      if (mounted) setState(() => _speaking = false);
    }
  }

  @override
  Widget build(BuildContext context) {
    final topPad = MediaQuery.paddingOf(context).top;
    final bottomInset = BottomInsetScope.of(context);

    final switcher = Padding(
      padding: EdgeInsets.fromLTRB(16, topPad + 16, 16, 10),
      child: SegmentedControl<String>(
        value: _mode,
        segments: [
          (
            'chat',
            _messages.isNotEmpty ? 'DeepSeek · ${_messages.length}' : 'DeepSeek',
          ),
          const ('tts', '语音播报'),
        ],
        onChanged: (v) {
          HapticFeedback.selectionClick();
          setState(() => _mode = v);
        },
      ),
    );

    if (_mode == 'chat') {
      return Column(
        children: [
          switcher,
          Expanded(child: _buildChatBody(context, bottomInset)),
        ],
      );
    }

    return ListView(
      padding: EdgeInsets.fromLTRB(0, 0, 0, bottomInset + 22),
      children: [
        switcher,
        Padding(
          padding: const EdgeInsets.symmetric(horizontal: 16),
          child: _buildTts(context),
        ),
      ],
    );
  }

  Widget _buildChatBody(BuildContext context, double bottomInset) {
    final cs = context.colorScheme;
    return Column(
      children: [
        Padding(
          padding: const EdgeInsets.fromLTRB(16, 0, 16, 8),
          child: Row(
            children: [
              const Expanded(
                child: SectionHeader(title: 'DeepSeek 对话', glyph: AppGlyphs.ai),
              ),
              if (_chatBusy) ...[
                SmallActionButton(
                  label: '停止',
                  destructive: true,
                  onPressed: _abortChat,
                ),
                const SizedBox(width: 6),
              ],
              SmallActionButton(
                glyph: AppGlyphs.refresh,
                onPressed: _loadHistory,
              ),
              const SizedBox(width: 6),
              SmallActionButton(
                glyph: AppGlyphs.trash,
                onPressed: _messages.isEmpty ? null : _clearHistory,
              ),
            ],
          ),
        ),
        Expanded(
          child: _messages.isEmpty && !_chatBusy
              ? Center(
                  child: Column(
                    mainAxisSize: MainAxisSize.min,
                    children: [
                      GlyphIcon(
                        AppGlyphs.ai,
                        size: 36,
                        color: cs.primary.withValues(alpha: 0.7),
                      ),
                      const SizedBox(height: 10),
                      Text(
                        '向桌面助手提问或下达待办指令',
                        style: AppTextStyle.footnote
                            .of(context)
                            .copyWith(color: cs.onSurfaceVariant),
                      ),
                    ],
                  ),
                )
              : ListView.builder(
                  controller: _scrollCtrl,
                  padding: const EdgeInsets.fromLTRB(16, 4, 16, 12),
                  itemCount: _messages.length,
                  itemBuilder: (context, i) {
                    final msg = _messages[i];
                    final isUser = msg.role == 'user';
                    final isStreamingPlaceholder =
                        !isUser && msg.content.isEmpty && _chatBusy;
                    return Align(
                      alignment: isUser
                          ? Alignment.centerRight
                          : Alignment.centerLeft,
                      child: Container(
                        margin: const EdgeInsets.only(bottom: 10),
                        constraints: const BoxConstraints(maxWidth: 310),
                        decoration: ShapeDecoration(
                          color: isUser
                              ? cs.primary
                              : context.raisedSurfaceLevel.colorOf(cs),
                          shape: AppShape.lg,
                        ),
                        padding: const EdgeInsets.symmetric(
                          horizontal: 14,
                          vertical: 10,
                        ),
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.start,
                          children: [
                            if (isStreamingPlaceholder)
                              Row(
                                mainAxisSize: MainAxisSize.min,
                                children: [
                                  PulsingDot(
                                    color: cs.primary,
                                    active: true,
                                    size: 6,
                                  ),
                                  const SizedBox(width: 6),
                                  Text(
                                    '思考中…',
                                    style: AppTextStyle.footnote
                                        .of(context)
                                        .copyWith(color: cs.onSurfaceVariant),
                                  ),
                                ],
                              )
                            else
                              _FormattedMessageText(
                                text: msg.content,
                                textColor: isUser ? cs.onPrimary : cs.onSurface,
                                codeBg: isUser
                                    ? cs.onPrimary.withValues(alpha: 0.14)
                                    : cs.onSurface.withValues(alpha: 0.08),
                              ),
                            if (!isUser && msg.content.isNotEmpty) ...[
                              const SizedBox(height: 6),
                              Align(
                                alignment: Alignment.centerRight,
                                child: GestureDetector(
                                  onTap: () {
                                    HapticFeedback.selectionClick();
                                    Clipboard.setData(
                                      ClipboardData(text: msg.content),
                                    );
                                    widget.app.notify(
                                      '已复制回复',
                                      level: BannerLevel.info,
                                    );
                                  },
                                  child: Row(
                                    mainAxisSize: MainAxisSize.min,
                                    children: [
                                      GlyphIcon(
                                        Glyphs.copy,
                                        size: 12,
                                        color: cs.onSurfaceVariant,
                                      ),
                                      const SizedBox(width: 4),
                                      Text(
                                        '复制',
                                        style: AppTextStyle.caption2
                                            .of(context)
                                            .copyWith(
                                              color: cs.onSurfaceVariant,
                                            ),
                                      ),
                                    ],
                                  ),
                                ),
                              ),
                            ],
                          ],
                        ),
                      ),
                    );
                  },
                ),
        ),
        // Fixed bottom prompt chips + floating input capsule
        Padding(
          padding: EdgeInsets.fromLTRB(16, 4, 16, bottomInset + 10),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              SizedBox(
                height: 34,
                child: ListView.separated(
                  scrollDirection: Axis.horizontal,
                  itemCount: _quickPrompts.length,
                  separatorBuilder: (_, _) => const SizedBox(width: 6),
                  itemBuilder: (_, idx) => SmallActionButton(
                    label: _quickPrompts[idx],
                    onPressed: _chatBusy
                        ? null
                        : () {
                            _promptCtrl.text = _quickPrompts[idx];
                            setState(() {});
                          },
                  ),
                ),
              ),
              const SizedBox(height: 8),
              SectionCard(
                radius: AppCorner.full,
                padding: const EdgeInsets.fromLTRB(16, 6, 8, 6),
                child: Row(
                  children: [
                    Expanded(
                      child: TextField(
                        controller: _promptCtrl,
                        decoration: const InputDecoration.collapsed(
                          hintText: '发消息…',
                        ),
                        onSubmitted: (_) => _sendChat(),
                      ),
                    ),
                    const SizedBox(width: 8),
                    if (_chatBusy)
                      SmallActionButton(
                        label: '停',
                        destructive: true,
                        onPressed: _abortChat,
                      )
                    else
                      SmallActionButton(
                        glyph: AppGlyphs.send,
                        primary: true,
                        onPressed: _sendChat,
                      ),
                  ],
                ),
              ),
            ],
          ),
        ),
      ],
    );
  }

  Widget _buildTts(BuildContext context) {
    final cs = context.colorScheme;
    return SectionCard(
      glowColor: cs.primary,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          const SectionHeader(title: '语气', glyph: AppGlyphs.speaker),
          const SizedBox(height: 10),
          GridView.count(
            padding: EdgeInsets.zero,
            primary: false,
            crossAxisCount: 4,
            shrinkWrap: true,
            physics: const NeverScrollableScrollPhysics(),
            crossAxisSpacing: 8,
            mainAxisSpacing: 8,
            childAspectRatio: 1.85,
            children: [
              for (final t in _tones)
                ChoiceTile(
                  label: t.$2,
                  compact: true,
                  selected: _tone == t.$1,
                  onPressed: () => setState(() => _tone = t.$1),
                ),
            ],
          ),
          const SizedBox(height: 12),
          Text(
            '语言',
            style: AppTextStyle.caption1
                .of(context, emphasized: true)
                .copyWith(color: cs.onSurfaceVariant),
          ),
          const SizedBox(height: 6),
          Row(
            children: [
              for (final l in _langs) ...[
                Expanded(
                  child: ChoiceTile(
                    label: l.$2,
                    compact: true,
                    selected: _lang == l.$1,
                    onPressed: () => setState(() => _lang = l.$1),
                  ),
                ),
                if (l.$1 != 'auto') const SizedBox(width: 8),
              ],
            ],
          ),
          const SizedBox(height: 12),
          Text(
            '断句模式',
            style: AppTextStyle.caption1
                .of(context, emphasized: true)
                .copyWith(color: cs.onSurfaceVariant),
          ),
          const SizedBox(height: 6),
          GridView.count(
            padding: EdgeInsets.zero,
            primary: false,
            crossAxisCount: 3,
            shrinkWrap: true,
            physics: const NeverScrollableScrollPhysics(),
            crossAxisSpacing: 8,
            mainAxisSpacing: 8,
            childAspectRatio: 2.3,
            children: [
              for (final s in _splits)
                ChoiceTile(
                  label: s.$2,
                  compact: true,
                  selected: _split == s.$1,
                  onPressed: () => setState(() => _split = s.$1),
                ),
            ],
          ),
          const SizedBox(height: 14),
          Row(
            children: [
              Expanded(
                child: TextField(
                  controller: _ttsCtrl,
                  decoration: const InputDecoration(hintText: '输入播报内容…'),
                  onSubmitted: (_) => _speak(),
                ),
              ),
              const SizedBox(width: 8),
              ElasticPress(
                child: FilledButton(
                  onPressed: _speaking ? null : _speak,
                  child: Text(_speaking ? '…' : '播报'),
                ),
              ),
            ],
          ),
        ],
      ),
    );
  }
}

/// Lightweight inline formatter for fenced code blocks, **bold**, and bullet lines.
class _FormattedMessageText extends StatelessWidget {
  const _FormattedMessageText({
    required this.text,
    required this.textColor,
    required this.codeBg,
  });

  final String text;
  final Color textColor;
  final Color codeBg;

  @override
  Widget build(BuildContext context) {
    final baseStyle = AppTextStyle.subheadline
        .of(context)
        .copyWith(color: textColor, height: 1.45);
    final codeBlockRe = RegExp(r'```[\w-]*\n?([\s\S]*?)```');
    final matches = codeBlockRe.allMatches(text).toList();
    if (matches.isEmpty) {
      return _buildRichParagraph(context, text, baseStyle);
    }

    final parts = <Widget>[];
    var pos = 0;
    for (final m in matches) {
      if (m.start > pos) {
        final before = text.substring(pos, m.start).trim();
        if (before.isNotEmpty) {
          parts.add(_buildRichParagraph(context, before, baseStyle));
          parts.add(const SizedBox(height: 6));
        }
      }
      final code = (m.group(1) ?? '').trimRight();
      parts.add(
        Container(
          width: double.infinity,
          padding: const EdgeInsets.all(10),
          decoration: BoxDecoration(
            color: codeBg,
            borderRadius: BorderRadius.circular(10),
          ),
          child: Text(
            code,
            style: baseStyle.copyWith(
              fontFamily: 'monospace',
              fontSize: 12.5,
            ),
          ),
        ),
      );
      parts.add(const SizedBox(height: 6));
      pos = m.end;
    }
    if (pos < text.length) {
      final tail = text.substring(pos).trim();
      if (tail.isNotEmpty) {
        parts.add(_buildRichParagraph(context, tail, baseStyle));
      }
    }
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: parts,
    );
  }

  Widget _buildRichParagraph(
    BuildContext context,
    String raw,
    TextStyle baseStyle,
  ) {
    final normalized = raw
        .split('\n')
        .map((line) {
          final trimmed = line.trimLeft();
          if (trimmed.startsWith('- ') || trimmed.startsWith('* ')) {
            return '• ${trimmed.substring(2)}';
          }
          return line;
        })
        .join('\n');

    final spans = <InlineSpan>[];
    final tokenRe = RegExp(r'\*\*(.+?)\*\*|`([^`]+)`');
    var cursor = 0;
    for (final m in tokenRe.allMatches(normalized)) {
      if (m.start > cursor) {
        spans.add(TextSpan(text: normalized.substring(cursor, m.start)));
      }
      if (m.group(1) != null) {
        spans.add(
          TextSpan(
            text: m.group(1),
            style: const TextStyle(fontWeight: FontWeight.w700),
          ),
        );
      } else if (m.group(2) != null) {
        spans.add(
          TextSpan(
            text: ' ${m.group(2)} ',
            style: TextStyle(
              fontFamily: 'monospace',
              backgroundColor: codeBg,
              fontSize: 13,
            ),
          ),
        );
      }
      cursor = m.end;
    }
    if (cursor < normalized.length) {
      spans.add(TextSpan(text: normalized.substring(cursor)));
    }
    return Text.rich(TextSpan(style: baseStyle, children: spans));
  }
}
