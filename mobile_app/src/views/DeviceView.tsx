import React, { useState } from 'react';
import {
  Cpu,
  Clock,
  BookOpen,
  Power,
  Wifi,
  RefreshCw,
  ExternalLink,
  Moon,
  Sun,
  Palette,
  Sparkles,
} from 'lucide-react';
import {
  ACCENT_PRESETS,
  ThemeMode,
  ThemePrefs,
} from '../lib/theme';
import {
  DeviceControlState,
  DeviceInfo,
  DeviceStatus,
  WifiAp,
  WordStats,
  deviceClient,
  formatBytes,
} from '../api/device';
import { PrismSpinner } from '../components/PrismSpinner';
import { useSpotlight } from '../hooks/useSpotlight';

interface Props {
  info: DeviceInfo | null;
  status: DeviceStatus | null;
  control: DeviceControlState;
  themePrefs: ThemePrefs;
  onThemeChange: (next: ThemePrefs) => void;
  onControlChange: (next: DeviceControlState) => void;
  onRefresh: () => Promise<void>;
  notify: (msg: string, kind?: 'ok' | 'err') => void;
}

/** Presentational only: map RSSI to a 1–3 bar signal glyph. */
const rssiLevel = (rssi: number): number => (rssi >= -60 ? 3 : rssi >= -75 ? 2 : 1);

export const DeviceView: React.FC<Props> = ({
  info,
  status,
  control,
  themePrefs,
  onThemeChange,
  onControlChange,
  onRefresh,
  notify,
}) => {
  const [wordStats, setWordStats] = useState<WordStats | null>(null);
  const [aps, setAps] = useState<WifiAp[]>([]);
  const [scanning, setScanning] = useState(false);
  const [selectedSsid, setSelectedSsid] = useState('');
  const [wifiPass, setWifiPass] = useState('');
  const [armedReboot, setArmedReboot] = useState(false);

  const telemetrySpot = useSpotlight<HTMLElement>();
  const appearSpot = useSpotlight<HTMLElement>();
  const opsSpot = useSpotlight<HTMLElement>();
  const wifiSpot = useSpotlight<HTMLElement>();

  const THEME_MODES: { id: ThemeMode; label: string; icon: React.ReactNode }[] = [
    { id: 'liquid-dark', label: '深色玻璃', icon: <Sparkles size={15} /> },
    { id: 'liquid-light', label: '浅色玻璃', icon: <Sun size={15} /> },
    { id: 'oled', label: '纯黑 OLED', icon: <Moon size={15} /> },
  ];

  const syncNtp = async () => {
    try {
      await deviceClient.syncCalendar();
      notify('已触发 NTP 时间同步', 'ok');
    } catch (e) {
      notify(e instanceof Error ? e.message : '同步失败', 'err');
    }
  };

  const fetchWords = async () => {
    try {
      const stats = await deviceClient.getWordStats();
      setWordStats(stats);
      notify('已读取单词学习统计', 'ok');
    } catch (e) {
      notify(e instanceof Error ? e.message : '读取失败', 'err');
    }
  };

  const scanWifi = async () => {
    setScanning(true);
    try {
      await deviceClient.startWifiScan();
      await new Promise((r) => window.setTimeout(r, 2600));
      const res = await deviceClient.getWifiScan();
      setAps(res?.items ?? []);
      notify(`扫描到 ${res?.count ?? 0} 个热点`, 'ok');
    } catch (e) {
      notify(e instanceof Error ? e.message : 'WiFi 扫描失败', 'err');
    } finally {
      setScanning(false);
    }
  };

  const connectWifi = async (e: React.FormEvent) => {
    e.preventDefault();
    if (!selectedSsid) return;
    try {
      await deviceClient.connectWifi(selectedSsid, wifiPass);
      notify(`正在连接到 ${selectedSsid}`, 'ok');
      setWifiPass('');
    } catch (err) {
      notify(err instanceof Error ? err.message : '连接请求失败', 'err');
    }
  };

  const handleReboot = async () => {
    if (!armedReboot) {
      setArmedReboot(true);
      window.setTimeout(() => setArmedReboot(false), 3500);
      return;
    }
    setArmedReboot(false);
    try {
      await deviceClient.reboot();
      notify('设备正在重启…', 'ok');
    } catch (e) {
      notify(e instanceof Error ? e.message : '重启失败', 'err');
    }
  };

  return (
    <>
      {/* Liquid Glass & Dynamic Color Appearance Bento (FlClash + RikkaHub inspired) */}
      <section
        className="bento spotlight stagger-item"
        style={{ '--i': 0 } as React.CSSProperties}
        {...appearSpot}
      >
        <div className="bento-head">
          <div className="bento-title">
            <Palette size={15} color="var(--accent)" /> 外观与液态玻璃
          </div>
          <button
            type="button"
            className="btn sm"
            onClick={() =>
              onThemeChange({
                ...themePrefs,
                glass: themePrefs.glass === 'rich' ? 'lite' : 'rich',
              })
            }
          >
            {themePrefs.glass === 'rich' ? '标准折射' : '轻量磨砂'}
          </button>
        </div>

        <div className="eyebrow">玻璃材质</div>
        <div className="appearance-grid">
          {THEME_MODES.map((m) => (
            <button
              key={m.id}
              type="button"
              className={`theme-card-btn ${themePrefs.mode === m.id ? 'active' : ''}`}
              onClick={() => onThemeChange({ ...themePrefs, mode: m.id })}
            >
              {m.icon}
              <span>{m.label}</span>
            </button>
          ))}
        </div>

        <div className="eyebrow" style={{ marginTop: 12 }}>
          动态主题色
        </div>
        <div className="accent-swatch-row">
          {ACCENT_PRESETS.map((a) => (
            <button
              key={a.id}
              type="button"
              className={`accent-swatch ${themePrefs.accent === a.id ? 'active' : ''}`}
              onClick={() => onThemeChange({ ...themePrefs, accent: a.id })}
              aria-label={a.label}
            >
              <span className="accent-dot" style={{ background: a.swatch }} />
              <span>{a.label}</span>
            </button>
          ))}
        </div>
      </section>

      {/* Hardware Telemetry Bento */}
      <section
        className="bento spotlight stagger-item"
        style={{ '--i': 1 } as React.CSSProperties}
        {...telemetrySpot}
      >
        <div className="bento-head">
          <div className="bento-title">
            <Cpu size={15} /> 设备遥测
          </div>
          <button type="button" className="btn sm tactile" onClick={() => void onRefresh()}>
            <RefreshCw size={13} /> 刷新
          </button>
        </div>
        <div className="grid-2">
          <div className="metric-tile tile-glow stagger-item" style={{ '--i': 0 } as React.CSSProperties}>
            <span className="k">型号 / 固件</span>
            <span className="v mono">{info ? `${info.version}` : '—'}</span>
          </div>
          <div className="metric-tile tile-glow stagger-item" style={{ '--i': 1 } as React.CSSProperties}>
            <span className="k">局域网 IP</span>
            <span className="v mono">{status?.ip || info?.ip || '—'}</span>
          </div>
          <div className="metric-tile tile-glow stagger-item" style={{ '--i': 2 } as React.CSSProperties}>
            <span className="k">可用 PSRAM</span>
            <span className="v mono">
              {status ? formatBytes(status.free_psram) : '—'}
            </span>
          </div>
          <div className="metric-tile tile-glow stagger-item" style={{ '--i': 3 } as React.CSSProperties}>
            <span className="k">存储介质</span>
            <span className="v mono">
              {info ? (info.sd_available ? 'SD 卡' : 'LittleFS') : '—'}
            </span>
          </div>
          <div className="metric-tile tile-glow stagger-item" style={{ '--i': 4 } as React.CSSProperties}>
            <span className="k">MAC 地址</span>
            <span className="v mono">{info?.mac || '—'}</span>
          </div>
          <div className="metric-tile tile-glow stagger-item" style={{ '--i': 5 } as React.CSSProperties}>
            <span className="k">鉴权保护</span>
            <span className={`v ${info?.auth_enabled ? 'tile-on' : 'tile-off'}`}>
              {info?.auth_enabled ? '已开启' : '未开启'}
            </span>
          </div>
        </div>
      </section>

      {/* Quick Maintenance Bento */}
      <section
        className="bento spotlight stagger-item"
        style={{ '--i': 1 } as React.CSSProperties}
        {...opsSpot}
      >
        <div className="eyebrow">快捷操作</div>
        <div className="grid-2" style={{ marginBottom: 10 }}>
          <button type="button" className="btn tactile" onClick={() => void syncNtp()}>
            <Clock size={15} /> 校时 (NTP)
          </button>
          <button type="button" className="btn tactile" onClick={() => void fetchWords()}>
            <BookOpen size={15} /> 单词进度
          </button>
        </div>

        {wordStats && (
          <div
            className="metric-tile tile-glow word-tile stagger-item"
            style={{ '--i': 0 } as React.CSSProperties}
          >
            <span className="k">今日背词 / 连击</span>
            <span className="mono word-val">
              {wordStats.today_reviewed ?? 0} / {wordStats.daily_count ?? 10} · 连击{' '}
              {wordStats.streak_days ?? 0} 天（总 {wordStats.total ?? 0}）
            </span>
          </div>
        )}

        {/* Night Mode Auto-Dim */}
        <div
          className="metric-tile tile-glow night-row stagger-item"
          style={{ '--i': 1 } as React.CSSProperties}
        >
          <div className="night-copy">
            <div className="night-title">
              <Moon size={14} color="var(--text-sub)" />
              <span>夜间护眼</span>
            </div>
            <div className="hint mono">
              23:00–07:00 · {control.night_bright ?? 20}%
            </div>
          </div>
          <button
            type="button"
            role="switch"
            aria-checked={Boolean(control.night_enabled)}
            aria-label="夜间护眼"
            className={`switch ${control.night_enabled ? 'on' : ''}`}
            onClick={async () => {
              try {
                const next = await deviceClient.setControl({
                  night_enabled: !control.night_enabled,
                });
                onControlChange(next);
                notify(
                  next.night_enabled ? '已开启夜间自动护眼' : '已关闭夜间护眼',
                  'ok',
                );
              } catch (e) {
                notify(e instanceof Error ? e.message : '设置失败', 'err');
              }
            }}
          >
            <span className="knob" />
          </button>
        </div>

        <div className="grid-2">
          <a
            href={deviceClient.getBaseUrl()}
            target="_blank"
            rel="noreferrer"
            className="btn tactile"
            style={{ textDecoration: 'none' }}
          >
            <ExternalLink size={15} /> 完整网页后台
          </a>
          <button
            type="button"
            className={`btn danger tactile ${armedReboot ? 'armed' : ''}`}
            onClick={() => void handleReboot()}
          >
            <Power size={15} /> {armedReboot ? '再点一次重启' : '重启设备'}
          </button>
        </div>
      </section>

      {/* WiFi Scanner Bento */}
      <section
        className="bento spotlight stagger-item"
        style={{ '--i': 2 } as React.CSSProperties}
        {...wifiSpot}
      >
        <div className="bento-head">
          <div className="bento-title">
            <Wifi size={15} /> WiFi 配网
          </div>
          <button
            type="button"
            className="btn sm tactile"
            disabled={scanning}
            onClick={() => void scanWifi()}
          >
            {scanning ? (
              <>
                <PrismSpinner size={12} /> 扫描中…
              </>
            ) : (
              '扫描热点'
            )}
          </button>
        </div>

        {aps.length > 0 ? (
          <div className="ap-list">
            {aps.map((ap, i) => (
              <button
                key={`${ap.ssid}-${i}`}
                type="button"
                className={`ap-row stagger-item ${selectedSsid === ap.ssid ? 'selected' : ''}`}
                style={{ '--i': Math.min(i, 6) } as React.CSSProperties}
                aria-pressed={selectedSsid === ap.ssid}
                onClick={() => setSelectedSsid(ap.ssid)}
              >
                <span className="ap-name">{ap.ssid || '(隐藏网络)'}</span>
                <span className="ap-meta">
                  {ap.open && <span className="chip">开放</span>}
                  <span className="ap-bars" data-level={rssiLevel(ap.rssi)} aria-hidden="true">
                    <i />
                    <i />
                    <i />
                  </span>
                  <span className="mono ap-rssi">{ap.rssi} dBm</span>
                </span>
              </button>
            ))}
          </div>
        ) : (
          <p className="hint wifi-empty">
            尚未扫描热点，点右上角「扫描热点」列出附近 WiFi。
          </p>
        )}

        <form className="wifi-form" onSubmit={connectWifi}>
          <input
            className="input"
            value={selectedSsid}
            onChange={(e) => setSelectedSsid(e.target.value)}
            placeholder="输入或点选上方 WiFi 名称 (SSID)"
          />
          <div className="wifi-pass-row">
            <input
              className="input"
              type="password"
              value={wifiPass}
              onChange={(e) => setWifiPass(e.target.value)}
              placeholder="WiFi 密码（开放网络留空）"
            />
            <button type="submit" className="btn primary tactile" disabled={!selectedSsid.trim()}>
              连接
            </button>
          </div>
        </form>
      </section>
    </>
  );
};
