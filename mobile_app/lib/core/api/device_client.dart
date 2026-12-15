import 'dart:async';
import 'dart:convert';
import 'dart:io';

import '../models/device_models.dart';

enum ApiErrorKind { auth, offline, timeout, http, parse }

class ApiError implements Exception {
  const ApiError(this.message, this.kind, [this.status = 0]);

  final String message;
  final ApiErrorKind kind;
  final int status;

  @override
  String toString() => message;
}

String normalizeBaseUrl(String raw) {
  final trimmed = raw.trim().replaceAll(RegExp(r'/+$'), '');
  if (trimmed.isEmpty) return 'http://todohelper.local';
  if (RegExp(r'^https?://', caseSensitive: false).hasMatch(trimmed)) {
    return trimmed;
  }
  final isLan =
      RegExp(
        r'^(localhost|127\.|10\.|192\.168\.|172\.(1[6-9]|2\d|3[01])\.)',
        caseSensitive: false,
      ).hasMatch(trimmed) ||
      trimmed.endsWith('.local');
  return isLan ? 'http://$trimmed' : 'https://$trimmed';
}

/// ESP32-S31 LAN REST + SSE Client.
///
/// Strictly respects the ESP32 httpd 5-socket budget by serializing all normal
/// API requests on a single FIFO queue, while slow AI/TTS calls run on a
/// separate queue so remote taps never stall.
class DeviceClient {
  String _baseUrl = 'http://todohelper.local';
  String _token = '';
  Future<void> _fastQueue = Future<void>.value();
  Future<void> _slowQueue = Future<void>.value();

  String get baseUrl => _baseUrl;
  String get token => _token;

  void configure(String baseUrl, String token) {
    _baseUrl = normalizeBaseUrl(baseUrl);
    _token = token.trim();
  }

  Future<T> _enqueue<T>(bool slow, Future<T> Function() fn) {
    final completer = Completer<T>();
    Future<void> run() async {
      try {
        completer.complete(await fn());
      } catch (e, st) {
        completer.completeError(e, st);
      }
    }

    if (slow) {
      _slowQueue = _slowQueue.then((_) => run(), onError: (_) => run());
    } else {
      _fastQueue = _fastQueue.then((_) => run(), onError: (_) => run());
    }
    return completer.future;
  }

  Future<dynamic> request(
    String path, {
    String method = 'GET',
    Object? body,
    Duration timeout = const Duration(seconds: 9),
    bool slow = false,
  }) {
    return _enqueue(slow, () async {
      final client = HttpClient()..connectionTimeout = timeout;
      try {
        final uri = Uri.parse('$_baseUrl$path');
        final req = await client.openUrl(method, uri).timeout(timeout);
        req.headers.set(HttpHeaders.acceptHeader, 'application/json');
        req.headers.set(HttpHeaders.cacheControlHeader, 'no-store');
        if (_token.isNotEmpty) {
          req.headers.set('X-Auth-Token', _token);
        }
        if (body != null) {
          req.headers.contentType = ContentType.json;
          final bytes = utf8.encode(jsonEncode(body));
          req.contentLength = bytes.length;
          req.add(bytes);
        }

        final res = await req.close().timeout(timeout);
        final text = await res.transform(utf8.decoder).join().timeout(timeout);
        Map<String, dynamic>? envelope;
        if (text.isNotEmpty) {
          try {
            final decoded = jsonDecode(text);
            if (decoded is Map<String, dynamic>) {
              envelope = decoded;
            }
          } catch (_) {
            envelope = null;
          }
        }

        if (res.statusCode == 401) {
          throw const ApiError('需要身份令牌（X-Auth-Token）', ApiErrorKind.auth, 401);
        }
        if (res.statusCode < 200 || res.statusCode >= 300) {
          throw ApiError(
            (envelope?['msg'] ?? 'HTTP ${res.statusCode}').toString(),
            ApiErrorKind.http,
            res.statusCode,
          );
        }
        if (envelope == null) {
          throw ApiError('设备返回的 JSON 格式无效', ApiErrorKind.parse, res.statusCode);
        }
        final code = envelope['code'];
        if (code is num && code != 0) {
          throw ApiError(
            (envelope['msg'] ?? '错误码 $code').toString(),
            ApiErrorKind.http,
            res.statusCode,
          );
        }
        return envelope.containsKey('data') ? envelope['data'] : envelope;
      } on ApiError {
        rethrow;
      } on TimeoutException {
        throw const ApiError('设备响应超时', ApiErrorKind.timeout);
      } on SocketException {
        throw const ApiError(
          '无法连接设备，请检查 WiFi 局域网与设备地址',
          ApiErrorKind.offline,
        );
      } on HttpException catch (e) {
        throw ApiError('网络异常：${e.message}', ApiErrorKind.offline);
      } finally {
        client.close(force: true);
      }
    });
  }

  // ---- Device & Remote Control ----
  Future<DeviceInfo> getInfo() async {
    final data = await request('/api/v1/device/info');
    return DeviceInfo.fromJson(_asMap(data));
  }

  Future<DeviceStatus> getStatus() async {
    final data = await request('/api/v1/device/status');
    return DeviceStatus.fromJson(_asMap(data));
  }

  Future<DeviceControlState> getControl() async {
    final data = await request('/api/v1/device/control');
    return DeviceControlState.fromJson(_asMap(data));
  }

  Future<DeviceControlState> setControl(Map<String, dynamic> patch) async {
    final data = await request(
      '/api/v1/device/control',
      method: 'POST',
      body: patch,
    );
    return DeviceControlState.fromJson(_asMap(data));
  }

  Future<void> reboot() async {
    await request('/api/v1/device/reboot', method: 'POST', body: const {});
  }

  // ---- Focus / Pomodoro ----
  Future<FocusState> getFocus() async {
    final data = await request('/api/v1/focus');
    return FocusState.fromJson(_asMap(data));
  }

  Future<FocusState> startFocus({
    int? minutes,
    String? phase,
    int? todoId,
    String? label,
  }) async {
    final data = await request(
      '/api/v1/focus/start',
      method: 'POST',
      body: {
        'minutes': ?minutes,
        'phase': ?phase,
        'todo_id': ?todoId,
        'label': ?label,
      },
    );
    return FocusState.fromJson(_asMap(data));
  }

  Future<FocusState> pauseFocus() async {
    final data = await request(
      '/api/v1/focus/pause',
      method: 'POST',
      body: const {},
    );
    return FocusState.fromJson(_asMap(data));
  }

  Future<FocusState> stopFocus() async {
    final data = await request(
      '/api/v1/focus/stop',
      method: 'POST',
      body: const {},
    );
    return FocusState.fromJson(_asMap(data));
  }

  Future<FocusState> skipFocus() async {
    final data = await request(
      '/api/v1/focus/skip',
      method: 'POST',
      body: const {},
    );
    return FocusState.fromJson(_asMap(data));
  }

  // ---- Weather & Calendar ----
  Future<WeatherData> getWeather() async {
    final data = await request('/api/v1/weather');
    return WeatherData.fromJson(_asMap(data));
  }

  Future<WeatherData> refreshWeather() async {
    final data = await request(
      '/api/v1/weather/refresh',
      method: 'POST',
      body: const {},
      timeout: const Duration(seconds: 18),
    );
    return WeatherData.fromJson(_asMap(data));
  }

  Future<WeatherData> locateWeather() async {
    final data = await request(
      '/api/v1/weather/locate',
      method: 'POST',
      body: const {},
      timeout: const Duration(seconds: 18),
    );
    return WeatherData.fromJson(_asMap(data));
  }

  Future<void> syncCalendar() async {
    await request('/api/v1/calendar/sync', method: 'POST', body: const {});
  }

  // ---- Todos ----
  Future<List<TodoItem>> getTodos() async {
    final data = _asMap(await request('/api/v1/todos'));
    final items = data['items'];
    if (items is! List) return const [];
    return items
        .whereType<Map<String, dynamic>>()
        .map(TodoItem.fromJson)
        .toList();
  }

  Future<TodoItem> addTodo({
    required String title,
    String desc = '',
    int dueTs = 0,
    int priority = 0,
    String repeat = 'none',
  }) async {
    final data = await request(
      '/api/v1/todos',
      method: 'POST',
      body: {
        'title': title,
        'desc': desc,
        'due_ts': dueTs,
        'priority': priority,
        'repeat': repeat,
      },
    );
    return TodoItem.fromJson(_asMap(data));
  }

  Future<TodoItem> updateTodo(TodoItem item) async {
    final data = await request(
      '/api/v1/todos/${item.id}',
      method: 'PUT',
      body: {
        'title': item.title,
        'desc': item.desc,
        'due_ts': item.dueTs,
        'done': item.done,
        'priority': item.priority,
        'repeat': item.repeat,
      },
    );
    return TodoItem.fromJson(_asMap(data));
  }

  Future<TodoItem> toggleTodo(int id, bool done) async {
    final data = await request(
      '/api/v1/todos/$id/done',
      method: 'PATCH',
      body: {'done': done},
    );
    return TodoItem.fromJson(_asMap(data));
  }

  Future<void> deleteTodo(int id) async {
    await request('/api/v1/todos/$id', method: 'DELETE');
  }

  // ---- Words & Spaced Repetition ----
  Future<WordStats> getWordStats() async {
    final data = await request('/api/v1/words/stats');
    return WordStats.fromJson(_asMap(data));
  }

  Future<({List<WordItem> items, String book, String bookTitle, WordStats? stats})>
  getTodayWords({int limit = 80}) async {
    final data = _asMap(
      await request(
        '/api/v1/words/today?limit=$limit',
        timeout: const Duration(seconds: 12),
      ),
    );
    final raw = data['items'];
    final items = raw is List
        ? raw.whereType<Map<String, dynamic>>().map(WordItem.fromJson).toList()
        : const <WordItem>[];
    return (
      items: items,
      book: (data['book'] ?? 'cet6').toString(),
      bookTitle: (data['book_title'] ?? data['book'] ?? '词书').toString(),
      stats: data['stats'] is Map<String, dynamic>
          ? WordStats.fromJson(data['stats'] as Map<String, dynamic>)
          : null,
    );
  }

  Future<List<WordBookInfo>> getWordBooks() async {
    final data = _asMap(
      await request('/api/v1/words/books', timeout: const Duration(seconds: 12)),
    );
    final raw = data['items'];
    if (raw is! List) return const [];
    return raw
        .whereType<Map<String, dynamic>>()
        .map(WordBookInfo.fromJson)
        .toList();
  }

  Future<void> selectWordBook(String book) async {
    await request(
      '/api/v1/words/books/select',
      method: 'POST',
      body: {'book': book},
    );
  }

  Future<void> deleteWordBook(String book) async {
    await request(
      '/api/v1/words/books/${Uri.encodeComponent(book)}',
      method: 'DELETE',
    );
  }

  Future<({List<WordItem> items, int total})> browseWordBook(
    String book, {
    int offset = 0,
    int limit = 40,
    String query = '',
  }) async {
    final q = query.isNotEmpty ? '&q=${Uri.encodeComponent(query)}' : '';
    final data = _asMap(
      await request(
        '/api/v1/words/books/${Uri.encodeComponent(book)}/items?offset=$offset&limit=$limit$q',
        timeout: const Duration(seconds: 12),
      ),
    );
    final raw = data['items'];
    final items = raw is List
        ? raw.whereType<Map<String, dynamic>>().map(WordItem.fromJson).toList()
        : const <WordItem>[];
    final total = data['total'] is num ? (data['total'] as num).toInt() : items.length;
    return (items: items, total: total);
  }

  Future<({int applied, int todayReviewed, int streakDays})> reviewWord(
    String spelling,
    String result, {
    int? at,
  }) async {
    final data = _asMap(
      await request(
        '/api/v1/words/review',
        method: 'POST',
        body: {
          'spelling': spelling,
          'result': result,
          'at': ?at,
        },
      ),
    );
    return (
      applied: (data['applied'] as num?)?.toInt() ?? 1,
      todayReviewed: (data['today_reviewed'] as num?)?.toInt() ?? 0,
      streakDays: (data['streak_days'] as num?)?.toInt() ?? 0,
    );
  }

  Future<int> syncWordReviews(List<Map<String, dynamic>> items) async {
    final data = _asMap(
      await request(
        '/api/v1/words/review',
        method: 'POST',
        body: {'items': items},
        timeout: const Duration(seconds: 15),
      ),
    );
    return (data['applied'] as num?)?.toInt() ?? items.length;
  }

  Future<void> updateWordConfig(Map<String, dynamic> cfg) async {
    await request('/api/v1/words/config', method: 'POST', body: cfg);
  }

  Future<void> upsertNotebookWord(WordItem item) async {
    await request('/api/v1/words/notebook', method: 'POST', body: item.toJson());
  }

  Future<void> removeNotebookWord(String spelling) async {
    await request(
      '/api/v1/words/notebook/${Uri.encodeComponent(spelling)}',
      method: 'DELETE',
    );
  }

  Future<void> pushWordToDesktop(WordItem item, {bool speak = false}) async {
    await request(
      '/api/v1/words/push',
      method: 'POST',
      body: {...item.toJson(), 'speak': speak},
    );
  }

  // ---- AI & Voice ----
  Future<List<AiMessage>> getAiHistory() async {
    final data = _asMap(await request('/api/v1/ai/history'));
    final raw = data['items'] ?? data['messages'];
    if (raw is! List) return const [];
    return raw
        .whereType<Map<String, dynamic>>()
        .map(AiMessage.fromJson)
        .toList();
  }

  Future<void> clearAiHistory() async {
    await request('/api/v1/ai/history', method: 'DELETE');
  }

  Future<String> sendAiChat(String message) async {
    final data = _asMap(
      await request(
        '/api/v1/ai/chat',
        method: 'POST',
        body: {'message': message},
        timeout: const Duration(seconds: 60),
        slow: true,
      ),
    );
    return (data['reply'] ?? data['text'] ?? '（无回复内容）').toString();
  }

  Future<void> speakVoice({
    required String text,
    String tone = 'calm',
    String lang = 'zh',
    String split = 'cut5',
  }) async {
    await request(
      '/api/v1/voice/speak',
      method: 'POST',
      body: {'text': text, 'tone': tone, 'lang': lang, 'split': split},
      timeout: const Duration(seconds: 30),
      slow: true,
    );
  }

  // ---- WiFi ----
  Future<void> startWifiScan() async {
    await request('/api/v1/wifi/scan', method: 'POST', body: const {});
  }

  Future<List<WifiAp>> getWifiScan() async {
    final data = _asMap(await request('/api/v1/wifi/scan'));
    final raw = data['items'];
    if (raw is! List) return const [];
    return raw.whereType<Map<String, dynamic>>().map(WifiAp.fromJson).toList();
  }

  Future<void> connectWifi(String ssid, String password) async {
    await request(
      '/api/v1/wifi/connect',
      method: 'POST',
      body: {'ssid': ssid, 'password': password},
    );
  }

  // ---- Personal Site ----
  Future<SiteSummary> getSiteSummary() async {
    final data = await request('/api/v1/site/summary');
    return SiteSummary.fromJson(_asMap(data));
  }

  Future<void> refreshSite() async {
    await request('/api/v1/site/refresh', method: 'POST', body: const {});
  }

  Future<void> setSiteConfig(String siteUrl) async {
    await request(
      '/api/v1/site/config',
      method: 'PUT',
      body: {'site_url': siteUrl},
    );
  }

  // ---- Schedule ----
  Future<ScheduleData> getSchedule() async {
    final data = await request('/api/v1/schedule');
    return ScheduleData.fromJson(_asMap(data));
  }

  Future<ScheduleData> saveSchedule(ScheduleData data) async {
    final res = await request(
      '/api/v1/schedule',
      method: 'PUT',
      body: data.toJson(),
    );
    return ScheduleData.fromJson(_asMap(res));
  }

  Future<void> clearSchedule() async {
    await request('/api/v1/schedule', method: 'DELETE');
  }

  // ---- SSE Event Stream ----
  VoidCallback subscribeEvents({
    VoidCallback? onOpen,
    void Function(String name, String data)? onEvent,
    VoidCallback? onClose,
  }) {
    var stopped = false;
    final client = HttpClient()..connectionTimeout = const Duration(seconds: 10);

    Future<void> run() async {
      try {
        final uri = Uri.parse('$_baseUrl/api/v1/events');
        final req = await client.getUrl(uri);
        req.headers.set(HttpHeaders.acceptHeader, 'text/event-stream');
        req.headers.set(HttpHeaders.cacheControlHeader, 'no-store');
        if (_token.isNotEmpty) {
          req.headers.set('X-Auth-Token', _token);
        }
        final res = await req.close();
        if (res.statusCode < 200 || res.statusCode >= 300) {
          if (!stopped) onClose?.call();
          return;
        }
        if (!stopped) onOpen?.call();

        final buffer = StringBuffer();
        await for (final chunk in res.transform(utf8.decoder)) {
          if (stopped) break;
          buffer.write(chunk);
          var text = buffer.toString();
          var idx = text.indexOf('\n\n');
          while (idx >= 0) {
            final frame = text.substring(0, idx);
            text = text.substring(idx + 2);
            var eventName = '';
            final dataLines = <String>[];
            for (final rawLine in frame.split('\n')) {
              final line = rawLine.replaceFirst(RegExp(r'\r$'), '');
              if (line.isEmpty || line.startsWith(':')) continue;
              final colon = line.indexOf(':');
              final field = colon < 0 ? line : line.substring(0, colon);
              final val = colon < 0
                  ? ''
                  : line.substring(colon + 1).replaceFirst(RegExp(r'^ '), '');
              if (field == 'event') {
                eventName = val;
              } else if (field == 'data') {
                dataLines.add(val);
              }
            }
            if (eventName.isNotEmpty && !stopped) {
              onEvent?.call(eventName, dataLines.join('\n'));
            }
            idx = text.indexOf('\n\n');
          }
          buffer.clear();
          if (text.length <= 32768) {
            buffer.write(text);
          }
        }
      } catch (_) {
        // disconnected or aborted
      } finally {
        client.close(force: true);
        if (!stopped) onClose?.call();
      }
    }

    unawaited(run());
    return () {
      stopped = true;
      client.close(force: true);
    };
  }
}

typedef VoidCallback = void Function();

Map<String, dynamic> _asMap(dynamic data) =>
    data is Map<String, dynamic> ? data : const <String, dynamic>{};
