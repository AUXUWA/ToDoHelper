import React, { useEffect, useMemo, useRef, useState } from 'react';
import {
  Home,
  CheckSquare,
  Timer,
  CloudSun,
  Calendar,
  BookOpen,
  Sparkles,
  Settings,
  Sun,
  Moon,
  RefreshCw,
  MapPin,
  Play,
  Pause,
  SkipForward,
  RotateCcw,
  Droplets,
  Thermometer,
  Clock,
  ArrowUpRight,
  Monitor,
  Globe,
} from 'lucide-react';
import {
  DeviceControlState,
  DevicePage,
  DeviceStatus,
  FaceExpression,
  FocusState,
  SiteSummary,
  TodoItem,
  WeatherData,
  deviceClient,
  formatBytes,
  formatUptime,
} from '../api/device';
import { PrismSpinner } from '../components/PrismSpinner';
import { IdleEyes } from '../components/IdleEyes';
import type { IdleEyesState } from '../components/IdleEyes';
import { SiteCard } from '../components/SiteCard';
import { useSpotlight } from '../hooks/useSpotlight';

interface Props {
  control: DeviceControlState;
  focus: FocusState;
  status: DeviceStatus | null;
  weather: WeatherData | null;
  todos: TodoItem[];
  siteSummary: SiteSummary | null;
  onControlChange: (next: DeviceControlState) => void;
  onFocusChange: (next: FocusState) => void;
  onWeatherChange: (next: WeatherData) => void;
  onRefreshSite: () => Promise<void>;
  onSaveSiteUrl: (url: string) => Promise<void>;
  onOpenCalendar: () => void;
  notify: (msg: string, kind?: 'ok' | 'err') => void;
}

const PAGES: { id: DevicePage; label: string; icon: React.ReactNode }[] = [
  { id: 'home', label: '首页', icon: <Home size={17} /> },
  { id: 'todo', label: '待办', icon: <CheckSquare size={17} /> },
  { id: 'focus', label: '专注', icon: <Timer size={17} /> },
  { id: 'weather', label: '天气', icon: <CloudSun size={17} /> },
  { id: 'calendar', label: '日历', icon: <Calendar size={17} /> },
  { id: 'word', label: '单词', icon: <BookOpen size={17} /> },
  { id: 'ai', label: 'AI 对话', icon: <Sparkles size={17} /> },
  { id: 'settings', label: '设置', icon: <Settings size={17} /> },
  { id: 'site', label: '站点动态', icon: <Globe size={17} /> },
];

const EXPRESSIONS: { id: FaceExpression; label: string }[] = [
  { id: 'happy', label: '开心' },
  { id: 'sleepy', label: '犯困' },
  { id: 'listening', label: '聆听' },
  { id: 'thinking', label: '思考' },
  { id: 'speaking', label: '说话' },
  { id: 'syncing', label: '同步' },
  { id: 'error', label: '晕眩' },
  { id: 'normal', label: '正常' },
];

const PAGE_NAMES: Record<string, string> = {
  home: '首页',
  todo: '待办',
  focus: '番茄专注',
  weather: '天气',
  calendar: '日历',
  word: '单词',
  ai: 'AI 对话',
  wifi: 'WiFi',
  settings: '设置',
  site: '站点动态',
  idle: '待机眼神',
  splash: '启动中',
};

const WEEK_CN = ['周日', '周一', '周二', '周三', '周四', '周五', '周六'];

// Firmware expressions (fired from the "待机眼神表情" grid) reuse the same
// renderer; the port has no dedicated "speaking" face yet, so it maps to the
// nearest neighbour instead of being dropped.
const EXPR_EYES: Record<FaceExpression, IdleEyesState> = {
  normal: 'normal',
  happy: 'happy',
  sleepy: 'sleepy',
  listening: 'listening',
  thinking: 'thinking',
  speaking: 'happy',
  syncing: 'syncing',
  error: 'error',
};

// Focus ring geometry — viewBox 0 0 120 120, centre 60/60, r = 52.
const FOCUS_RING_R = 52;
const FOCUS_RING_C = 2 * Math.PI * FOCUS_RING_R;

function fmtClock(sec: number): string {
  const s = Math.max(0, Math.floor(sec));
  const m = Math.floor(s / 60);
  const r = s % 60;
  return `${String(m).padStart(2, '0')}:${String(r).padStart(2, '0')}`;
}

function fmtUpdated(ts?: number): string {
  if (!ts || ts <= 0) return '—';
  const d = new Date(ts * 1000);
  return `${String(d.getHours()).padStart(2, '0')}:${String(d.getMinutes()).padStart(2, '0')}`;
}

function sameLocalDay(ts: number, ref: Date): boolean {
  const d = new Date(ts * 1000);
  return (
    d.getFullYear() === ref.getFullYear() &&
    d.getMonth() === ref.getMonth() &&
    d.getDate() === ref.getDate()
  );
}

export const RemoteView: React.FC<Props> = ({
  control,
  focus,
  status,
  weather,
  todos,
  siteSummary,
  onControlChange,
  onFocusChange,
  onWeatherChange,
  onRefreshSite,
  onSaveSiteUrl,
  onOpenCalendar,
  notify,
}) => {
  const [bright, setBright] = useState(control.brightness);
  const [firedExpr, setFiredExpr] = useState<FaceExpression | null>(null);
  const [busyWeather, setBusyWeather] = useState(false);
  const [nowDate, setNowDate] = useState(() => new Date());
  const debounceRef = useRef<number>(0);
  const weatherSpot = useSpotlight<HTMLElement>();

  useEffect(() => {
    setBright(control.brightness);
  }, [control.brightness]);

  useEffect(() => {
    const id = window.setInterval(() => setNowDate(new Date()), 30000);
    return () => window.clearInterval(id);
  }, []);

  const sendControl = async (
    patch: Parameters<typeof deviceClient.setControl>[0],
    msg?: string,
  ) => {
    try {
      const next = await deviceClient.setControl(patch);
      onControlChange(next);
      if (msg) notify(msg, 'ok');
    } catch (e) {
      notify(e instanceof Error ? e.message : '控制失败', 'err');
    }
  };

  const runFocus = async (
    action: () => Promise<FocusState>,
    okMsg?: string,
  ) => {
    try {
      const next = await action();
      onFocusChange(next);
      if (okMsg) notify(okMsg, 'ok');
    } catch (e) {
      notify(e instanceof Error ? e.message : '番茄钟操作失败', 'err');
    }
  };

  const onSliderInput = (val: number) => {
    setBright(val);
    window.clearTimeout(debounceRef.current);
    debounceRef.current = window.setTimeout(() => {
      void sendControl({ brightness: val, persist: false });
    }, 120);
  };

  const onSliderCommit = (val: number) => {
    window.clearTimeout(debounceRef.current);
    void sendControl({ brightness: val, persist: true }, `屏幕亮度 ${val}%`);
  };

  const triggerExpr = (expr: FaceExpression, label: string) => {
    setFiredExpr(expr);
    window.setTimeout(() => setFiredExpr(null), 900);
    void sendControl({ idle: true, expression: expr }, `待机表情 · ${label}`);
  };

  const refreshWeather = async (locate: boolean) => {
    setBusyWeather(true);
    try {
      const data = locate
        ? await deviceClient.locateWeather()
        : await deviceClient.refreshWeather();
      onWeatherChange(data);
      notify(locate ? '已重新定位天气' : '天气已刷新', 'ok');
    } catch (e) {
      notify(e instanceof Error ? e.message : '天气刷新失败', 'err');
    } finally {
      setBusyWeather(false);
    }
  };

  // Live linkage: a running pomodoro focuses the face, night mode makes it
  // drowsy, the idle-face screen stays relaxed, and an awake screen looks alert.
  const eyeState: IdleEyesState = firedExpr
    ? EXPR_EYES[firedExpr]
    : focus.state === 'running'
      ? 'focus'
      : control.night_enabled
        ? 'sleepy'
        : control.idle
          ? 'normal'
          : 'listening';

  const forecastList = useMemo(() => {
    if (!weather?.forecast || weather.forecast.length === 0) return [];
    return weather.forecast.slice(weather.forecast.length >= 4 ? 1 : 0, 4);
  }, [weather]);

  const fcBounds = useMemo(() => {
    if (forecastList.length === 0) return { min: 0, span: 1 };
    const lo = Math.min(...forecastList.map((d) => d.temp_min));
    const hi = Math.max(...forecastList.map((d) => d.temp_max));
    return { min: lo, span: Math.max(1, hi - lo) };
  }, [forecastList]);

  const todayDue = useMemo(
    () => todos.filter((t) => t.due_ts && t.due_ts > 0 && sameLocalDay(t.due_ts, nowDate)),
    [todos, nowDate],
  );
  const openTotal = useMemo(() => todos.filter((t) => !t.done).length, [todos]);

  // Remaining fraction of the current pomodoro phase, clamped for safety.
  const focusProgress =
    focus.total_sec > 0
      ? Math.min(1, Math.max(0, focus.remaining_sec / focus.total_sec))
      : 0;
  const focusStateClass =
    focus.state === 'running'
      ? ' focus-running'
      : focus.state === 'paused'
        ? ' focus-paused'
        : '';
  const focusBreakClass = focus.phase === 'break' ? ' focus-break' : '';

  return (
    <>
      {/* Hero Device Stage Bento */}
      <section className="bento stagger-item" style={{ '--i': 0 } as React.CSSProperties}>
        <div className="hero-stage">
          <div style={{ display: 'flex', alignItems: 'center', gap: 14 }}>
            <div className="eyes-preview">
              <IdleEyes variant="stage" state={eyeState} />
            </div>
            <div>
              <div style={{ fontSize: 11.5, color: 'var(--muted)' }}>当前桌面画面</div>
              <div style={{ fontSize: 17, fontWeight: 650, letterSpacing: '-0.025em' }}>
                {control.idle ? '待机眼神' : PAGE_NAMES[control.page] ?? control.page}
              </div>
            </div>
          </div>

          <button
            type="button"
            className={`btn sm ${control.idle ? '' : 'primary'}`}
            onClick={() =>
              void sendControl(
                { idle: !control.idle },
                control.idle ? '已唤醒屏幕' : '已进入待机眼神',
              )
            }
          >
            {control.idle ? <Sun size={14} /> : <Moon size={14} />}
            {control.idle ? '唤醒' : '待机'}
          </button>
        </div>

        <div className="hero-metrics">
          <div className="metric-tile">
            <span className="k">运行时间</span>
            <span className="v mono">{status ? formatUptime(status.uptime_s) : '—'}</span>
          </div>
          <div className="metric-tile">
            <span className="k">WiFi 信号</span>
            <span className="v mono">
              {status?.wifi_connected ? `${status.wifi_rssi} dBm` : '未连接'}
            </span>
          </div>
          <div className="metric-tile">
            <span className="k">可用内存</span>
            <span className="v mono">
              {status ? formatBytes(status.free_heap) : '—'}
            </span>
          </div>
        </div>
      </section>

      {/* Editorial Weather Bento */}
      <section
        className="bento weather-hero spotlight stagger-item"
        style={{ '--i': 1 } as React.CSSProperties}
        {...weatherSpot}
      >
        <div className="weather-aurora" aria-hidden="true" />

        <div className="bento-head">
          <div className="bento-title">
            <CloudSun size={16} color="var(--accent)" />
            <span>{weather?.city || '实时天气'}</span>
          </div>
          <div style={{ display: 'flex', gap: 6 }}>
            <button
              type="button"
              className="btn sm icon-only"
              disabled={busyWeather}
              onClick={() => void refreshWeather(true)}
              title="IP 重新定位"
              aria-label="重新定位"
            >
              {busyWeather ? <PrismSpinner size={13} /> : <MapPin size={13} />}
            </button>
            <button
              type="button"
              className="btn sm icon-only"
              disabled={busyWeather}
              onClick={() => void refreshWeather(false)}
              title="刷新天气"
              aria-label="刷新天气"
            >
              {busyWeather ? <PrismSpinner size={13} /> : <RefreshCw size={13} />}
            </button>
            <button
              type="button"
              className="btn sm"
              onClick={() => void sendControl({ page: 'weather' }, '桌面已切至天气页')}
            >
              <Monitor size={12} /> 投屏
            </button>
          </div>
        </div>

        <div className="weather-main-row">
          <div
            className={`weather-temp-big ${
              typeof weather?.temp === 'number' ? '' : 'is-empty'
            }`}
          >
            {typeof weather?.temp === 'number' ? `${Math.round(weather.temp)}°` : '--'}
          </div>
          <div style={{ display: 'flex', flexDirection: 'column', alignItems: 'flex-end', gap: 6 }}>
            <span className="weather-cond-pill">
              {weather?.condition || '等待天气同步'}
            </span>
            {weather?.forecast?.[0] && (
              <span className="mono" style={{ fontSize: 12, color: 'var(--text-sub)' }}>
                今日 {Math.round(weather.forecast[0].temp_min)}°–
                {Math.round(weather.forecast[0].temp_max)}°
              </span>
            )}
          </div>
        </div>

        <div className="hero-metrics" style={{ marginTop: 14 }}>
          <div className="metric-tile">
            <span className="k" style={{ display: 'flex', alignItems: 'center', gap: 4 }}>
              <Thermometer size={11} /> 体感
            </span>
            <span className="v mono">
              {typeof weather?.feels_like === 'number' ? `${Math.round(weather.feels_like)}°C` : '—'}
            </span>
          </div>
          <div className="metric-tile">
            <span className="k" style={{ display: 'flex', alignItems: 'center', gap: 4 }}>
              <Droplets size={11} /> 湿度
            </span>
            <span className="v mono">
              {typeof weather?.humidity === 'number' ? `${weather.humidity}%` : '—'}
            </span>
          </div>
          <div className="metric-tile">
            <span className="k" style={{ display: 'flex', alignItems: 'center', gap: 4 }}>
              <Clock size={11} /> 更新
            </span>
            <span className="v mono">{fmtUpdated(weather?.update_ts)}</span>
          </div>
        </div>

        {weather?.advice && (
          <div className="weather-advice-pill">
            <Sparkles size={13} color="var(--accent)" style={{ flexShrink: 0 }} />
            <span>{weather.advice}</span>
          </div>
        )}

        {forecastList.length > 0 && (
          <div className="fc-list">
            {forecastList.map((d, i) => {
              const leftPct = Math.max(0, ((d.temp_min - fcBounds.min) / fcBounds.span) * 100);
              const widthPct = Math.max(16, ((d.temp_max - d.temp_min) / fcBounds.span) * 100);
              return (
                <div
                  key={d.date}
                  className="fc-row stagger-item"
                  style={{ '--i': i } as React.CSSProperties}
                >
                  <span className="mono" style={{ fontSize: 12, color: 'var(--text-sub)' }}>
                    {d.date.slice(5)}
                  </span>
                  <span style={{ fontSize: 12.5, color: 'var(--text)', whiteSpace: 'nowrap', overflow: 'hidden', textOverflow: 'ellipsis' }}>
                    {d.condition}
                  </span>
                  <div className="fc-bar-track">
                    <div
                      className="fc-bar-fill"
                      style={{
                        left: `${Math.min(82, leftPct)}%`,
                        width: `${Math.min(100 - Math.min(82, leftPct), widthPct)}%`,
                      }}
                    />
                  </div>
                  <span className="mono" style={{ fontSize: 12, textAlign: 'right', color: 'var(--text)' }}>
                    {Math.round(d.temp_min)}° / {Math.round(d.temp_max)}°
                  </span>
                </div>
              );
            })}
          </div>
        )}
      </section>

      {/* Today Calendar & Schedule Glance Bento */}
      <section
        className="bento calendar-hero stagger-item"
        style={{ '--i': 2 } as React.CSSProperties}
      >
        <div className="bento-head">
          <div className="bento-title">
            <Calendar size={15} />
            <span style={{ fontVariantNumeric: 'tabular-nums' }}>
              {nowDate.getMonth() + 1} 月 {nowDate.getDate()} 日 · {WEEK_CN[nowDate.getDay()]}
            </span>
          </div>
          <div style={{ display: 'flex', gap: 6 }}>
            <button
              type="button"
              className="btn sm"
              onClick={() => void sendControl({ page: 'calendar' }, '桌面已切至日历页')}
            >
              <Monitor size={12} /> 日历屏
            </button>
            <button type="button" className="btn sm primary" onClick={onOpenCalendar}>
              日程 <ArrowUpRight size={13} />
            </button>
          </div>
        </div>

        <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', gap: 12 }}>
          <div
            className="mono"
            style={{
              fontSize: 32,
              fontWeight: 650,
              letterSpacing: '-0.04em',
              lineHeight: 1.05,
              fontVariantNumeric: 'tabular-nums',
            }}
          >
            {String(nowDate.getHours()).padStart(2, '0')}:{String(nowDate.getMinutes()).padStart(2, '0')}
          </div>
          <div style={{ display: 'flex', gap: 6, flexWrap: 'wrap', justifyContent: 'flex-end' }}>
            <span className="chip">今日到期 {todayDue.length} 项</span>
            <span className="chip">总未完成 {openTotal} 项</span>
          </div>
        </div>

        <div style={{ marginTop: 12, display: 'flex', flexDirection: 'column', gap: 6 }}>
          {todayDue.length === 0 ? (
            <div style={{ fontSize: 12.5, color: 'var(--muted)' }}>
              今日暂无到期待办，点击右上角「日程」查看整月排期。
            </div>
          ) : (
            todayDue.slice(0, 3).map((t) => (
              <div
                key={t.id}
                style={{
                  display: 'flex',
                  alignItems: 'center',
                  gap: 8,
                  padding: '8px 11px',
                  borderRadius: 12,
                  background: 'rgba(255,255,255,0.03)',
                  border: '1px solid var(--line)',
                  fontSize: 13,
                  color: t.done ? 'var(--muted)' : 'var(--text)',
                  textDecoration: t.done ? 'line-through' : 'none',
                }}
              >
                <span
                  style={{
                    width: 6,
                    height: 6,
                    borderRadius: '50%',
                    flexShrink: 0,
                    background: t.done ? 'var(--success)' : 'var(--warning)',
                  }}
                />
                <span style={{ overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap' }}>
                  {t.title}
                </span>
              </div>
            ))
          )}
        </div>
      </section>

      {/* Pomodoro Focus Bento — SVG ring countdown */}
      <section
        className={`bento focus-card stagger-item${focusStateClass}${focusBreakClass}`}
        style={{ '--i': 3 } as React.CSSProperties}
      >
        <div className="bento-head">
          <div className="bento-title">
            <Timer size={15} /> 番茄专注
          </div>
          <span className="mono" style={{ fontSize: 12, color: 'var(--muted)' }}>
            今日 {focus.today_sessions} 次 · {focus.today_minutes} 分
          </span>
        </div>

        <div className="focus-stage">
          <div className="focus-ring" aria-hidden="true">
            <div className="focus-ring-halo" />
            <svg className="focus-ring-svg" viewBox="0 0 120 120">
              <defs>
                <linearGradient id="focusRingGrad" x1="0" y1="0" x2="1" y2="1">
                  <stop offset="0%" stopColor="#60a5fa" />
                  <stop offset="52%" stopColor="#7dd3fc" />
                  <stop offset="100%" stopColor="#60a5fa" />
                </linearGradient>
              </defs>
              <circle className="focus-ring-track" cx={60} cy={60} r={FOCUS_RING_R} />
              <circle
                className="focus-ring-bar"
                cx={60}
                cy={60}
                r={FOCUS_RING_R}
                strokeDasharray={FOCUS_RING_C}
                strokeDashoffset={FOCUS_RING_C * (1 - focusProgress)}
                stroke={focus.phase === 'break' ? '#34d399' : 'url(#focusRingGrad)'}
              />
            </svg>
            <span className="focus-ring-label">{focus.phase === 'break' ? '休息' : '专注'}</span>
          </div>

          <div className="focus-info">
            <div className="mono focus-clock">{fmtClock(focus.remaining_sec)}</div>
            <div className="focus-phase-text">
              <span className={`focus-live${focus.state === 'running' ? ' on' : ''}`} />
              <span>
                {focus.state === 'running'
                  ? focus.phase === 'break'
                    ? '短休息进行中'
                    : `专注中 · ${focus.label || '专注时光'}`
                  : focus.state === 'paused'
                    ? `已暂停 · ${focus.label || '专注时光'}`
                    : focus.label || '准备开启专注'}
              </span>
            </div>
          </div>
        </div>

        <div className="focus-actions">
          <button
            type="button"
            className="btn sm primary focus-main"
            onClick={() =>
              focus.state === 'idle'
                ? void runFocus(() => deviceClient.startFocus({ minutes: 25 }), '已开始 25 分钟专注')
                : void runFocus(() => deviceClient.pauseFocus())
            }
          >
            {focus.state === 'running' ? <Pause size={14} /> : <Play size={14} />}
            {focus.state === 'running'
              ? '暂停'
              : focus.state === 'paused'
                ? '继续'
                : '开始'}
          </button>
          <button
            type="button"
            className="btn sm icon-only"
            onClick={() => void runFocus(() => deviceClient.skipFocus(), '已切换阶段')}
            aria-label="跳过阶段"
          >
            <SkipForward size={14} />
          </button>
          <button
            type="button"
            className="btn sm icon-only danger"
            onClick={() => void runFocus(() => deviceClient.stopFocus(), '已重置')}
            aria-label="停止重置"
          >
            <RotateCcw size={14} />
          </button>
        </div>

        <div className="grid-4" style={{ gridTemplateColumns: 'repeat(3,1fr)' }}>
          {[15, 25, 45].map((m) => (
            <button
              key={m}
              type="button"
              className={`pad-btn compact${
                focus.state !== 'idle' && focus.work_min === m ? ' active' : ''
              }`}
              onClick={() =>
                void runFocus(
                  () => deviceClient.startFocus({ minutes: m }),
                  `已开启 ${m} 分钟专注`,
                )
              }
            >
              {m} 分钟
            </button>
          ))}
        </div>
      </section>

      {/* Brightness Slider Bento */}
      <section className="bento stagger-item" style={{ '--i': 4 } as React.CSSProperties}>
        <div className="bento-head">
          <div className="bento-title">
            <Sun size={15} /> 屏幕亮度
          </div>
          <span className="mono" style={{ fontSize: 13.5, fontWeight: 600 }}>
            {bright}%
          </span>
        </div>
        <div className="slider-row" style={{ '--v': bright } as React.CSSProperties}>
          <input
            type="range"
            min={5}
            max={100}
            value={bright}
            onChange={(e) => onSliderInput(Number(e.target.value))}
            onMouseUp={(e) => onSliderCommit(Number(e.currentTarget.value))}
            onTouchEnd={(e) => onSliderCommit(Number(e.currentTarget.value))}
            aria-label="屏幕亮度"
          />
        </div>
      </section>

      {/* Screen Navigation Bento */}
      <section className="bento stagger-item" style={{ '--i': 5 } as React.CSSProperties}>
        <div className="eyebrow">画面遥控</div>
        <div className="grid-4">
          {PAGES.map((p) => {
            const active = !control.idle && control.page === p.id;
            return (
              <button
                key={p.id}
                type="button"
                className={`pad-btn ${active ? 'active' : ''}`}
                onClick={() => void sendControl({ page: p.id }, `已切换到${p.label}`)}
              >
                {p.icon}
                <span>{p.label}</span>
              </button>
            );
          })}
        </div>
      </section>

      {/* Idle Face Expressions Bento */}
      <section className="bento stagger-item" style={{ '--i': 6 } as React.CSSProperties}>
        <div className="bento-head" style={{ marginBottom: 10 }}>
          <div className="eyebrow" style={{ marginBottom: 0 }}>
            待机眼神表情
          </div>
          <span style={{ fontSize: 11.5, color: 'var(--muted)' }}>
            点按切入眼神模式
          </span>
        </div>
        <div className="grid-4">
          {EXPRESSIONS.map((e) => (
            <button
              key={e.id}
              type="button"
              className={`pad-btn compact ${firedExpr === e.id ? 'fired' : ''}`}
              onClick={() => triggerExpr(e.id, e.label)}
            >
              {e.label}
            </button>
          ))}
        </div>
      </section>

      {/* Personal Site: Blog & GitHub Heatmap */}
      <SiteCard
        summary={siteSummary}
        onCast={() => void sendControl({ page: 'site' }, '桌面已切至站点动态')}
        onRefresh={onRefreshSite}
        onSaveUrl={onSaveSiteUrl}
        staggerIndex={7}
      />
    </>
  );
};
