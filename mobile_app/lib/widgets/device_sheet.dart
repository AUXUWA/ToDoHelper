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
  bool _formOpen = false;
  String? _editingId;

  @override
  void dispose() {
    _nameCtrl.dispose();
    _urlCtrl.dispose();
    _tokenCtrl.dispose();
    super.dispose();
  }

  void _openNew() {
    HapticFeedback.selectionClick();
    if (_formOpen && _editingId == null) {
      setState(() => _formOpen = false);
      return;
    }
    _editingId = null;
    _nameCtrl.clear();
    _urlCtrl.clear();
    _tokenCtrl.clear();
    setState(() => _formOpen = true);
  }

  void _openEdit(DeviceProfile p) {
    HapticFeedback.selectionClick();
    _editingId = p.id;
    _nameCtrl.text = p.name;
    _urlCtrl.text = p.baseUrl;
    _tokenCtrl.text = p.token;
    setState(() => _formOpen = true);
  }

  void _saveProfile() {
    if (_urlCtrl.text.trim().isEmpty) return;
    HapticFeedback.mediumImpact();
    final url = normalizeBaseUrl(_urlCtrl.text);
    final name = _nameCtrl.text.trim().isEmpty
        ? url.replaceFirst(RegExp(r'^https?://'), '')
        : _nameCtrl.text.trim();
    final tok = _tokenCtrl.text.trim();

    if (_editingId != null) {
      final editId = _editingId!;
      final next = [
        for (final p in widget.controller.profiles)
          p.id == editId
              ? p.copyWith(name: name, baseUrl: url, token: tok)
              : p,
      ];
      widget.controller.saveProfiles(next, selectId: editId);
    } else {
      final id = 'dev_${DateTime.now().millisecondsSinceEpoch}';
      final next = [
        ...widget.controller.profiles,
        DeviceProfile(id: id, name: name, baseUrl: url, token: tok),
      ];
      widget.controller.saveProfiles(next, selectId: id);
    }
    _editingId = null;
    _nameCtrl.clear();
    _urlCtrl.clear();
    _tokenCtrl.clear();
    setState(() => _formOpen = false);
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
              label: _formOpen ? '收起' : '新增',
              glyph: _formOpen ? Glyphs.close : AppGlyphs.plus,
              onPressed: _openNew,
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
              child: _formOpen
                  ? Padding(
                      padding: const EdgeInsets.only(bottom: 14),
                      child: SectionCard(
                        glowColor: cs.primary,
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.stretch,
                          children: [
                            Text(
                              _editingId != null ? '编辑设备档案' : '新增设备档案',
                              style: AppTextStyle.footnote
                                  .of(context, emphasized: true)
                                  .copyWith(color: cs.primary),
                            ),
                            const SizedBox(height: 10),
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
                              onPressed: _saveProfile,
                              child: Text(
                                _editingId != null ? '保存修改并重连' : '保存并连接',
                              ),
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
                        SmallActionButton(
                          glyph: AppGlyphs.edit,
                          onPressed: () => _openEdit(p),
                        ),
                        if (profiles.length > 1) ...[
                          const SizedBox(width: 6),
                          SmallActionButton(
                            glyph: AppGlyphs.trash,
                            destructive: true,
                            onPressed: () => _remove(p.id),
                          ),
                        ],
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
