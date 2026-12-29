import 'package:flutter/foundation.dart';

@immutable
class DeviceProfile {
  const DeviceProfile({
    required this.id,
    required this.name,
    required this.baseUrl,
    this.token = '',
  });

  final String id;
  final String name;
  final String baseUrl;
  final String token;

  DeviceProfile copyWith({
    String? id,
    String? name,
    String? baseUrl,
    String? token,
  }) => DeviceProfile(
    id: id ?? this.id,
    name: name ?? this.name,
    baseUrl: baseUrl ?? this.baseUrl,
    token: token ?? this.token,
  );

  Map<String, dynamic> toJson() => {
    'id': id,
    'name': name,
    'baseUrl': baseUrl,
    'token': token,
  };

  factory DeviceProfile.fromJson(Map<String, dynamic> json) => DeviceProfile(
    id: (json['id'] ?? '').toString(),
    name: (json['name'] ?? 'ToDoHelper').toString(),
    baseUrl: (json['baseUrl'] ?? 'http://todohelper.local').toString(),
    token: (json['token'] ?? '').toString(),
  );
}

@immutable
class DeviceInfo {
  const DeviceInfo({
    this.model = '',
    this.cores = 2,
    this.appName = 'ToDoHelper',
    this.version = '',
    this.idf = '',
    this.mac = '',
    this.ip = '',
    this.hostname = '',
    this.wifiState = '',
    this.sdAvailable = false,
    this.storageAvailable = false,
    this.storageRoot = '',
    this.storageFreeBytes = 0,
    this.authEnabled = false,
  });

  final String model;
  final int cores;
  final String appName;
  final String version;
  final String idf;
  final String mac;
  final String ip;
  final String hostname;
  final String wifiState;
  final bool sdAvailable;
  final bool storageAvailable;
  final String storageRoot;
  final int storageFreeBytes;
  final bool authEnabled;

  factory DeviceInfo.fromJson(Map<String, dynamic> json) => DeviceInfo(
    model: (json['model'] ?? '').toString(),
    cores: _asInt(json['cores'], 2),
    appName: (json['app_name'] ?? 'ToDoHelper').toString(),
    version: (json['version'] ?? '').toString(),
    idf: (json['idf'] ?? '').toString(),
    mac: (json['mac'] ?? '').toString(),
    ip: (json['ip'] ?? '').toString(),
    hostname: (json['hostname'] ?? '').toString(),
    wifiState: (json['wifi_state'] ?? '').toString(),
    sdAvailable: json['sd_available'] == true,
    storageAvailable: json['storage_available'] == true,
    storageRoot: (json['storage_root'] ?? '').toString(),
    storageFreeBytes: _asInt(json['storage_free_bytes']),
    authEnabled: json['auth_enabled'] == true,
  );
}

@immutable
class DeviceStatus {
  const DeviceStatus({
    this.uptimeS = 0,
    this.freeHeap = 0,
    this.minFreeHeap = 0,
    this.freePsram = 0,
    this.internalFreeHeap = 0,
    this.internalLargestBlock = 0,
    this.routes = 0,
    this.sseClients = 0,
    this.wifiRssi = 0,
    this.wifiConnected = false,
    this.timeSynced = false,
    this.serverTs = 0,
    this.url = '',
    this.urlIp = '',
    this.ip = '',
    this.staticIp = '',
  });

  final int uptimeS;
  final int freeHeap;
  final int minFreeHeap;
  final int freePsram;
  final int internalFreeHeap;
  final int internalLargestBlock;
  final int routes;
  final int sseClients;
  final int wifiRssi;
  final bool wifiConnected;
  final bool timeSynced;
  final int serverTs;
  final String url;
  final String urlIp;
  final String ip;
  final String staticIp;

  factory DeviceStatus.fromJson(Map<String, dynamic> json) => DeviceStatus(
    uptimeS: _asInt(json['uptime_s']),
    freeHeap: _asInt(json['free_heap']),
    minFreeHeap: _asInt(json['min_free_heap']),
    freePsram: _asInt(json['free_psram']),
    internalFreeHeap: _asInt(json['internal_free_heap']),
    internalLargestBlock: _asInt(json['internal_largest_block']),
    routes: _asInt(json['routes']),
    sseClients: _asInt(json['sse_clients']),
    wifiRssi: _asInt(json['wifi_rssi']),
    wifiConnected: json['wifi_connected'] == true,
    timeSynced: json['time_synced'] == true,
    serverTs: _asInt(json['server_ts']),
    url: (json['url'] ?? '').toString(),
    urlIp: (json['url_ip'] ?? '').toString(),
    ip: (json['ip'] ?? '').toString(),
    staticIp: (json['static_ip'] ?? '').toString(),
  );
}

@immutable
class DeviceControlState {
  const DeviceControlState({
    this.page = 'home',
    this.pageId = 1,
    this.brightness = 100,
    this.idle = false,
    this.idleTimeout = 30,
    this.idleBright = 100,
    this.nightEnabled = false,
    this.nightStart = 23,
    this.nightEnd = 7,
    this.nightBright = 20,
    this.nightQuiet = false,
    this.idleStyle = 0,
    this.idleTheme = 0,
    this.idleInfo = 1,
    this.idleTouch = true,
    this.idleMood = 1,
    this.idleVoice = true,
    this.idleHideTime = false,
    this.showTelemetry = false,
    this.clockSeconds = false,
  });

  final String page;
  final int pageId;
  final int brightness;
  final bool idle;
  final int idleTimeout;
  final int idleBright;
  final bool nightEnabled;
  final int nightStart;
  final int nightEnd;
  final int nightBright;
  final bool nightQuiet;
  final int idleStyle;
  final int idleTheme;
  final int idleInfo;
  final bool idleTouch;
  final int idleMood;
  final bool idleVoice;
  final bool idleHideTime;
  final bool showTelemetry;
  final bool clockSeconds;

  DeviceControlState copyWith({
    String? page,
    int? pageId,
    int? brightness,
    bool? idle,
    int? idleTimeout,
    int? idleBright,
    bool? nightEnabled,
    int? nightStart,
    int? nightEnd,
    int? nightBright,
    bool? nightQuiet,
    int? idleStyle,
    int? idleTheme,
    int? idleInfo,
    bool? idleTouch,
    int? idleMood,
    bool? idleVoice,
    bool? idleHideTime,
    bool? showTelemetry,
    bool? clockSeconds,
  }) => DeviceControlState(
    page: page ?? this.page,
    pageId: pageId ?? this.pageId,
    brightness: brightness ?? this.brightness,
    idle: idle ?? this.idle,
    idleTimeout: idleTimeout ?? this.idleTimeout,
    idleBright: idleBright ?? this.idleBright,
    nightEnabled: nightEnabled ?? this.nightEnabled,
    nightStart: nightStart ?? this.nightStart,
    nightEnd: nightEnd ?? this.nightEnd,
    nightBright: nightBright ?? this.nightBright,
    nightQuiet: nightQuiet ?? this.nightQuiet,
    idleStyle: idleStyle ?? this.idleStyle,
    idleTheme: idleTheme ?? this.idleTheme,
    idleInfo: idleInfo ?? this.idleInfo,
    idleTouch: idleTouch ?? this.idleTouch,
    idleMood: idleMood ?? this.idleMood,
    idleVoice: idleVoice ?? this.idleVoice,
    idleHideTime: idleHideTime ?? this.idleHideTime,
    showTelemetry: showTelemetry ?? this.showTelemetry,
    clockSeconds: clockSeconds ?? this.clockSeconds,
  );

  factory DeviceControlState.fromJson(Map<String, dynamic> json) =>
      DeviceControlState(
        page: (json['page'] ?? 'home').toString(),
        pageId: _asInt(json['page_id'], 1),
        brightness: _asInt(json['brightness'], 100).clamp(5, 100),
        idle: json['idle'] == true,
        idleTimeout: _asInt(json['idle_timeout'], 30),
        idleBright: _asInt(json['idle_bright'], 100).clamp(5, 100),
        nightEnabled: json['night_enabled'] == true,
        nightStart: _asInt(json['night_start'], 23).clamp(0, 23),
        nightEnd: _asInt(json['night_end'], 7).clamp(0, 23),
        nightBright: _asInt(json['night_bright'], 20).clamp(5, 100),
        nightQuiet: json['night_quiet'] == true,
        idleStyle: _asInt(json['idle_style']).clamp(0, 3),
        idleTheme: _asInt(json['idle_theme']).clamp(0, 4),
        idleInfo: _asInt(json['idle_info'], 1).clamp(0, 2),
        idleTouch: json['idle_touch'] != false,
        idleMood: _asInt(json['idle_mood'], 1).clamp(0, 2),
        idleVoice: json['idle_voice'] != false,
        idleHideTime: json['idle_hide_time'] == true,
        showTelemetry: json['show_telemetry'] == true,
        clockSeconds: json['clock_seconds'] == true,
      );
}

@immutable
class FocusState {
  const FocusState({
    this.state = 'idle',
    this.phase = 'work',
    this.totalSec = 1500,
    this.remainingSec = 1500,
    this.workMin = 25,
    this.breakMin = 5,
    this.todoId = 0,
    this.label = '专注时光',
    this.todaySessions = 0,
    this.todayMinutes = 0,
    this.totalSessions = 0,
  });

  final String state; // idle | running | paused
  final String phase; // work | break
  final int totalSec;
  final int remainingSec;
  final int workMin;
  final int breakMin;
  final int todoId;
  final String label;
  final int todaySessions;
  final int todayMinutes;
  final int totalSessions;

  FocusState copyWith({
    String? state,
    String? phase,
    int? totalSec,
    int? remainingSec,
    int? workMin,
    int? breakMin,
    int? todoId,
    String? label,
    int? todaySessions,
    int? todayMinutes,
    int? totalSessions,
  }) => FocusState(
    state: state ?? this.state,
    phase: phase ?? this.phase,
    totalSec: totalSec ?? this.totalSec,
    remainingSec: remainingSec ?? this.remainingSec,
    workMin: workMin ?? this.workMin,
    breakMin: breakMin ?? this.breakMin,
    todoId: todoId ?? this.todoId,
    label: label ?? this.label,
    todaySessions: todaySessions ?? this.todaySessions,
    todayMinutes: todayMinutes ?? this.todayMinutes,
    totalSessions: totalSessions ?? this.totalSessions,
  );

  factory FocusState.fromJson(Map<String, dynamic> json) => FocusState(
    state: (json['state'] ?? 'idle').toString(),
    phase: (json['phase'] ?? 'work').toString(),
    totalSec: _asInt(json['total_sec'], 1500),
    remainingSec: _asInt(json['remaining_sec'], 1500),
    workMin: _asInt(json['work_min'], 25),
    breakMin: _asInt(json['break_min'], 5),
    todoId: _asInt(json['todo_id']),
    label: (json['label'] ?? '专注时光').toString(),
    todaySessions: _asInt(json['today_sessions']),
    todayMinutes: _asInt(json['today_minutes']),
    totalSessions: _asInt(json['total_sessions']),
  );
}

@immutable
class TodoItem {
  const TodoItem({
    required this.id,
    required this.title,
    this.desc = '',
    this.dueTs = 0,
    this.done = false,
    this.priority = 0,
    this.repeat = 'none',
    this.updatedAt = 0,
    this.syncState = 'ok',
  });

  final int id;
  final String title;
  final String desc;
  final int dueTs;
  final bool done;
  final int priority; // 0 normal, 1 important, 2 urgent
  final String repeat; // none | daily | weekdays | weekly
  final int updatedAt;
  final String syncState; // none | pending | ok | failed

  TodoItem copyWith({
    int? id,
    String? title,
    String? desc,
    int? dueTs,
    bool? done,
    int? priority,
    String? repeat,
    int? updatedAt,
    String? syncState,
  }) => TodoItem(
    id: id ?? this.id,
    title: title ?? this.title,
    desc: desc ?? this.desc,
    dueTs: dueTs ?? this.dueTs,
    done: done ?? this.done,
    priority: priority ?? this.priority,
    repeat: repeat ?? this.repeat,
    updatedAt: updatedAt ?? this.updatedAt,
    syncState: syncState ?? this.syncState,
  );

  factory TodoItem.fromJson(Map<String, dynamic> json) => TodoItem(
    id: _asInt(json['id']),
    title: (json['title'] ?? '').toString(),
    desc: (json['desc'] ?? '').toString(),
    dueTs: _asInt(json['due_ts']),
    done: json['done'] == true,
    priority: _asInt(json['priority']).clamp(0, 2),
    repeat: (json['repeat'] ?? 'none').toString(),
    updatedAt: _asInt(json['updated_at']),
    syncState: (json['sync_state'] ?? 'ok').toString(),
  );
}

@immutable
class WeatherForecastDay {
  const WeatherForecastDay({
    required this.date,
    required this.tempMin,
    required this.tempMax,
    required this.weatherCode,
    required this.precipProb,
    required this.condition,
  });

  final String date;
  final double tempMin;
  final double tempMax;
  final int weatherCode;
  final int precipProb;
  final String condition;

  factory WeatherForecastDay.fromJson(Map<String, dynamic> json) =>
      WeatherForecastDay(
        date: (json['date'] ?? '').toString(),
        tempMin: _asDouble(json['temp_min']),
        tempMax: _asDouble(json['temp_max']),
        weatherCode: _asInt(json['weather_code']),
        precipProb: _asInt(json['precip_prob']),
        condition: (json['condition'] ?? '').toString(),
      );
}

@immutable
class WeatherData {
  const WeatherData({
    this.valid = false,
    this.city = '',
    this.condition = '',
    this.temp,
    this.feelsLike,
    this.humidity,
    this.advice = '',
    this.forecast = const [],
    this.updateTs = 0,
  });

  final bool valid;
  final String city;
  final String condition;
  final double? temp;
  final double? feelsLike;
  final int? humidity;
  final String advice;
  final List<WeatherForecastDay> forecast;
  final int updateTs;

  factory WeatherData.fromJson(Map<String, dynamic> json) {
    final rawFc = json['forecast'];
    final list = rawFc is List
        ? rawFc
              .whereType<Map<String, dynamic>>()
              .map(WeatherForecastDay.fromJson)
              .toList()
        : const <WeatherForecastDay>[];
    return WeatherData(
      valid: json['valid'] == true,
      city: (json['city'] ?? '').toString(),
      condition: (json['condition'] ?? '').toString(),
      temp: json['temp'] is num ? (json['temp'] as num).toDouble() : null,
      feelsLike: json['feels_like'] is num
          ? (json['feels_like'] as num).toDouble()
          : null,
      humidity: json['humidity'] is num ? (json['humidity'] as num).toInt() : null,
      advice: (json['advice'] ?? '').toString(),
      forecast: list,
      updateTs: _asInt(json['update_ts']),
    );
  }
}

@immutable
class WordItem {
  const WordItem({
    this.id,
    required this.spelling,
    this.phonetic = '',
    this.meaning = '',
    this.example = '',
    this.exampleCn = '',
    this.note = '',
    this.level = 0,
    this.reviewCount = 0,
    this.inNotebook = false,
    this.isRequeue = false,
    this.requeueCount = 0,
  });

  final int? id;
  final String spelling;
  final String phonetic;
  final String meaning;
  final String example;
  final String exampleCn;
  final String note;
  final int level;
  final int reviewCount;
  final bool inNotebook;
  final bool isRequeue;
  final int requeueCount;

  WordItem copyWith({
    bool? inNotebook,
    bool? isRequeue,
    int? requeueCount,
  }) => WordItem(
    id: id,
    spelling: spelling,
    phonetic: phonetic,
    meaning: meaning,
    example: example,
    exampleCn: exampleCn,
    note: note,
    level: level,
    reviewCount: reviewCount,
    inNotebook: inNotebook ?? this.inNotebook,
    isRequeue: isRequeue ?? this.isRequeue,
    requeueCount: requeueCount ?? this.requeueCount,
  );

  Map<String, dynamic> toJson() => {
    if (id != null) 'id': id,
    'spelling': spelling,
    'phonetic': phonetic,
    'meaning': meaning,
    'example': example,
    'example_cn': exampleCn,
    'note': note,
    'level': level,
    'review_count': reviewCount,
    'in_notebook': inNotebook,
  };

  factory WordItem.fromJson(Map<String, dynamic> json) => WordItem(
    id: json['id'] is num ? (json['id'] as num).toInt() : null,
    spelling: (json['spelling'] ?? '').toString(),
    phonetic: (json['phonetic'] ?? '').toString(),
    meaning: (json['meaning'] ?? '').toString(),
    example: (json['example'] ?? '').toString(),
    exampleCn: (json['example_cn'] ?? '').toString(),
    note: (json['note'] ?? '').toString(),
    level: _asInt(json['level']),
    reviewCount: _asInt(json['review_count']),
    inNotebook: json['in_notebook'] == true,
  );
}

@immutable
class WordBookInfo {
  const WordBookInfo({
    required this.name,
    required this.title,
    this.wordCount = 0,
    this.fileSize = 0,
    this.isJsonl = false,
    this.isActive = false,
    this.isNotebook = false,
    this.isBuiltin = false,
  });

  final String name;
  final String title;
  final int wordCount;
  final int fileSize;
  final bool isJsonl;
  final bool isActive;
  final bool isNotebook;
  final bool isBuiltin;

  factory WordBookInfo.fromJson(Map<String, dynamic> json) => WordBookInfo(
    name: (json['name'] ?? '').toString(),
    title: (json['title'] ?? json['name'] ?? '').toString(),
    wordCount: _asInt(json['word_count']),
    fileSize: _asInt(json['file_size']),
    isJsonl: json['is_jsonl'] == true,
    isActive: json['is_active'] == true,
    isNotebook: json['is_notebook'] == true,
    isBuiltin: json['is_builtin'] == true,
  );
}

@immutable
class WordStats {
  const WordStats({
    this.total = 0,
    this.newCount = 0,
    this.due = 0,
    this.learned = 0,
    this.notebookCount = 0,
    this.todayReviewed = 0,
    this.dailyCount = 15,
    this.dailyNew = 15,
    this.dailyReviewMax = 60,
    this.streakDays = 0,
    this.book = '',
    this.bookTitle = '',
  });

  final int total;
  final int newCount;
  final int due;
  final int learned;
  final int notebookCount;
  final int todayReviewed;
  final int dailyCount;
  final int dailyNew;
  final int dailyReviewMax;
  final int streakDays;
  final String book;
  final String bookTitle;

  WordStats copyWith({int? todayReviewed, int? streakDays}) => WordStats(
    total: total,
    newCount: newCount,
    due: due,
    learned: learned,
    notebookCount: notebookCount,
    todayReviewed: todayReviewed ?? this.todayReviewed,
    dailyCount: dailyCount,
    dailyNew: dailyNew,
    dailyReviewMax: dailyReviewMax,
    streakDays: streakDays ?? this.streakDays,
    book: book,
    bookTitle: bookTitle,
  );

  factory WordStats.fromJson(Map<String, dynamic> json) => WordStats(
    total: _asInt(json['total']),
    newCount: _asInt(json['new']),
    due: _asInt(json['due']),
    learned: _asInt(json['learned']),
    notebookCount: _asInt(json['notebook_count']),
    todayReviewed: _asInt(json['today_reviewed']),
    dailyCount: _asInt(json['daily_count'], 15),
    dailyNew: _asInt(json['daily_new'], _asInt(json['daily_count'], 15)),
    dailyReviewMax: _asInt(json['daily_review_max'], 60),
    streakDays: _asInt(json['streak_days']),
    book: (json['book'] ?? '').toString(),
    bookTitle: (json['book_title'] ?? '').toString(),
  );
}

@immutable
class AiMessage {
  const AiMessage({required this.role, required this.content});

  final String role; // user | assistant | system
  final String content;

  factory AiMessage.fromJson(Map<String, dynamic> json) => AiMessage(
    role: (json['role'] ?? 'assistant').toString(),
    content: (json['content'] ?? '').toString(),
  );
}

@immutable
class WifiAp {
  const WifiAp({
    required this.ssid,
    required this.rssi,
    this.channel = 0,
    this.authmode = '',
    this.open = false,
  });

  final String ssid;
  final int rssi;
  final int channel;
  final String authmode;
  final bool open;

  factory WifiAp.fromJson(Map<String, dynamic> json) => WifiAp(
    ssid: (json['ssid'] ?? '').toString(),
    rssi: _asInt(json['rssi'], -80),
    channel: _asInt(json['channel']),
    authmode: (json['authmode'] ?? '').toString(),
    open: json['open'] == true,
  );
}

@immutable
class SiteGithubData {
  const SiteGithubData({
    this.valid = false,
    this.username = '',
    this.from = '',
    this.to = '',
    this.total = 0,
    this.todayCount = 0,
    this.streakCurrent = 0,
    this.streakLongest = 0,
    this.activeDays = 0,
    this.levels = const [],
  });

  final bool valid;
  final String username;
  final String from;
  final String to;
  final int total;
  final int todayCount;
  final int streakCurrent;
  final int streakLongest;
  final int activeDays;
  final List<int> levels;

  factory SiteGithubData.fromJson(Map<String, dynamic> json) {
    final rawLevels = json['levels'];
    final levels = rawLevels is List
        ? rawLevels.map((e) => _asInt(e).clamp(0, 4)).toList()
        : const <int>[];
    return SiteGithubData(
      valid: json['valid'] == true,
      username: (json['username'] ?? '').toString(),
      from: (json['from'] ?? '').toString(),
      to: (json['to'] ?? '').toString(),
      total: _asInt(json['total']),
      todayCount: _asInt(json['today_count']),
      streakCurrent: _asInt(json['streak_current']),
      streakLongest: _asInt(json['streak_longest']),
      activeDays: _asInt(json['active_days']),
      levels: levels,
    );
  }
}

@immutable
class SiteBlogPost {
  const SiteBlogPost({
    required this.slug,
    required this.title,
    this.description = '',
    this.category = '',
    this.date = '',
    this.url = '',
    this.pinned = false,
  });

  final String slug;
  final String title;
  final String description;
  final String category;
  final String date;
  final String url;
  final bool pinned;

  factory SiteBlogPost.fromJson(Map<String, dynamic> json) => SiteBlogPost(
    slug: (json['slug'] ?? '').toString(),
    title: (json['title'] ?? '').toString(),
    description: (json['description'] ?? '').toString(),
    category: (json['category'] ?? '').toString(),
    date: (json['date'] ?? '').toString(),
    url: (json['url'] ?? '').toString(),
    pinned: json['pinned'] == true,
  );
}

@immutable
class SiteBlogData {
  const SiteBlogData({
    this.valid = false,
    this.siteTitle = '',
    this.totalPosts = 0,
    this.fromRssFallback = false,
    this.posts = const [],
  });

  final bool valid;
  final String siteTitle;
  final int totalPosts;
  final bool fromRssFallback;
  final List<SiteBlogPost> posts;

  factory SiteBlogData.fromJson(Map<String, dynamic> json) {
    final raw = json['posts'];
    final posts = raw is List
        ? raw.whereType<Map<String, dynamic>>().map(SiteBlogPost.fromJson).toList()
        : const <SiteBlogPost>[];
    return SiteBlogData(
      valid: json['valid'] == true,
      siteTitle: (json['site_title'] ?? '').toString(),
      totalPosts: _asInt(json['total_posts']),
      fromRssFallback: json['from_rss_fallback'] == true,
      posts: posts,
    );
  }
}

@immutable
class SiteSummary {
  const SiteSummary({
    this.siteUrl = '',
    this.refreshing = false,
    this.version = 0,
    this.updateTs = 0,
    this.github = const SiteGithubData(),
    this.blog = const SiteBlogData(),
  });

  final String siteUrl;
  final bool refreshing;
  final int version;
  final int updateTs;
  final SiteGithubData github;
  final SiteBlogData blog;

  factory SiteSummary.fromJson(Map<String, dynamic> json) => SiteSummary(
    siteUrl: (json['site_url'] ?? '').toString(),
    refreshing: json['refreshing'] == true,
    version: _asInt(json['version']),
    updateTs: _asInt(json['update_ts']),
    github: json['github'] is Map<String, dynamic>
        ? SiteGithubData.fromJson(json['github'] as Map<String, dynamic>)
        : const SiteGithubData(),
    blog: json['blog'] is Map<String, dynamic>
        ? SiteBlogData.fromJson(json['blog'] as Map<String, dynamic>)
        : const SiteBlogData(),
  );
}

@immutable
class ScheduleNode {
  const ScheduleNode({
    required this.node,
    required this.start,
    required this.end,
  });

  final int node;
  final String start;
  final String end;

  Map<String, dynamic> toJson() => {'node': node, 'start': start, 'end': end};

  factory ScheduleNode.fromJson(Map<String, dynamic> json) => ScheduleNode(
    node: _asInt(json['node'], 1),
    start: (json['start'] ?? '08:00').toString(),
    end: (json['end'] ?? '08:45').toString(),
  );
}

@immutable
class ScheduleItem {
  const ScheduleItem({
    required this.id,
    required this.name,
    this.room = '',
    this.teacher = '',
    this.day = 1,
    this.startNode = 1,
    this.step = 2,
    this.startWeek = 1,
    this.endWeek = 16,
    this.weekType = 0,
    this.colorIdx = 0,
    this.customStart = '',
    this.customEnd = '',
  });

  final int id;
  final String name;
  final String room;
  final String teacher;
  final int day; // 1=Mon .. 7=Sun
  final int startNode;
  final int step;
  final int startWeek;
  final int endWeek;
  final int weekType; // 0=all, 1=odd, 2=even
  final int colorIdx; // 0..7
  final String customStart;
  final String customEnd;

  Map<String, dynamic> toJson() => {
    'id': id,
    'name': name,
    'room': room,
    'teacher': teacher,
    'day': day,
    'start_node': startNode,
    'step': step,
    'start_week': startWeek,
    'end_week': endWeek,
    'week_type': weekType,
    'color_idx': colorIdx,
    if (customStart.isNotEmpty) 'custom_start': customStart,
    if (customEnd.isNotEmpty) 'custom_end': customEnd,
  };

  factory ScheduleItem.fromJson(Map<String, dynamic> json) => ScheduleItem(
    id: _asInt(json['id'], 1),
    name: (json['name'] ?? '').toString(),
    room: (json['room'] ?? '').toString(),
    teacher: (json['teacher'] ?? '').toString(),
    day: _asInt(json['day'], 1).clamp(1, 7),
    startNode: _asInt(json['start_node'], 1).clamp(1, 14),
    step: _asInt(json['step'], 2).clamp(1, 14),
    startWeek: _asInt(json['start_week'], 1).clamp(1, 30),
    endWeek: _asInt(json['end_week'], 16).clamp(1, 30),
    weekType: _asInt(json['week_type']).clamp(0, 2),
    colorIdx: _asInt(json['color_idx']).clamp(0, 7),
    customStart: (json['custom_start'] ?? '').toString(),
    customEnd: (json['custom_end'] ?? '').toString(),
  );
}

@immutable
class ScheduleData {
  const ScheduleData({
    this.termName = '默认学期',
    this.startDate = '',
    this.maxWeek = 20,
    this.nodeCount = 12,
    this.showWeekend = false,
    this.currentWeek,
    this.nodes = const [],
    this.items = const [],
  });

  final String termName;
  final String startDate;
  final int maxWeek;
  final int nodeCount;
  final bool showWeekend;
  final int? currentWeek;
  final List<ScheduleNode> nodes;
  final List<ScheduleItem> items;

  ScheduleData copyWith({
    String? termName,
    String? startDate,
    int? maxWeek,
    int? nodeCount,
    bool? showWeekend,
    int? currentWeek,
    List<ScheduleNode>? nodes,
    List<ScheduleItem>? items,
  }) => ScheduleData(
    termName: termName ?? this.termName,
    startDate: startDate ?? this.startDate,
    maxWeek: maxWeek ?? this.maxWeek,
    nodeCount: nodeCount ?? this.nodeCount,
    showWeekend: showWeekend ?? this.showWeekend,
    currentWeek: currentWeek ?? this.currentWeek,
    nodes: nodes ?? this.nodes,
    items: items ?? this.items,
  );

  Map<String, dynamic> toJson() => {
    'term_name': termName,
    'start_date': startDate,
    'max_week': maxWeek,
    'node_count': nodeCount,
    'show_weekend': showWeekend,
    'nodes': nodes.map((e) => e.toJson()).toList(),
    'items': items.map((e) => e.toJson()).toList(),
  };

  factory ScheduleData.fromJson(Map<String, dynamic> json) {
    final rawNodes = json['nodes'];
    final rawItems = json['items'];
    return ScheduleData(
      termName: (json['term_name'] ?? '默认学期').toString(),
      startDate: (json['start_date'] ?? '').toString(),
      maxWeek: _asInt(json['max_week'], 20).clamp(1, 30),
      nodeCount: _asInt(json['node_count'], 12).clamp(1, 14),
      showWeekend: json['show_weekend'] == true,
      currentWeek: json['current_week'] is num
          ? (json['current_week'] as num).toInt()
          : null,
      nodes: rawNodes is List
          ? rawNodes
                .whereType<Map<String, dynamic>>()
                .map(ScheduleNode.fromJson)
                .toList()
          : const [],
      items: rawItems is List
          ? rawItems
                .whereType<Map<String, dynamic>>()
                .map(ScheduleItem.fromJson)
                .toList()
          : const [],
    );
  }
}

int _asInt(Object? raw, [int fallback = 0]) {
  if (raw is int) return raw;
  if (raw is num) return raw.toInt();
  if (raw is String) return int.tryParse(raw.trim()) ?? fallback;
  return fallback;
}

double _asDouble(Object? raw, [double fallback = 0]) {
  if (raw is double) return raw;
  if (raw is num) return raw.toDouble();
  if (raw is String) return double.tryParse(raw.trim()) ?? fallback;
  return fallback;
}

String formatBytes(int bytes) {
  if (bytes <= 0) return '—';
  const units = ['B', 'KB', 'MB', 'GB'];
  var n = bytes.toDouble();
  var i = 0;
  while (n >= 1024 && i < units.length - 1) {
    n /= 1024;
    i++;
  }
  return '${n.toStringAsFixed(n >= 100 || i == 0 ? 0 : 1)} ${units[i]}';
}

String formatUptime(int sec) {
  if (sec < 0) return '—';
  final d = sec ~/ 86400;
  final h = (sec % 86400) ~/ 3600;
  final m = (sec % 3600) ~/ 60;
  if (d > 0) return '$d天 $h时';
  if (h > 0) return '$h时 $m分';
  return '$m分';
}
