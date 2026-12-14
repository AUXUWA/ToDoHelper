/**
 * ToDoHelper LAN REST + SSE Client
 *
 * Respects the ESP32-S31 httpd 5-socket budget by serialising all normal API
 * requests on a single FIFO promise queue, while AI/TTS calls run on a
 * separate slow queue so remote taps stay snappy.
 */

export interface DeviceProfile {
  id: string;
  name: string;
  baseUrl: string; // e.g. "http://192.168.1.50" or "http://todohelper.local"
  token: string;
}

export interface DeviceInfo {
  model: string;
  cores: number;
  app_name: string;
  version: string;
  idf: string;
  mac: string;
  ip: string;
  hostname: string;
  wifi_state: string;
  sd_available: boolean;
  storage_available: boolean;
  storage_root: string;
  storage_free_bytes: number;
  auth_enabled: boolean;
}

export interface DeviceStatus {
  uptime_s: number;
  free_heap: number;
  min_free_heap: number;
  free_psram: number;
  routes: number;
  sse_clients: number;
  wifi_rssi: number;
  wifi_connected: boolean;
  time_synced: boolean;
  server_ts: number;
  url: string;
  url_ip: string;
  ip: string;
  static_ip: string;
}

export type DevicePage =
  | 'home'
  | 'todo'
  | 'focus'
  | 'weather'
  | 'calendar'
  | 'word'
  | 'ai'
  | 'wifi'
  | 'settings'
  | 'site'
  | 'idle';

export type FaceExpression =
  | 'happy'
  | 'sleepy'
  | 'listening'
  | 'thinking'
  | 'speaking'
  | 'syncing'
  | 'error'
  | 'normal';

export interface DeviceControlState {
  page: string;
  page_id: number;
  brightness: number;
  idle: boolean;
  idle_timeout: number;
  idle_bright: number;
  night_enabled?: boolean;
  night_start?: number;
  night_end?: number;
  night_bright?: number;
  night_quiet?: boolean;
}

export interface FocusState {
  state: 'idle' | 'running' | 'paused';
  phase: 'work' | 'break';
  total_sec: number;
  remaining_sec: number;
  work_min: number;
  break_min: number;
  todo_id: number;
  label: string;
  today_sessions: number;
  today_minutes: number;
  total_sessions: number;
}

export type TodoRepeat = 'none' | 'daily' | 'weekdays' | 'weekly';

export interface TodoItem {
  id: number;
  title: string;
  desc?: string;
  due_ts?: number;
  done: boolean;
  priority: number; // 0 normal, 1 important, 2 urgent
  repeat?: TodoRepeat;
  sync_state?: string;
  updated_at?: number;
}

export interface WeatherForecastDay {
  date: string;
  temp_min: number;
  temp_max: number;
  weather_code: number;
  precip_prob: number;
  condition: string;
}

export interface WeatherData {
  valid?: boolean;
  city?: string;
  condition?: string;
  temp?: number;
  feels_like?: number;
  humidity?: number;
  advice?: string;
  forecast?: WeatherForecastDay[];
  update_ts?: number;
}

export type WordReviewGrade = 'known' | 'fuzzy' | 'unknown';

export interface WordItem {
  id?: number;
  spelling: string;
  phonetic?: string;
  meaning?: string;
  example?: string;
  example_cn?: string;
  note?: string;
  level?: number;
  difficulty?: number;
  halflife?: number;
  review_count?: number;
  next_review_ts?: number;
  reviewed_at?: number;
  in_notebook?: boolean;
  is_requeue?: boolean;
  requeue_count?: number;
}

export interface WordBookInfo {
  name: string;
  title: string;
  word_count: number;
  file_size: number;
  is_jsonl: boolean;
  is_active: boolean;
  is_notebook: boolean;
  is_builtin: boolean;
}

export interface WordStats {
  total?: number;
  new?: number;
  due?: number;
  learned?: number;
  notebook_count?: number;
  memory_total?: number;
  reviewed_total?: number;
  today_reviewed?: number;
  daily_count?: number;
  daily_new?: number;
  daily_target?: number;
  daily_review_max?: number;
  streak_days?: number;
  book?: string;
  book_title?: string;
}

export interface AiMessage {
  role: 'user' | 'assistant' | 'system';
  content: string;
}

export interface WifiAp {
  ssid: string;
  rssi: number;
  channel: number;
  authmode: string;
  open: boolean;
}

export interface WifiStatus {
  state: string;
  connected: boolean;
  ssid: string;
  ip: string;
  rssi: number;
  mac: string;
  hostname: string;
}

export interface SiteGithubData {
  valid: boolean;
  username: string;
  generated_at: string;
  from: string;
  to: string;
  total: number;
  today_count: number;
  streak_current: number;
  streak_longest: number;
  active_days: number;
  day_count: number;
  update_ts: number;
  levels: number[];
}

export interface SiteBlogPost {
  slug: string;
  title: string;
  description: string;
  category: string;
  date: string;
  url: string;
  pinned: boolean;
}

export interface SiteBlogData {
  valid: boolean;
  site_title: string;
  total_posts: number;
  from_rss_fallback: boolean;
  update_ts: number;
  posts: SiteBlogPost[];
}

export interface SiteSummary {
  site_url: string;
  refreshing: boolean;
  version: number;
  update_ts: number;
  github: SiteGithubData;
  blog: SiteBlogData;
}

export interface ScheduleNode {
  node: number;
  start: string;
  end: string;
}

export interface ScheduleItem {
  id: number;
  name: string;
  room: string;
  teacher: string;
  day: number; // 1=Mon .. 7=Sun
  start_node: number;
  step: number;
  start_week: number;
  end_week: number;
  week_type: number; // 0=all, 1=odd, 2=even
  color_idx: number; // 0..7
  custom_start?: string;
  custom_end?: string;
}

export interface ScheduleData {
  term_name: string;
  start_date: string; // YYYY-MM-DD
  max_week: number;
  node_count: number;
  show_weekend: boolean;
  current_week?: number;
  version?: number;
  valid?: boolean;
  nodes: ScheduleNode[];
  items: ScheduleItem[];
}

export class ApiError extends Error {
  kind: 'auth' | 'offline' | 'timeout' | 'http' | 'parse';
  status: number;
  constructor(
    message: string,
    kind: 'auth' | 'offline' | 'timeout' | 'http' | 'parse',
    status = 0,
  ) {
    super(message);
    this.kind = kind;
    this.status = status;
  }
}

const PROFILES_KEY = 'th_mobile_profiles_v1';
const ACTIVE_KEY = 'th_mobile_active_v1';
export const DEFAULT_RELAY_URL =
  ((import.meta as unknown as { env?: Record<string, string | undefined> }).env
    ?.VITE_DEFAULT_RELAY_URL ?? '').trim() || 'https://relay.example.com';

export function normalizeBaseUrl(raw: string): string {
  const trimmed = raw.trim().replace(/\/+$/, '');
  if (!trimmed) return 'http://todohelper.local';
  if (/^https?:\/\//i.test(trimmed)) return trimmed;
  if (/^(localhost|127\.|10\.|192\.168\.|172\.(1[6-9]|2\d|3[01])\.)/i.test(trimmed) || trimmed.endsWith('.local')) {
    return `http://${trimmed}`;
  }
  return `https://${trimmed}`;
}

export function loadProfiles(): DeviceProfile[] {
  try {
    const raw = localStorage.getItem(PROFILES_KEY);
    if (raw) {
      const parsed = JSON.parse(raw);
      if (Array.isArray(parsed) && parsed.length > 0) return parsed;
    }
  } catch {
    /* ignore */
  }
  return [
    {
      id: 'lan',
      name: '局域网直连 (todohelper.local)',
      baseUrl: 'http://todohelper.local',
      token: '',
    },
    {
      id: 'cloud',
      name: '云端中转 (远程访问)',
      baseUrl: DEFAULT_RELAY_URL,
      token: '',
    },
  ];
}

export function saveProfiles(profiles: DeviceProfile[]): void {
  try {
    localStorage.setItem(PROFILES_KEY, JSON.stringify(profiles));
  } catch {
    /* ignore */
  }
}

export function loadActiveProfileId(profiles: DeviceProfile[]): string {
  try {
    const id = localStorage.getItem(ACTIVE_KEY);
    if (id && profiles.some((p) => p.id === id)) return id;
  } catch {
    /* ignore */
  }
  return profiles[0]?.id ?? 'default';
}

export function saveActiveProfileId(id: string): void {
  try {
    localStorage.setItem(ACTIVE_KEY, id);
  } catch {
    /* ignore */
  }
}

class DeviceClient {
  private baseUrl = 'http://todohelper.local';
  private token = '';
  private queue: Promise<unknown> = Promise.resolve();
  private slowQueue: Promise<unknown> = Promise.resolve();

  configure(baseUrl: string, token: string) {
    this.baseUrl = normalizeBaseUrl(baseUrl);
    this.token = token.trim();
  }

  getBaseUrl() {
    return this.baseUrl;
  }

  private enqueue<T>(slow: boolean, fn: () => Promise<T>): Promise<T> {
    if (slow) {
      const next = this.slowQueue.then(fn, fn);
      this.slowQueue = next.then(
        () => undefined,
        () => undefined,
      );
      return next;
    }
    const next = this.queue.then(fn, fn);
    this.queue = next.then(
      () => undefined,
      () => undefined,
    );
    return next;
  }

  async request<T>(
    path: string,
    opts: {
      method?: string;
      body?: unknown;
      timeoutMs?: number;
      slow?: boolean;
    } = {},
  ): Promise<T> {
    return this.enqueue(!!opts.slow, async () => {
      const timeoutMs = opts.timeoutMs ?? 9000;
      const controller = new AbortController();
      let timedOut = false;
      const timer = window.setTimeout(() => {
        timedOut = true;
        controller.abort();
      }, timeoutMs);

      const headers: Record<string, string> = { Accept: 'application/json' };
      let payload: string | undefined;
      if (opts.body !== undefined) {
        headers['Content-Type'] = 'application/json';
        payload = JSON.stringify(opts.body);
      }
      if (this.token) {
        headers['X-Auth-Token'] = this.token;
      }

      try {
        const res = await fetch(`${this.baseUrl}${path}`, {
          method: opts.method ?? 'GET',
          headers,
          body: payload,
          signal: controller.signal,
          cache: 'no-store',
          credentials: 'omit',
        });

        const text = await res.text();
        let envelope: { code?: number; msg?: string; data?: T } | null = null;
        if (text) {
          try {
            envelope = JSON.parse(text);
          } catch {
            envelope = null;
          }
        }

        if (res.status === 401) {
          throw new ApiError('需要身份令牌（X-Auth-Token）', 'auth', 401);
        }
        if (!res.ok) {
          throw new ApiError(
            envelope?.msg || `HTTP ${res.status}`,
            'http',
            res.status,
          );
        }
        if (!envelope) {
          throw new ApiError('设备返回的 JSON 格式无效', 'parse', res.status);
        }
        if (typeof envelope.code === 'number' && envelope.code !== 0) {
          throw new ApiError(
            envelope.msg || `错误码 ${envelope.code}`,
            'http',
            res.status,
          );
        }
        return ('data' in envelope ? envelope.data : (envelope as unknown)) as T;
      } catch (err) {
        if (err instanceof ApiError) throw err;
        if (timedOut || (err instanceof DOMException && err.name === 'AbortError')) {
          throw new ApiError('设备响应超时', 'timeout');
        }
        throw new ApiError(
          '无法连接设备，请检查 WiFi 局域网与设备地址',
          'offline',
        );
      } finally {
        clearTimeout(timer);
      }
    });
  }

  /* ---- Device & Remote Control ---- */
  getInfo() {
    return this.request<DeviceInfo>('/api/v1/device/info');
  }
  getStatus() {
    return this.request<DeviceStatus>('/api/v1/device/status');
  }
  getControl() {
    return this.request<DeviceControlState>('/api/v1/device/control');
  }
  setControl(patch: {
    page?: DevicePage;
    brightness?: number;
    persist?: boolean;
    idle?: boolean;
    idle_timeout?: number;
    idle_bright?: number;
    night_enabled?: boolean;
    night_start?: number;
    night_end?: number;
    night_bright?: number;
    expression?: FaceExpression;
  }) {
    return this.request<DeviceControlState>('/api/v1/device/control', {
      method: 'POST',
      body: patch,
    });
  }

  /* ---- Focus / Pomodoro ---- */
  getFocus() {
    return this.request<FocusState>('/api/v1/focus');
  }
  startFocus(opts: {
    minutes?: number;
    phase?: 'work' | 'break';
    todo_id?: number;
    label?: string;
  } = {}) {
    return this.request<FocusState>('/api/v1/focus/start', {
      method: 'POST',
      body: opts,
    });
  }
  pauseFocus() {
    return this.request<FocusState>('/api/v1/focus/pause', {
      method: 'POST',
      body: {},
    });
  }
  stopFocus() {
    return this.request<FocusState>('/api/v1/focus/stop', {
      method: 'POST',
      body: {},
    });
  }
  skipFocus() {
    return this.request<FocusState>('/api/v1/focus/skip', {
      method: 'POST',
      body: {},
    });
  }
  reboot() {
    return this.request<{ rebooting: boolean }>('/api/v1/device/reboot', {
      method: 'POST',
      body: {},
    });
  }

  /* ---- Weather & Calendar & Words ---- */
  getWeather() {
    return this.request<WeatherData>('/api/v1/weather');
  }
  refreshWeather() {
    return this.request<WeatherData>('/api/v1/weather/refresh', {
      method: 'POST',
      body: {},
      timeoutMs: 18000,
    });
  }
  locateWeather() {
    return this.request<WeatherData>('/api/v1/weather/locate', {
      method: 'POST',
      body: {},
      timeoutMs: 18000,
    });
  }
  syncCalendar() {
    return this.request<unknown>('/api/v1/calendar/sync', {
      method: 'POST',
      body: {},
    });
  }

  /* ---- Todos ---- */
  getTodos() {
    return this.request<{ items: TodoItem[]; count: number; server_ts: number }>(
      '/api/v1/todos',
    );
  }
  addTodo(item: {
    title: string;
    desc?: string;
    due_ts?: number;
    priority?: number;
    repeat?: TodoRepeat;
  }) {
    return this.request<TodoItem>('/api/v1/todos', {
      method: 'POST',
      body: item,
    });
  }
  updateTodo(
    id: number,
    item: {
      title: string;
      desc: string;
      due_ts: number;
      done: boolean;
      priority: number;
      repeat?: TodoRepeat;
    },
  ) {
    return this.request<TodoItem>(`/api/v1/todos/${id}`, {
      method: 'PUT',
      body: item,
    });
  }
  snoozeTodo(id: number, minutes = 15) {
    return this.request<TodoItem>(`/api/v1/todos/${id}/snooze`, {
      method: 'POST',
      body: { minutes },
    });
  }
  toggleTodo(id: number, done: boolean) {
    return this.request<TodoItem>(`/api/v1/todos/${id}/done`, {
      method: 'PATCH',
      body: { done },
    });
  }
  deleteTodo(id: number) {
    return this.request<unknown>(`/api/v1/todos/${id}`, { method: 'DELETE' });
  }

  /* ---- Wordbooks & Spaced Repetition ---- */
  getWordStats() {
    return this.request<WordStats>('/api/v1/words/stats');
  }
  getTodayWords(limit = 80) {
    return this.request<{
      items: WordItem[];
      count: number;
      book: string;
      book_title?: string;
      stats?: WordStats;
    }>(`/api/v1/words/today?limit=${limit}`, { timeoutMs: 12000 });
  }
  getWordBooks() {
    return this.request<{ active: string; items: WordBookInfo[] }>(
      '/api/v1/words/books',
      { timeoutMs: 12000 },
    );
  }
  selectWordBook(book: string) {
    return this.request<{ book: string; loading: boolean }>(
      '/api/v1/words/books/select',
      { method: 'POST', body: { book } },
    );
  }
  deleteWordBook(book: string) {
    return this.request<{ deleted: boolean }>(
      `/api/v1/words/books/${encodeURIComponent(book)}`,
      { method: 'DELETE' },
    );
  }
  browseWordBook(book: string, offset = 0, limit = 30, query = '') {
    const q = query ? `&q=${encodeURIComponent(query)}` : '';
    return this.request<{
      book: string;
      offset: number;
      total: number;
      items: WordItem[];
    }>(
      `/api/v1/words/books/${encodeURIComponent(book)}/items?offset=${offset}&limit=${limit}${q}`,
      { timeoutMs: 12000 },
    );
  }
  async uploadWordBook(
    name: string,
    jsonlText: string,
    activate = true,
  ): Promise<{ name: string; bytes: number; lines: number; activated: boolean }> {
    const headers: Record<string, string> = {
      'Content-Type': 'application/x-ndjson',
    };
    if (this.token) headers['X-Auth-Token'] = this.token;
    const url = `${this.baseUrl}/api/v1/words/books/upload?name=${encodeURIComponent(name)}&activate=${activate ? 1 : 0}`;
    const res = await fetch(url, {
      method: 'POST',
      headers,
      body: jsonlText,
      credentials: 'omit',
    });
    const env = (await res.json()) as {
      code: number;
      msg?: string;
      data?: { name: string; bytes: number; lines: number; activated: boolean };
    };
    if (!res.ok || env.code !== 0 || !env.data) {
      throw new ApiError(env.msg || `上传失败 (${res.status})`, 'http', res.status);
    }
    return env.data;
  }
  reviewWordBySpelling(spelling: string, result: WordReviewGrade, at?: number) {
    return this.request<{
      applied: number;
      today_reviewed: number;
      streak_days: number;
    }>('/api/v1/words/review', {
      method: 'POST',
      body: at ? { spelling, result, at } : { spelling, result },
    });
  }
  syncWordReviews(
    items: Array<{ spelling: string; result: WordReviewGrade; at: number }>,
  ) {
    return this.request<{
      applied: number;
      today_reviewed: number;
      streak_days: number;
    }>('/api/v1/words/review', {
      method: 'POST',
      body: { items },
      timeoutMs: 15000,
    });
  }
  updateWordConfig(cfg: {
    book?: string;
    daily_new?: number;
    daily_review_max?: number;
    reset?: boolean;
    restart?: boolean;
  }) {
    return this.request<Record<string, unknown>>('/api/v1/words/config', {
      method: 'POST',
      body: cfg,
    });
  }
  upsertNotebookWord(item: WordItem) {
    return this.request<{ spelling: string; notebook_count: number }>(
      '/api/v1/words/notebook',
      { method: 'POST', body: item },
    );
  }
  removeNotebookWord(spelling: string) {
    return this.request<{ removed: boolean; notebook_count: number }>(
      `/api/v1/words/notebook/${encodeURIComponent(spelling)}`,
      { method: 'DELETE' },
    );
  }
  pushWordToDesktop(item: WordItem, speak = false) {
    return this.request<{ pushed: boolean }>('/api/v1/words/push', {
      method: 'POST',
      body: { ...item, speak },
    });
  }
  exportWordMemory() {
    return this.request<Record<string, unknown>>('/api/v1/words/memory', {
      timeoutMs: 20000,
    });
  }
  async importWordMemory(jsonText: string): Promise<{ merged: number }> {
    const headers: Record<string, string> = {
      'Content-Type': 'application/json',
    };
    if (this.token) headers['X-Auth-Token'] = this.token;
    const res = await fetch(`${this.baseUrl}/api/v1/words/memory`, {
      method: 'POST',
      headers,
      body: jsonText,
      credentials: 'omit',
    });
    const env = (await res.json()) as {
      code: number;
      msg?: string;
      data?: { merged: number };
    };
    if (!res.ok || env.code !== 0 || !env.data) {
      throw new ApiError(env.msg || `导入失败 (${res.status})`, 'http', res.status);
    }
    return env.data;
  }

  /* ---- AI & Voice ---- */
  getAiHistory() {
    return this.request<{ items?: AiMessage[]; messages?: AiMessage[] }>(
      '/api/v1/ai/history',
    );
  }
  clearAiHistory() {
    return this.request<unknown>('/api/v1/ai/history', { method: 'DELETE' });
  }
  sendAiChat(message: string) {
    return this.request<{ reply?: string; text?: string }>('/api/v1/ai/chat', {
      method: 'POST',
      body: { message },
      timeoutMs: 60000,
      slow: true,
    });
  }
  speakVoice(payload: {
    text: string;
    tone?: string;
    lang?: string;
    split?: string;
  }) {
    return this.request<unknown>('/api/v1/voice/speak', {
      method: 'POST',
      body: payload,
      timeoutMs: 30000,
      slow: true,
    });
  }

  /* ---- WiFi ---- */
  getWifiStatus() {
    return this.request<WifiStatus>('/api/v1/wifi/status');
  }
  startWifiScan() {
    return this.request<{ scanning: boolean }>('/api/v1/wifi/scan', {
      method: 'POST',
      body: {},
    });
  }
  getWifiScan() {
    return this.request<{ count: number; items: WifiAp[] }>('/api/v1/wifi/scan');
  }
  connectWifi(ssid: string, password: string) {
    return this.request<unknown>('/api/v1/wifi/connect', {
      method: 'POST',
      body: { ssid, password },
    });
  }

  /* ---- Personal Site / Blog + GitHub ---- */
  getSiteSummary() {
    return this.request<SiteSummary>('/api/v1/site/summary');
  }
  refreshSite() {
    return this.request<{ scheduled?: boolean }>('/api/v1/site/refresh', {
      method: 'POST',
      body: {},
    });
  }
  setSiteConfig(siteUrl: string) {
    return this.request<{ site_url: string }>('/api/v1/site/config', {
      method: 'PUT',
      body: { site_url: siteUrl },
    });
  }

  /* ---- Schedule / Course Timetable ---- */
  getSchedule() {
    return this.request<ScheduleData>('/api/v1/schedule');
  }
  saveSchedule(data: ScheduleData) {
    return this.request<ScheduleData>('/api/v1/schedule', {
      method: 'PUT',
      body: data,
    });
  }
  clearSchedule() {
    return this.request<{ ok?: boolean }>('/api/v1/schedule', {
      method: 'DELETE',
    });
  }

  /* ---- Fetch-based SSE with X-Auth-Token ---- */
  subscribeEvents(handlers: {
    onOpen?: () => void;
    onEvent?: (name: string, data: string) => void;
    onClose?: () => void;
  }): () => void {
    const controller = new AbortController();
    let stopped = false;

    const run = async () => {
      const headers: Record<string, string> = { Accept: 'text/event-stream' };
      if (this.token) headers['X-Auth-Token'] = this.token;
      try {
        const res = await fetch(`${this.baseUrl}/api/v1/events`, {
          headers,
          cache: 'no-store',
          credentials: 'omit',
          signal: controller.signal,
        });
        if (!res.ok || !res.body) {
          if (!stopped) handlers.onClose?.();
          return;
        }
        handlers.onOpen?.();
        const reader = res.body.getReader();
        const decoder = new TextDecoder('utf-8');
        let buffer = '';
        while (!stopped) {
          const { done, value } = await reader.read();
          if (done) break;
          buffer += decoder.decode(value, { stream: true });
          let idx: number;
          while ((idx = buffer.indexOf('\n\n')) >= 0) {
            const rawFrame = buffer.slice(0, idx);
            buffer = buffer.slice(idx + 2);
            let eventName = '';
            const dataLines: string[] = [];
            for (const rawLine of rawFrame.split('\n')) {
              const line = rawLine.replace(/\r$/, '');
              if (!line || line.startsWith(':')) continue;
              const colon = line.indexOf(':');
              const field = colon < 0 ? line : line.slice(0, colon);
              const val =
                colon < 0 ? '' : line.slice(colon + 1).replace(/^ /, '');
              if (field === 'event') eventName = val;
              else if (field === 'data') dataLines.push(val);
            }
            if (eventName) handlers.onEvent?.(eventName, dataLines.join('\n'));
          }
          if (buffer.length > 32768) buffer = '';
        }
      } catch {
        /* aborted or disconnected */
      } finally {
        if (!stopped) handlers.onClose?.();
      }
    };

    void run();

    return () => {
      stopped = true;
      controller.abort();
    };
  }
}

export const deviceClient = new DeviceClient();

export function formatBytes(bytes: number): string {
  if (!Number.isFinite(bytes) || bytes <= 0) return '—';
  const units = ['B', 'KB', 'MB', 'GB'];
  let n = bytes;
  let i = 0;
  while (n >= 1024 && i < units.length - 1) {
    n /= 1024;
    i++;
  }
  return `${n.toFixed(n >= 100 || i === 0 ? 0 : 1)} ${units[i]}`;
}

export function formatUptime(sec: number): string {
  if (!Number.isFinite(sec) || sec < 0) return '—';
  const d = Math.floor(sec / 86400);
  const h = Math.floor((sec % 86400) / 3600);
  const m = Math.floor((sec % 3600) / 60);
  if (d > 0) return `${d}天 ${h}时`;
  if (h > 0) return `${h}时 ${m}分`;
  return `${m}分 ${sec % 60}秒`;
}
