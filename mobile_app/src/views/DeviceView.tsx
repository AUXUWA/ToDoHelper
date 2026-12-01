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
} from 'lucide-react';
import {
  DeviceControlState,
  DeviceInfo,
  DeviceStatus,
  WifiAp,
  WordStats,
  deviceClient,
  formatBytes,
} from '../api/device';

interface Props {
  info: DeviceInfo | null;
  status: DeviceStatus | null;
  control: DeviceControlState;
  onControlChange: (next: DeviceControlState) => void;
  onRefresh: () => Promise<void>;
  notify: (msg: string, kind?: 'ok' | 'err') => void;
}

export const DeviceView: React.FC<Props> = ({
  info,
  status,
  control,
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
      {/* Hardware Telemetry Bento */}
      <section className="bento">
        <div className="bento-head">
          <div className="bento-title">
            <Cpu size={15} /> 设备遥测
          </div>
          <button type="button" className="btn sm" onClick={() => void onRefresh()}>
            <RefreshCw size={13} /> 刷新
          </button>
        </div>
        <div className="grid-2">
          <div className="metric-tile">
            <span className="k">型号 / 固件</span>
            <span className="v mono">
              {info ? `${info.version}` : '—'}
            </span>
          </div>
          <div className="metric-tile">
            <span className="k">局域网 IP</span>
            <span className="v mono">{status?.ip || info?.ip || '—'}</span>
          </div>
          <div className="metric-tile">
            <span className="k">可用 PSRAM</span>
            <span className="v mono">
              {status ? formatBytes(status.free_psram) : '—'}
            </span>
          </div>
          <div className="metric-tile">
            <span className="k">存储介质</span>
            <span className="v mono">
              {info ? (info.sd_available ? 'SD 卡' : 'LittleFS') : '—'}
            </span>
          </div>
          <div className="metric-tile">
            <span className="k">MAC 地址</span>
            <span className="v mono">{info?.mac || '—'}</span>
          </div>
          <div className="metric-tile">
            <span className="k">鉴权保护</span>
            <span className="v">{info?.auth_enabled ? '已开启' : '未开启'}</span>
          </div>
        </div>
      </section>

      {/* Quick Maintenance Bento */}
      <section className="bento">
        <div className="eyebrow">快捷操作</div>
        <div className="grid-2" style={{ marginBottom: 10 }}>
          <button type="button" className="btn" onClick={() => void syncNtp()}>
            <Clock size={15} /> 校时 (NTP)
          </button>
          <button type="button" className="btn" onClick={() => void fetchWords()}>
            <BookOpen size={15} /> 单词进度
          </button>
        </div>

        {wordStats && (
          <div
            className="metric-tile"
            style={{ marginBottom: 10, display: 'flex', justifyContent: 'space-between', gap: 8 }}
          >
            <span className="k">今日背词 / 连击</span>
            <span className="mono" style={{ fontWeight: 600 }}>
              {wordStats.today_reviewed ?? 0} / {wordStats.daily_count ?? 10} · 连击{' '}
              {wordStats.streak_days ?? 0} 天（总 {wordStats.total ?? 0}）
            </span>
          </div>
        )}

        {/* Night Mode Auto-Dim */}
        <div
          className="metric-tile"
          style={{
            marginBottom: 10,
            display: 'flex',
            alignItems: 'center',
            justifyContent: 'space-between',
            gap: 8,
          }}
        >
          <div style={{ display: 'flex', alignItems: 'center', gap: 7 }}>
            <Moon size={14} color="var(--text-sub)" />
            <span style={{ fontSize: 13 }}>
              夜间护眼（23:00–07:00 · {control.night_bright ?? 20}%）
            </span>
          </div>
          <button
            type="button"
            className={`btn sm ${control.night_enabled ? 'primary' : ''}`}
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
            {control.night_enabled ? '已开启' : '未开启'}
          </button>
        </div>

        <div className="grid-2">
          <a
            href={deviceClient.getBaseUrl()}
            target="_blank"
            rel="noreferrer"
            className="btn"
            style={{ textDecoration: 'none' }}
          >
            <ExternalLink size={15} /> 完整网页后台
          </a>
          <button
            type="button"
            className={`btn danger ${armedReboot ? 'armed' : ''}`}
            onClick={() => void handleReboot()}
          >
            <Power size={15} /> {armedReboot ? '再点一次重启' : '重启设备'}
          </button>
        </div>
      </section>

      {/* WiFi Scanner Bento */}
      <section className="bento">
        <div className="bento-head">
          <div className="bento-title">
            <Wifi size={15} /> WiFi 配网
          </div>
          <button
            type="button"
            className="btn sm"
            disabled={scanning}
            onClick={() => void scanWifi()}
          >
            {scanning ? '扫描中…' : '扫描热点'}
          </button>
        </div>

        {aps.length > 0 && (
          <div style={{ display: 'flex', flexDirection: 'column', gap: 6, marginBottom: 10, maxHeight: 200, overflowY: 'auto' }}>
            {aps.map((ap, i) => (
              <button
                key={`${ap.ssid}-${i}`}
                type="button"
                onClick={() => setSelectedSsid(ap.ssid)}
                style={{
                  display: 'flex',
                  alignItems: 'center',
                  justifyContent: 'space-between',
                  padding: '9px 11px',
                  borderRadius: 10,
                  background: 'var(--surface-alt)',
                  border:
                    selectedSsid === ap.ssid
                      ? '1px solid rgba(244,244,245,.5)'
                      : '1px solid var(--line)',
                  color: 'inherit',
                  cursor: 'pointer',
                  font: 'inherit',
                }}
              >
                <span style={{ fontWeight: 500, fontSize: 13 }}>{ap.ssid || '(隐藏网络)'}</span>
                <span className="mono" style={{ fontSize: 11.5, color: 'var(--muted)' }}>
                  {ap.rssi} dBm
                </span>
              </button>
            ))}
          </div>
        )}

        <form onSubmit={connectWifi} style={{ display: 'flex', flexDirection: 'column', gap: 8 }}>
          <input
            className="input"
            value={selectedSsid}
            onChange={(e) => setSelectedSsid(e.target.value)}
            placeholder="输入或点选上方 WiFi 名称 (SSID)"
          />
          <div style={{ display: 'flex', gap: 8 }}>
            <input
              className="input"
              type="password"
              value={wifiPass}
              onChange={(e) => setWifiPass(e.target.value)}
              placeholder="WiFi 密码（开放网络留空）"
            />
            <button type="submit" className="btn primary" disabled={!selectedSsid.trim()}>
              连接
            </button>
          </div>
        </form>
      </section>
    </>
  );
};
