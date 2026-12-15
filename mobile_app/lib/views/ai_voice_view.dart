import 'dart:async';

import 'package:flutter/services.dart';
import 'package:flutter/widgets.dart';
import 'package:prism_ui/icons/icons.dart';
import 'package:prism_ui/prism_ui.dart';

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
  bool _chatBusy = false;
  bool _speaking = false;
  List<AiMessage> _messages = const [];

  final _promptCtrl = TextEditingController();
  final _ttsCtrl = TextEditingController();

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
    super.dispose();
  }

  Future<void> _loadHistory() async {
    try {
      final list = await widget.app.client.getAiHistory();
      if (mounted) {
        setState(
          () => _messages = list.where((m) => m.role != 'system').toList(),
        );
      }
    } catch (_) {}
  }

  Future<void> _sendChat() async {
    final text = _promptCtrl.text.trim();
    if (text.isEmpty || _chatBusy) return;
    HapticFeedback.lightImpact();
    _promptCtrl.clear();
    setState(() {
      _messages = [..._messages, AiMessage(role: 'user', content: text)];
      _chatBusy = true;
    });
    try {
      final reply = await widget.app.client.sendAiChat(text);
      if (mounted) {
        setState(() {
          _messages = [
            ..._messages,
            AiMessage(role: 'assistant', content: reply),
          ];
        });
      }
    } catch (e) {
      widget.app.notify(e.toString(), level: BannerLevel.error);
    } finally {
      if (mounted) setState(() => _chatBusy = false);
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

    return ListView(
      padding: EdgeInsets.fromLTRB(16, topPad + 6, 16, bottomInset + 22),
      children: [
        Padding(
          padding: const EdgeInsets.symmetric(vertical: 10),
          child: SegmentedControl<String>(
            value: _mode,
            segments: [
              ('chat', _messages.isNotEmpty ? 'DeepSeek · ${_messages.length}' : 'DeepSeek'),
              const ('tts', '语音播报'),
            ],
            onChanged: (v) {
              HapticFeedback.selectionClick();
              setState(() => _mode = v);
            },
          ),
        ),
        const SizedBox(height: 8),
        if (_mode == 'chat') _buildChat(context) else _buildTts(context),
      ],
    );
  }

  Widget _buildChat(BuildContext context) {
    final cs = context.colorScheme;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SectionCard(
          glowColor: cs.primary,
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              SectionHeader(
                title: 'DeepSeek',
                glyph: AppGlyphs.ai,
                trailing: Row(
                  mainAxisSize: MainAxisSize.min,
                  children: [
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
              const SizedBox(height: 14),
              if (_messages.isEmpty && !_chatBusy)
                Padding(
                  padding: const EdgeInsets.symmetric(vertical: 34),
                  child: Center(
                    child: GlyphIcon(
                      AppGlyphs.ai,
                      size: 32,
                      color: cs.primary.withValues(alpha: 0.7),
                    ),
                  ),
                )
              else
                Column(
                  crossAxisAlignment: CrossAxisAlignment.stretch,
                  children: [
                    for (final msg in _messages)
                      Align(
                        alignment: msg.role == 'user'
                            ? Alignment.centerRight
                            : Alignment.centerLeft,
                        child: GestureDetector(
                          onLongPress: () {
                            HapticFeedback.selectionClick();
                            Clipboard.setData(ClipboardData(text: msg.content));
                            widget.app.notify('已复制', level: BannerLevel.info);
                          },
                          child: Container(
                            margin: const EdgeInsets.only(bottom: 10),
                            constraints: const BoxConstraints(maxWidth: 300),
                            decoration: ShapeDecoration(
                              color: msg.role == 'user'
                                  ? cs.primary
                                  : context.raisedSurfaceLevel.colorOf(cs),
                              shape: AppShape.lg,
                            ),
                            padding: const EdgeInsets.symmetric(
                              horizontal: 14,
                              vertical: 10,
                            ),
                            child: Text(
                              msg.content,
                              style: AppTextStyle.subheadline
                                  .of(context)
                                  .copyWith(
                                    color: msg.role == 'user'
                                        ? cs.onPrimary
                                        : cs.onSurface,
                                  ),
                            ),
                          ),
                        ),
                      ),
                    if (_chatBusy)
                      Align(
                        alignment: Alignment.centerLeft,
                        child: Padding(
                          padding: const EdgeInsets.only(bottom: 8),
                          child: PillBadge(
                            label: '思考中…',
                            dotColor: cs.primary,
                          ),
                        ),
                      ),
                  ],
                ),
            ],
          ),
        ),
        const SizedBox(height: 10),
        SingleChildScrollView(
          scrollDirection: Axis.horizontal,
          child: Row(
            children: [
              for (final q in _quickPrompts) ...[
                SmallActionButton(
                  label: q,
                  onPressed: _chatBusy
                      ? null
                      : () {
                          _promptCtrl.text = q;
                          setState(() {});
                        },
                ),
                const SizedBox(width: 6),
              ],
            ],
          ),
        ),
        const SizedBox(height: 10),
        SectionCard(
          padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 8),
          child: Row(
            children: [
              Expanded(
                child: TextField(
                  controller: _promptCtrl,
                  decoration: const InputDecoration.collapsed(hintText: '发消息…'),
                  onSubmitted: (_) => _sendChat(),
                ),
              ),
              const SizedBox(width: 8),
              SmallActionButton(
                glyph: AppGlyphs.send,
                primary: true,
                onPressed: _chatBusy ? null : _sendChat,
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
