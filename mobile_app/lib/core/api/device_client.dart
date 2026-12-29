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
  HttpClient? _httpClient;

  String get baseUrl => _baseUrl;
  String get token => _token;

  HttpClient _ensureClient() {
    return _httpClient ??= (HttpClient()
      ..connectionTimeout = const Duration(seconds: 10)
      ..idleTimeout = const Duration(seconds: 25)
      ..maxConnectionsPerHost = 2);
  }

  void configure(String baseUrl, String token) {
    final nextUrl = normalizeBaseUrl(baseUrl);
    if (nextUrl != _baseUrl) {
      _httpClient?.close(force: true);
      _httpClient = null;
    }
    _baseUrl = nextUrl;
    _token = token.trim();
  }

  void dispose() {
    _httpClient?.close(force: true);
    _httpClient = null;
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
      final client = _ensureClient();
      try {
        final uri = Uri.parse('$_baseUrl$path');
        final req = await client.openUrl(method, uri).timeout(timeout);
        req.headers.set(HttpHeaders.acceptHeader, 'application/json');
        req.headers.set(HttpHeaders.cacheControlHeader, 'no-store');
        req.headers.set(HttpHeaders.connectionHeader, 'keep-alive');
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

  Future<void> setAuthToken(String token) async {
    await request(
      '/api/v1/device/auth',
      method: 'POST',
      body: {'token': token},
    );
  }

  Future<Map<String, dynamic>> getRelayStatus() async {
    return _asMap(await request('/api/v1/relay/status'));
  }

  Future<Map<String, dynamic>> setRelayConfig({
    String? url,
    String? deviceKey,
  }) async {
    return _asMap(
      await request(
        '/api/v1/relay/config',
        method: 'POST',
        body: {
          'url': ?url,
          'device_key': ?deviceKey,
        },
      ),
    );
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

  Future<void> ackTodos(List<int> ids) async {
    if (ids.isEmpty) return;
    await request(
      '/api/v1/todos/ack',
      method: 'POST',
      body: {'ids': ids},
    );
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

  Future<List<Map<String, dynamic>>> getWordHistory({int limit = 50}) async {
    final data = _asMap(
      await request('/api/v1/words/history?limit=$limit'),
    );
    final raw = data['items'];
    if (raw is! List) return const [];
    return raw.whereType<Map<String, dynamic>>().toList();
  }

  // ---- AI & Voice ----
  Future<Map<String, dynamic>> getAiConfig() async {
    return _asMap(await request('/api/v1/ai/config'));
  }

  Future<Map<String, dynamic>> setAiConfig(Map<String, dynamic> body) async {
    return _asMap(
      await request('/api/v1/ai/config', method: 'POST', body: body),
    );
  }

  Future<Map<String, dynamic>> getVoiceStatus() async {
    return _asMap(await request('/api/v1/voice/status'));
  }

  Future<Map<String, dynamic>> setVoiceConfig(Map<String, dynamic> body) async {
    return _asMap(
      await request('/api/v1/voice/config', method: 'POST', body: body),
    );
  }

  Future<void> abortAi() async {
    await request('/api/v1/ai/abort', method: 'POST', body: const {});
  }

  Future<String> streamAiChat(
    String message, {
    required void Function(String chunk) onChunk,
  }) {
    return _enqueue(true, () async {
      final client = HttpClient()..connectionTimeout = const Duration(seconds: 12);
      final acc = StringBuffer();
      try {
        final uri = Uri.parse('$_baseUrl/api/v1/ai/chat/stream');
        final req = await client
            .postUrl(uri)
            .timeout(const Duration(seconds: 12));
        req.headers.set(HttpHeaders.acceptHeader, 'text/event-stream');
        req.headers.set(HttpHeaders.cacheControlHeader, 'no-store');
        req.headers.contentType = ContentType.json;
        if (_token.isNotEmpty) {
          req.headers.set('X-Auth-Token', _token);
        }
        final bytes = utf8.encode(jsonEncode({'text': message}));
        req.contentLength = bytes.length;
        req.add(bytes);

        final res = await req.close().timeout(const Duration(seconds: 60));
        if (res.statusCode == 401) {
          throw const ApiError('需要身份令牌（X-Auth-Token）', ApiErrorKind.auth, 401);
        }
        if (res.statusCode == 404 || res.statusCode == 405 || res.statusCode == 501) {
          throw ApiError('流式接口不可用', ApiErrorKind.http, res.statusCode);
        }
        if (res.statusCode < 200 || res.statusCode >= 300) {
          throw ApiError('HTTP ${res.statusCode}', ApiErrorKind.http, res.statusCode);
        }

        final buf = StringBuffer();
        String? streamErr;
        await for (final part in res.transform(utf8.decoder)) {
          buf.write(part);
          var text = buf.toString();
          var idx = text.indexOf('\n\n');
          while (idx >= 0) {
            final frame = text.substring(0, idx);
            text = text.substring(idx + 2);
            var ev = 'message';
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
                ev = val;
              } else if (field == 'data') {
                dataLines.add(val);
              }
            }
            final payload = dataLines.join('\n');
            if (ev == 'chunk' || ev == 'delta' || ev == 'message') {
              String piece = payload;
              try {
                final decoded = jsonDecode(payload);
                if (decoded is Map<String, dynamic>) {
                  piece = (decoded['text'] ??
                          decoded['chunk'] ??
                          decoded['delta'] ??
                          decoded['reply'] ??
                          '')
                      .toString();
                } else if (decoded is String) {
                  piece = decoded;
                }
              } catch (_) {}
              if (piece.isNotEmpty) {
                acc.write(piece);
                onChunk(piece);
              }
            } else if (ev == 'error') {
              streamErr = payload;
              try {
                final decoded = jsonDecode(payload);
                if (decoded is Map<String, dynamic> && decoded['msg'] != null) {
                  streamErr = decoded['msg'].toString();
                }
              } catch (_) {}
            } else if (ev == 'done') {
              try {
                final decoded = jsonDecode(payload);
                if (decoded is Map<String, dynamic> &&
                    acc.isEmpty &&
                    decoded['reply'] != null) {
                  final r = decoded['reply'].toString();
                  acc.write(r);
                  onChunk(r);
                }
              } catch (_) {}
            }
            idx = text.indexOf('\n\n');
          }
          buf.clear();
          buf.write(text);
        }
        if (streamErr != null && acc.isEmpty) {
          throw ApiError(streamErr, ApiErrorKind.http);
        }
        return acc.isNotEmpty ? acc.toString() : '（无回复内容）';
      } finally {
        client.close(force: true);
      }
    });
  }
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
        body: {'text': message},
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
      body: {
        'text': text,
        'tone': tone,
        'text_lang': lang,
        'split_method': split,
      },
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

  Future<Map<String, dynamic>> getWifiStatus() async {
    return _asMap(await request('/api/v1/wifi/status'));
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
    Timer? watchdog;

    void resetWatchdog() {
      watchdog?.cancel();
      if (stopped) return;
      // Firmware sends ": keepalive\n\n" every 15s; 35s silence means stale socket.
      watchdog = Timer(const Duration(seconds: 35), () {
        if (!stopped) {
          client.close(force: true);
        }
      });
    }

    Future<void> run() async {
      try {
        final uri = Uri.parse('$_baseUrl/api/v1/events');
        final req = await client.getUrl(uri).timeout(const Duration(seconds: 10));
        req.headers.set(HttpHeaders.acceptHeader, 'text/event-stream');
        req.headers.set(HttpHeaders.cacheControlHeader, 'no-store');
        if (_token.isNotEmpty) {
          req.headers.set('X-Auth-Token', _token);
        }
        final res = await req.close().timeout(const Duration(seconds: 10));
        if (res.statusCode < 200 || res.statusCode >= 300) {
          if (!stopped) onClose?.call();
          return;
        }
        resetWatchdog();
        if (!stopped) onOpen?.call();

        final buffer = StringBuffer();
        await for (final chunk in res.transform(utf8.decoder)) {
          if (stopped) break;
          resetWatchdog();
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
        watchdog?.cancel();
        client.close(force: true);
        if (!stopped) onClose?.call();
      }
    }

    unawaited(run());
    return () {
      stopped = true;
      watchdog?.cancel();
      client.close(force: true);
    };
  }
}

typedef VoidCallback = void Function();

Map<String, dynamic> _asMap(dynamic data) =>
    data is Map<String, dynamic> ? data : const <String, dynamic>{};
