import React, { useState } from 'react';
import { Plus, Trash2, Check, X } from 'lucide-react';
import { DEFAULT_RELAY_URL, DeviceProfile, normalizeBaseUrl } from '../api/device';

interface Props {
  open: boolean;
  profiles: DeviceProfile[];
  activeId: string;
  onClose: () => void;
  onSelect: (id: string) => void;
  onSaveProfile: (profile: DeviceProfile) => void;
  onDeleteProfile: (id: string) => void;
}

export const DeviceSheet: React.FC<Props> = ({
  open,
  profiles,
  activeId,
  onClose,
  onSelect,
  onSaveProfile,
  onDeleteProfile,
}) => {
  const active = profiles.find((p) => p.id === activeId) ?? profiles[0];
  const [name, setName] = useState(active?.name ?? 'ToDoHelper');
  const [baseUrl, setBaseUrl] = useState(active?.baseUrl ?? 'http://todohelper.local');
  const [token, setToken] = useState(active?.token ?? '');
  const [creating, setCreating] = useState(false);

  if (!open) return null;

  const startEdit = (p: DeviceProfile) => {
    setCreating(false);
    setName(p.name);
    setBaseUrl(p.baseUrl);
    setToken(p.token);
    onSelect(p.id);
  };

  const startNew = () => {
    setCreating(true);
    setName('新桌面助手');
    setBaseUrl('http://192.168.1.50');
    setToken('');
  };

  const handleSubmit = (e: React.FormEvent) => {
    e.preventDefault();
    const id = creating ? `dev_${Date.now()}` : active.id;
    onSaveProfile({
      id,
      name: name.trim() || 'ToDoHelper',
      baseUrl: normalizeBaseUrl(baseUrl),
      token: token.trim(),
    });
    setCreating(false);
    onClose();
  };

  return (
    <div className="sheet-backdrop" onClick={onClose}>
      <div className="sheet-panel" onClick={(e) => e.stopPropagation()}>
        <div className="bento-head">
          <div className="bento-title">连接设备管理</div>
          <button type="button" className="btn sm" onClick={onClose}>
            <X size={15} />
          </button>
        </div>

        <div className="eyebrow">已保存设备</div>
        <div style={{ display: 'flex', flexDirection: 'column', gap: 8, marginBottom: 16 }}>
          {profiles.map((p) => (
            <div
              key={p.id}
              style={{
                display: 'flex',
                alignItems: 'center',
                gap: 8,
                padding: '10px 12px',
                borderRadius: 12,
                background: 'var(--surface-alt)',
                border:
                  p.id === activeId && !creating
                    ? '1px solid rgba(244,244,245,.5)'
                    : '1px solid var(--line)',
              }}
            >
              <button
                type="button"
                onClick={() => startEdit(p)}
                style={{
                  flex: 1,
                  background: 'transparent',
                  border: 0,
                  color: 'inherit',
                  textAlign: 'left',
                  cursor: 'pointer',
                  padding: 0,
                }}
              >
                <div style={{ fontWeight: 600, fontSize: 13.5 }}>{p.name}</div>
                <div className="mono" style={{ fontSize: 11.5, color: 'var(--muted)' }}>
                  {p.baseUrl}
                </div>
              </button>
              {p.id === activeId && !creating && <Check size={16} color="var(--success)" />}
              {profiles.length > 1 && (
                <button
                  type="button"
                  className="btn sm danger"
                  onClick={() => onDeleteProfile(p.id)}
                  aria-label="删除设备"
                >
                  <Trash2 size={14} />
                </button>
              )}
            </div>
          ))}
          <button type="button" className="btn sm" onClick={startNew}>
            <Plus size={14} /> 新增局域网设备
          </button>
        </div>

        <form onSubmit={handleSubmit} style={{ display: 'flex', flexDirection: 'column', gap: 10 }}>
          <div className="eyebrow">{creating ? '添加新设备' : '编辑当前设备'}</div>
          <label style={{ display: 'flex', flexDirection: 'column', gap: 5 }}>
            <span style={{ fontSize: 12, color: 'var(--text-sub)' }}>备注名称</span>
            <input
              className="input"
              value={name}
              onChange={(e) => setName(e.target.value)}
              placeholder="例如：书桌 ToDoHelper"
            />
          </label>
          <label style={{ display: 'flex', flexDirection: 'column', gap: 5 }}>
            <span style={{ fontSize: 12, color: 'var(--text-sub)' }}>
              访问地址（支持公网中转 HTTPS 或局域网 HTTP）
            </span>
            <input
              className="input mono"
              value={baseUrl}
              onChange={(e) => setBaseUrl(e.target.value)}
              placeholder="https://relay.example.com 或 http://192.168.1.50"
              required
            />
            <div style={{ display: 'flex', gap: 6 }}>
              <button
                type="button"
                className="btn sm"
                onClick={() => {
                  setName('云端中转 (远程访问)');
                  setBaseUrl(DEFAULT_RELAY_URL);
                }}
              >
                填云端地址
              </button>
              <button
                type="button"
                className="btn sm"
                onClick={() => {
                  setName('局域网直连');
                  setBaseUrl('http://todohelper.local');
                }}
              >
                填局域网地址
              </button>
            </div>
          </label>
          <label style={{ display: 'flex', flexDirection: 'column', gap: 5 }}>
            <span style={{ fontSize: 12, color: 'var(--text-sub)' }}>
              身份令牌 X-Auth-Token（公网中转必填，局域网可留空）
            </span>
            <input
              className="input mono"
              type="password"
              value={token}
              onChange={(e) => setToken(e.target.value)}
              placeholder="输入服务器 CLIENT_TOKEN 或局域网令牌"
            />
          </label>
          <button type="submit" className="btn primary full" style={{ marginTop: 4 }}>
            保存并连接
          </button>
        </form>
      </div>
    </div>
  );
};
