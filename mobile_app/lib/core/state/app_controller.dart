import 'dart:async';
import 'dart:convert';

import 'package:flutter/widgets.dart';
import 'package:prism_ui/prism_ui.dart';
import 'package:shared_preferences/shared_preferences.dart';

import '../api/device_client.dart';
import '../models/device_models.dart';
import '../parsers/word_offline.dart';

enum LinkState { connecting, ok, auth, err }

class AppController extends ChangeNotifier {
  AppController({SharedPreferences? prefs})
    : _prefs = prefs,
      wordOffline = WordOfflineStore(prefs) {
    _loadProfiles();
    client.configure(activeProfile.baseUrl, activeProfile.token);
  }

  static const _kProfiles = 'th_mobile_profiles_v1';
  static const _kActiveId = 'th_mobile_active_v1';

  final SharedPreferences? _prefs;
  final DeviceClient client = DeviceClient();
  final WordOfflineStore wordOffline;

  List<DeviceProfile> _profiles = const [];
  String _activeId = 'lan';

  LinkState linkState = LinkState.connecting;
  DeviceInfo? info;
  DeviceStatus? status;
  DeviceControlState control = const DeviceControlState();
  FocusState focus = const FocusState();
  List<TodoItem> todos = const [];
  WeatherData? weather;
  SiteSummary? siteSummary;
  ScheduleData? schedule;
  int wordSyncTick = 0;
  bool happyPulse = false;

  VoidCallback? _sseUnsub;
  Timer? _sseReconnectTimer;
  Timer? _pollTimer;
  Timer? _focusTickTimer;
  Timer? _happyTimer;
  bool _started = false;
  bool _disposed = false;

  void Function(String msg, BannerLevel level)? onBanner;

  List<DeviceProfile> get profiles => _profiles;
  String get activeId => _activeId;
  DeviceProfile get activeProfile => _profiles.firstWhere(
    (p) => p.id == _activeId,
    orElse: () => _profiles.first,
  );
  bool get online => linkState == LinkState.ok;

  void notify(String msg, {BannerLevel level = BannerLevel.info}) {
    if (level == BannerLevel.success) {
      happyPulse = true;
      _happyTimer?.cancel();
      _happyTimer = Timer(const Duration(milliseconds: 1600), () {
        if (_disposed) return;
        happyPulse = false;
        notifyListeners();
      });
      notifyListeners();
    }
    onBanner?.call(msg, level);
  }

  void start() {
    if (_started) return;
    _started = true;
    unawaited(syncAll());
    _startSse();
    _pollTimer = Timer.periodic(const Duration(seconds: 25), (_) {
      unawaited(pollStatus());
    });
    _focusTickTimer = Timer.periodic(const Duration(seconds: 1), (_) {
      if (focus.state == 'running' && focus.remainingSec > 0) {
        focus = focus.copyWith(remainingSec: focus.remainingSec - 1);
        notifyListeners();
      }
    });
  }

  Future<void> syncAll() async {
    linkState = LinkState.connecting;
    notifyListeners();
    try {
      final dInfo = await client.getInfo();
      final dStatus = await client.getStatus();
      if (_disposed) return;
      info = dInfo;
      status = dStatus;
      linkState = LinkState.ok;
      notifyListeners();

      final results = await Future.wait<Object?>([
        client.getControl().then<Object?>((v) => v, onError: (_) => control),
        client.getFocus().then<Object?>((v) => v, onError: (_) => focus),
        client.getTodos().then<Object?>((v) => v, onError: (_) => todos),
        client.getWeather().then<Object?>((v) => v, onError: (_) => weather),
        client.getSiteSummary().then<Object?>((v) => v, onError: (_) => siteSummary),
        client.getSchedule().then<Object?>((v) => v, onError: (_) => schedule),
      ]);
      if (_disposed) return;
      control = results[0] as DeviceControlState;
      focus = results[1] as FocusState;
      todos = results[2] as List<TodoItem>;
      weather = results[3] as WeatherData?;
      siteSummary = results[4] as SiteSummary?;
      schedule = results[5] as ScheduleData?;
      notifyListeners();
    } on ApiError catch (e) {
      if (_disposed) return;
      linkState = e.kind == ApiErrorKind.auth ? LinkState.auth : LinkState.err;
      notifyListeners();
    } catch (_) {
      if (_disposed) return;
      linkState = LinkState.err;
      notifyListeners();
    }
  }

  Future<void> pollStatus() async {
    try {
      final dStatus = await client.getStatus();
      final dControl = await client.getControl();
      final dFocus = await client.getFocus();
      if (_disposed) return;
      status = dStatus;
      control = dControl;
      focus = dFocus;
      linkState = LinkState.ok;
      notifyListeners();
    } catch (_) {
      // keep existing state on transient poll failure
    }
  }

  Future<void> reloadTodos() async {
    todos = await client.getTodos();
    notifyListeners();
  }

  Future<void> reloadSite() async {
    try {
      siteSummary = await client.getSiteSummary();
      notifyListeners();
    } catch (_) {}
  }

  Future<void> refreshSite() async {
    try {
      await client.refreshSite();
      notify('已调度站点同步', level: BannerLevel.success);
      Timer(const Duration(milliseconds: 2500), () {
        if (!_disposed) unawaited(reloadSite());
      });
    } catch (e) {
      notify(e.toString(), level: BannerLevel.error);
    }
  }

  Future<void> saveSiteUrl(String url) async {
    final trimmed = url.trim();
    if (!RegExp(r'^https?://', caseSensitive: false).hasMatch(trimmed)) {
      notify('站点地址需以 http:// 或 https:// 开头', level: BannerLevel.error);
      return;
    }
    try {
      await client.setSiteConfig(trimmed);
      notify('站点地址已保存，正在同步…', level: BannerLevel.success);
      Timer(const Duration(milliseconds: 2500), () {
        if (!_disposed) unawaited(reloadSite());
      });
    } catch (e) {
      notify(e.toString(), level: BannerLevel.error);
    }
  }

  Future<void> setControl(
    Map<String, dynamic> patch, {
    String? okMessage,
  }) async {
    try {
      control = await client.setControl(patch);
      notifyListeners();
      if (okMessage != null) {
        notify(okMessage, level: BannerLevel.success);
      }
    } catch (e) {
      notify(e.toString(), level: BannerLevel.error);
    }
  }

  Future<void> runFocus(
    Future<FocusState> Function() action, {
    String? okMessage,
  }) async {
    try {
      focus = await action();
      notifyListeners();
      if (okMessage != null) {
        notify(okMessage, level: BannerLevel.success);
      }
    } catch (e) {
      notify(e.toString(), level: BannerLevel.error);
    }
  }

  void updateWeather(WeatherData next) {
    weather = next;
    notifyListeners();
  }

  void updateSchedule(ScheduleData? next) {
    schedule = next;
    notifyListeners();
  }

  void selectProfile(String id) {
    if (_activeId == id) return;
    _activeId = id;
    _prefs?.setString(_kActiveId, id);
    client.configure(activeProfile.baseUrl, activeProfile.token);
    notifyListeners();
    _restartSse();
    unawaited(syncAll());
  }

  void saveProfiles(List<DeviceProfile> next, {String? selectId}) {
    _profiles = next.isEmpty ? _defaultProfiles() : next;
    if (selectId != null && _profiles.any((p) => p.id == selectId)) {
      _activeId = selectId;
    } else if (!_profiles.any((p) => p.id == _activeId)) {
      _activeId = _profiles.first.id;
    }
    _prefs?.setString(
      _kProfiles,
      jsonEncode(_profiles.map((p) => p.toJson()).toList()),
    );
    _prefs?.setString(_kActiveId, _activeId);
    client.configure(activeProfile.baseUrl, activeProfile.token);
    notifyListeners();
    _restartSse();
    unawaited(syncAll());
  }

  void _startSse() {
    _sseUnsub?.call();
    _sseReconnectTimer?.cancel();
    _sseUnsub = client.subscribeEvents(
      onOpen: () {
        if (_disposed) return;
        linkState = LinkState.ok;
        notifyListeners();
      },
      onEvent: (name, data) {
        if (_disposed) return;
        _handleSseEvent(name, data);
      },
      onClose: () {
        if (_disposed) return;
        _sseReconnectTimer?.cancel();
        _sseReconnectTimer = Timer(const Duration(seconds: 5), () {
          if (!_disposed) _startSse();
        });
      },
    );
  }

  void _restartSse() {
    _sseUnsub?.call();
    _sseReconnectTimer?.cancel();
    _startSse();
  }

  void _handleSseEvent(String name, String data) {
    if (name == 'todo' || name == 'todos') {
      unawaited(reloadTodos());
      return;
    }
    if (name == 'words' || name == 'word') {
      wordSyncTick++;
      notifyListeners();
      return;
    }
    if (name == 'site') {
      unawaited(reloadSite());
      return;
    }
    if (name == 'schedule') {
      unawaited(
        client
            .getSchedule()
            .then((s) {
              if (_disposed) return;
              schedule = s;
              notifyListeners();
            })
            .catchError((_) {}),
      );
      return;
    }
    if (name == 'weather') {
      unawaited(
        client
            .getWeather()
            .then((w) {
              if (_disposed) return;
              weather = w;
              notifyListeners();
            })
            .catchError((_) {}),
      );
      return;
    }
    if (name == 'control') {
      try {
        final parsed = jsonDecode(data);
        if (parsed is Map<String, dynamic>) {
          control = DeviceControlState.fromJson(parsed);
          notifyListeners();
        }
      } catch (_) {}
      return;
    }
    if (name == 'focus') {
      try {
        final parsed = jsonDecode(data);
        if (parsed is Map<String, dynamic>) {
          focus = FocusState.fromJson(parsed);
          notifyListeners();
        }
      } catch (_) {}
      return;
    }
  }

  void _loadProfiles() {
    final raw = _prefs?.getString(_kProfiles);
    if (raw != null && raw.isNotEmpty) {
      try {
        final decoded = jsonDecode(raw);
        if (decoded is List && decoded.isNotEmpty) {
          _profiles = decoded
              .whereType<Map<String, dynamic>>()
              .map(DeviceProfile.fromJson)
              .toList();
        }
      } catch (_) {}
    }
    if (_profiles.isEmpty) {
      _profiles = _defaultProfiles();
    }
    final savedActive = _prefs?.getString(_kActiveId);
    if (savedActive != null && _profiles.any((p) => p.id == savedActive)) {
      _activeId = savedActive;
    } else {
      _activeId = _profiles.first.id;
    }
  }

  static List<DeviceProfile> _defaultProfiles() => const [
    DeviceProfile(
      id: 'lan',
      name: '局域网直连 (todohelper.local)',
      baseUrl: 'http://todohelper.local',
    ),
    DeviceProfile(
      id: 'cloud',
      name: '云端中转 (远程访问)',
      baseUrl: 'https://relay.example.com',
    ),
  ];

  @override
  void dispose() {
    _disposed = true;
    _sseUnsub?.call();
    _sseReconnectTimer?.cancel();
    _pollTimer?.cancel();
    _focusTickTimer?.cancel();
    _happyTimer?.cancel();
    super.dispose();
  }
}
