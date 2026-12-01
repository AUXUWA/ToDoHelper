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
} from 'lucide-react';
import {
  DeviceControlState,
  DevicePage,
  DeviceStatus,
  FaceExpression,
  FocusState,
  TodoItem,
  WeatherData,
  deviceClient,
  formatBytes,
  formatUptime,
} from '../api/device';

interface Props {
  control: DeviceControlState;
  focus: FocusState;
  status: DeviceStatus | null;
  weather: WeatherData | null;
  todos: TodoItem[];
  onControlChange: (next: DeviceControlState) => void;
  onFocusChange: (next: FocusState) => void;
  onWeatherChange: (next: WeatherData) => void;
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
  idle: '待机眼神',
  splash: '启动中',
};

const WEEK_CN = ['周日', '周一', '周二', '周三', '周四', '周五', '周六'];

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
  onControlChange,
  onFocusChange,
  onWeatherChange,
  onOpenCalendar,
  notify,
}) => {
  const [bright, setBright] = useState(control.brightness);
  const [firedExpr, setFiredExpr] = useState<FaceExpression | null>(null);
  const [busyWeather, setBusyWeather] = useState(false);
  const [nowDate, setNowDate] = useState(() => new Date());
  const debounceRef = useRef<number>(0);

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

  const eyeClass =
    firedExpr === 'happy'
      ? 'eye-ring happy'
      : firedExpr === 'sleepy'
        ? 'eye-ring sleepy'
        : 'eye-ring';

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

  return (
    <>
      {/* Hero Device Stage Bento */}
      <section className="bento">
        <div className="hero-stage">
          <div style={{ display: 'flex', alignItems: 'center', gap: 14 }}>
            <div className="eyes-preview" aria-hidden="true">
              <div className={eyeClass}>
                {firedExpr !== 'happy' && <div className="eye-pupil" />}
              </div>
              <div className={eyeClass}>
                {firedExpr !== 'happy' && <div className="eye-pupil" />}
              </div>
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
      <section className="bento weather-hero">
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
              <MapPin size={13} />
            </button>
            <button
              type="button"
              className="btn sm icon-only"
              disabled={busyWeather}
              onClick={() => void refreshWeather(false)}
              title="刷新天气"
              aria-label="刷新天气"
            >
              <RefreshCw size={13} />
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
          <div className="weather-temp-big">
            {typeof weather?.temp === 'number' ? `${Math.round(weather.temp)}°` : '—'}
          </div>
          <div style={{ display: 'flex', flexDirection: 'column', alignItems: 'flex-end', gap: 6 }}>
            <span className="weather-cond-pill">
              {weather?.condition || '等待天气同步'}
            </span>
            {typeof weather?.feels_like === 'number' && (
              <span className="mono" style={{ fontSize: 12, color: 'var(--text-sub)' }}>
                体感 {Math.round(weather.feels_like)}°C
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
            {forecastList.map((d) => {
              const leftPct = Math.max(0, ((d.temp_min - fcBounds.min) / fcBounds.span) * 100);
              const widthPct = Math.max(16, ((d.temp_max - d.temp_min) / fcBounds.span) * 100);
              return (
                <div key={d.date} className="fc-row">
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
      <section className="bento calendar-hero">
        <div className="bento-head">
          <div className="bento-title">
            <Calendar size={15} />
            <span>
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
          <div className="mono" style={{ fontSize: 32, fontWeight: 650, letterSpacing: '-0.04em', lineHeight: 1.05 }}>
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

      {/* Pomodoro Focus Bento */}
      <section className="bento">
        <div className="bento-head">
          <div className="bento-title">
            <Timer size={15} /> 番茄专注
          </div>
          <span className="mono" style={{ fontSize: 12, color: 'var(--muted)' }}>
            今日 {focus.today_sessions} 次 · {focus.today_minutes} 分
          </span>
        </div>

        <div
          style={{
            display: 'flex',
            alignItems: 'center',
            justifyContent: 'space-between',
            marginBottom: 12,
          }}
        >
          <div>
            <div
              className="mono"
              style={{ fontSize: 34, fontWeight: 650, letterSpacing: '-0.035em', lineHeight: 1.05 }}
            >
              {fmtClock(focus.remaining_sec)}
            </div>
            <div style={{ fontSize: 12, color: 'var(--text-sub)', marginTop: 4 }}>
              {focus.state === 'running'
                ? focus.phase === 'break'
                  ? '短休息进行中'
                  : `专注中 · ${focus.label || '专注时光'}`
                : focus.state === 'paused'
                  ? `已暂停 · ${focus.label || '专注时光'}`
                  : focus.label || '准备开启专注'}
            </div>
          </div>

          <div style={{ display: 'flex', gap: 6 }}>
            <button
              type="button"
              className="btn sm primary"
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
        </div>

        <div className="grid-4" style={{ gridTemplateColumns: 'repeat(3,1fr)' }}>
          {[15, 25, 45].map((m) => (
            <button
              key={m}
              type="button"
              className="pad-btn compact"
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
      <section className="bento">
        <div className="bento-head">
          <div className="bento-title">
            <Sun size={15} /> 屏幕亮度
          </div>
          <span className="mono" style={{ fontSize: 13.5, fontWeight: 600 }}>
            {bright}%
          </span>
        </div>
        <div className="slider-row">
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
      <section className="bento">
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
      <section className="bento">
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
    </>
  );
};
