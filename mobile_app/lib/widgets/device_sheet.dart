import 'package:flutter/services.dart';
import 'package:flutter/widgets.dart';
import 'package:prism_ui/icons/icons.dart';
import 'package:prism_ui/prism_ui.dart';

import '../core/api/device_client.dart';
import '../core/icons/app_glyphs.dart';
import '../core/models/device_models.dart';
import '../core/state/app_controller.dart';
import 'common_widgets.dart';

Future<void> showDeviceManagerSheet(
  BuildContext context,
  AppController controller,
) {
  return showSheet<void>(
    context: context,
    builder: (ctx) => _DeviceManagerSheet(controller: controller),
  );
}

class _DeviceManagerSheet extends StatefulWidget {
  const _DeviceManagerSheet({required this.controller});

  final AppController controller;

  @override
  State<_DeviceManagerSheet> createState() => _DeviceManagerSheetState();
}

class _DeviceManagerSheetState extends State<_DeviceManagerSheet> {
  final _nameCtrl = TextEditingController();
  final _urlCtrl = TextEditingController();
  final _tokenCtrl = TextEditingController();
  bool _adding = false;

  @override
  void dispose() {
    _nameCtrl.dispose();
    _urlCtrl.dispose();
    _tokenCtrl.dispose();
    super.dispose();
  }

  void _saveNew() {
    if (_urlCtrl.text.trim().isEmpty) return;
    HapticFeedback.mediumImpact();
    final url = normalizeBaseUrl(_urlCtrl.text);
    final name = _nameCtrl.text.trim().isEmpty
        ? url.replaceFirst(RegExp(r'^https?://'), '')
        : _nameCtrl.text.trim();
    final id = 'dev_${DateTime.now().millisecondsSinceEpoch}';
    final next = [
      ...widget.controller.profiles,
      DeviceProfile(
        id: id,
        name: name,
        baseUrl: url,
        token: _tokenCtrl.text.trim(),
      ),
    ];
    widget.controller.saveProfiles(next, selectId: id);
    _nameCtrl.clear();
    _urlCtrl.clear();
    _tokenCtrl.clear();
    setState(() => _adding = false);
    Navigator.of(context).pop();
  }

  void _remove(String id) {
    final remaining = widget.controller.profiles
        .where((p) => p.id != id)
        .toList();
    if (remaining.isEmpty) return;
    HapticFeedback.lightImpact();
    widget.controller.saveProfiles(remaining);
    setState(() {});
  }

  @override
  Widget build(BuildContext context) {
    final cs = context.colorScheme;
    final profiles = widget.controller.profiles;
    final activeId = widget.controller.activeId;

    return PrismScaffold(
      bar: PreferredSize(
        preferredSize: const Size.fromHeight(56),
        child: AppBar(
          title: const Text('设备'),
          actions: [
            SmallActionButton(
              label: _adding ? '收起' : '新增',
              glyph: _adding ? Glyphs.close : AppGlyphs.plus,
              onPressed: () {
                HapticFeedback.selectionClick();
                setState(() => _adding = !_adding);
              },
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
            AnimatedSize(
              duration: const Duration(milliseconds: 280),
              curve: Curves.easeOutCubic,
              alignment: Alignment.topCenter,
              child: _adding
                  ? Padding(
                      padding: const EdgeInsets.only(bottom: 14),
                      child: SectionCard(
                        glowColor: cs.primary,
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.stretch,
                          children: [
                            TextField(
                              controller: _nameCtrl,
                              decoration: const InputDecoration(
                                hintText: '名称',
                              ),
                            ),
                            const SizedBox(height: 10),
                            TextField(
                              controller: _urlCtrl,
                              decoration: const InputDecoration(
                                hintText: 'http://todohelper.local',
                              ),
                            ),
                            const SizedBox(height: 10),
                            TextField(
                              controller: _tokenCtrl,
                              decoration: const InputDecoration(
                                hintText: 'Token（可选）',
                              ),
                            ),
                            const SizedBox(height: 14),
                            FilledButton(
                              onPressed: _saveNew,
                              child: const Text('保存并连接'),
                            ),
                          ],
                        ),
                      ),
                    )
                  : const SizedBox.shrink(),
            ),
            for (final p in profiles)
              Padding(
                padding: const EdgeInsets.only(bottom: 10),
                child: ElasticPress(
                  child: Card(
                    isSelected: p.id == activeId,
                    radius: AppCorner.lg,
                    padding: const EdgeInsets.symmetric(
                      horizontal: 14,
                      vertical: 12,
                    ),
                    onPressed: () {
                      HapticFeedback.selectionClick();
                      widget.controller.selectProfile(p.id);
                      Navigator.of(context).pop();
                    },
                    child: Row(
                      children: [
                        if (p.id == activeId) ...[
                          PulsingDot(
                            color: widget.controller.online
                                ? cs.success
                                : cs.primary,
                            active: widget.controller.online,
                            size: 8,
                          ),
                          const SizedBox(width: 10),
                        ],
                        Expanded(
                          child: Column(
                            crossAxisAlignment: CrossAxisAlignment.start,
                            children: [
                              Text(
                                p.name,
                                style: AppTextStyle.callout
                                    .of(context, emphasized: true)
                                    .copyWith(color: cs.onSurface),
                              ),
                              const SizedBox(height: 2),
                              Text(
                                p.baseUrl,
                                style: AppTextStyle.caption1
                                    .of(context)
                                    .copyWith(color: cs.onSurfaceVariant),
                                maxLines: 1,
                                overflow: TextOverflow.ellipsis,
                              ),
                            ],
                          ),
                        ),
                        if (p.id == activeId)
                          const Padding(
                            padding: EdgeInsets.only(right: 6),
                            child: SelectionCheck(),
                          ),
                        if (profiles.length > 1)
                          SmallActionButton(
                            glyph: AppGlyphs.trash,
                            destructive: true,
                            onPressed: () => _remove(p.id),
                          ),
                      ],
                    ),
                  ),
                ),
              ),
          ],
        ),
      ),
    );
  }
}
