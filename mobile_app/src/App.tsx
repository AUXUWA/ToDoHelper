import { useCallback, useEffect, useRef, useState } from 'react';
import {
  SlidersHorizontal,
  CalendarDays,
  BookOpen,
  Mic,
  Cpu,
  ChevronDown,
} from 'lucide-react';
import {
  ApiError,
  DeviceControlState,
  DeviceInfo,
  DeviceProfile,
  DeviceStatus,
  FocusState,
  TodoItem,
  WeatherData,
  deviceClient,
  loadActiveProfileId,
  loadProfiles,
  saveActiveProfileId,
  saveProfiles,
} from './api/device';
import { DeviceSheet } from './components/DeviceSheet';
import { RemoteView } from './views/RemoteView';
import { TodosView } from './views/TodosView';
import { WordsView } from './views/WordsView';
import { AiVoiceView } from './views/AiVoiceView';
import { DeviceView } from './views/DeviceView';

type TabId = 'remote' | 'todo' | 'words' | 'ai' | 'device';

export default function App() {
  const [profiles, setProfiles] = useState<DeviceProfile[]>(() => loadProfiles());
  const [activeId, setActiveId] = useState<string>(() =>
    loadActiveProfileId(loadProfiles()),
  );
  const activeProfile =
    profiles.find((p) => p.id === activeId) ?? profiles[0];

  const [tab, setTab] = useState<TabId>('remote');
  const [sheetOpen, setSheetOpen] = useState(false);

  const [linkState, setLinkState] = useState<'connecting' | 'ok' | 'auth' | 'err'>(
    'connecting',
  );
  const [info, setInfo] = useState<DeviceInfo | null>(null);
  const [status, setStatus] = useState<DeviceStatus | null>(null);
  const [control, setControl] = useState<DeviceControlState>({
    page: 'home',
    page_id: 1,
    brightness: 100,
    idle: false,
    idle_timeout: 30,
    idle_bright: 100,
    night_enabled: false,
    night_bright: 20,
  });
  const [focus, setFocus] = useState<FocusState>({
    state: 'idle',
    phase: 'work',
    total_sec: 1500,
    remaining_sec: 1500,
    work_min: 25,
    break_min: 5,
    todo_id: 0,
    label: '专注时光',
    today_sessions: 0,
    today_minutes: 0,
    total_sessions: 0,
  });
  const [todos, setTodos] = useState<TodoItem[]>([]);
  const [weather, setWeather] = useState<WeatherData | null>(null);
  const [wordSyncTick, setWordSyncTick] = useState(0);

  const [toast, setToast] = useState<{ msg: string; kind?: 'ok' | 'err' } | null>(
    null,
  );
  const toastTimer = useRef<number>(0);

  const notify = useCallback((msg: string, kind?: 'ok' | 'err') => {
    setToast({ msg, kind });
    window.clearTimeout(toastTimer.current);
    toastTimer.current = window.setTimeout(() => setToast(null), 2600);
  }, []);

  const reloadTodos = useCallback(async () => {
    const res = await deviceClient.getTodos();
    setTodos(Array.isArray(res?.items) ? res.items : []);
  }, []);

  const syncAll = useCallback(async () => {
    setLinkState('connecting');
    try {
      const [dInfo, dStatus] = await Promise.all([
        deviceClient.getInfo(),
        deviceClient.getStatus(),
      ]);
      setInfo(dInfo);
      setStatus(dStatus);
      setLinkState('ok');

      try {
        const ctrl = await deviceClient.getControl();
        setControl(ctrl);
      } catch (e) {
        if (e instanceof ApiError && e.kind === 'auth') {
          setLinkState('auth');
          return;
        }
      }

      try {
        await reloadTodos();
      } catch (e) {
        if (e instanceof ApiError && e.kind === 'auth') {
          setLinkState('auth');
          return;
        }
      }

      try {
        const w = await deviceClient.getWeather();
        setWeather(w);
      } catch {
        /* optional */
      }

      try {
        const fc = await deviceClient.getFocus();
        setFocus(fc);
      } catch {
        /* optional */
      }
    } catch (e) {
      if (e instanceof ApiError && e.kind === 'auth') {
        setLinkState('auth');
      } else {
        setLinkState('err');
      }
    }
  }, [reloadTodos]);

  useEffect(() => {
    if (!activeProfile) return;
    deviceClient.configure(activeProfile.baseUrl, activeProfile.token);
    void syncAll();

    const stopSse = deviceClient.subscribeEvents({
      onEvent: (name) => {
        if (name === 'todo_due') {
          notify('设备有待办到期提醒！', 'ok');
          void reloadTodos();
        } else if (name === 'focus_done') {
          notify('番茄专注阶段完成！', 'ok');
          void deviceClient.getFocus().then(setFocus).catch(() => {});
        } else if (name === 'focus_changed') {
          void deviceClient.getFocus().then(setFocus).catch(() => {});
        } else if (name.startsWith('todo_') || name.startsWith('sync_')) {
          void reloadTodos();
        } else if (name === 'weather_changed') {
          void deviceClient.getWeather().then(setWeather).catch(() => {});
        } else if (name === 'word_updated' || name === 'word_reviewed') {
          setWordSyncTick((n) => n + 1);
        }
      },
    });

    const tick = window.setInterval(() => {
      setFocus((prev) =>
        prev.state === 'running' && prev.remaining_sec > 0
          ? { ...prev, remaining_sec: prev.remaining_sec - 1 }
          : prev,
      );
    }, 1000);

    const poll = window.setInterval(() => {
      if (document.hidden) return;
      void deviceClient.getStatus().then(setStatus).catch(() => {});
    }, 25000);

    return () => {
      stopSse();
      window.clearInterval(tick);
      window.clearInterval(poll);
    };
  }, [activeProfile, syncAll, reloadTodos, notify]);

  const handleSaveProfile = (next: DeviceProfile) => {
    setProfiles((prev) => {
      const exists = prev.some((p) => p.id === next.id);
      const updated = exists
        ? prev.map((p) => (p.id === next.id ? next : p))
        : [...prev, next];
      saveProfiles(updated);
      return updated;
    });
    setActiveId(next.id);
    saveActiveProfileId(next.id);
    notify(`已切换到 ${next.name}`, 'ok');
  };

  const handleDeleteProfile = (id: string) => {
    setProfiles((prev) => {
      const updated = prev.filter((p) => p.id !== id);
      saveProfiles(updated);
      if (activeId === id && updated[0]) {
        setActiveId(updated[0].id);
        saveActiveProfileId(updated[0].id);
      }
      return updated;
    });
  };

  const statusMeta =
    linkState === 'ok'
      ? { cls: 'ok', text: '在线' }
      : linkState === 'auth'
        ? { cls: 'warn', text: '需令牌' }
        : linkState === 'connecting'
          ? { cls: 'warn', text: '连接中' }
          : { cls: 'err', text: '离线' };

  return (
    <div className="app-shell">
      {/* Seamless Edge-to-Edge Frosted Header */}
      <header className="app-header">
        <button
          type="button"
          className="header-device"
          onClick={() => setSheetOpen(true)}
        >
          <span className="brand-mark" aria-hidden="true">
            <svg viewBox="0 0 32 32" width="19" height="19" fill="none">
              <circle cx="11" cy="16" r="4.3" stroke="#f4f4f5" strokeWidth="2.1" />
              <circle cx="11.5" cy="16" r="1.4" fill="#f4f4f5" />
              <circle cx="21" cy="16" r="4.3" stroke="#f4f4f5" strokeWidth="2.1" />
              <circle cx="21.5" cy="16" r="1.4" fill="#f4f4f5" />
            </svg>
          </span>
          <div className="header-meta">
            <div className="header-title">
              <span>{activeProfile?.name || 'ToDoHelper'}</span>
              <ChevronDown size={13} color="var(--muted)" />
            </div>
            <div className="header-sub">{activeProfile?.baseUrl}</div>
          </div>
        </button>

        <button
          type="button"
          className={`status-pill ${statusMeta.cls}`}
          onClick={() => (linkState === 'ok' ? void syncAll() : setSheetOpen(true))}
        >
          <span className="dot" />
          <span>{statusMeta.text}</span>
        </button>
      </header>

      {/* Main Content */}
      <main className="app-main">
        {linkState === 'err' && (
          <div
            className="bento"
            style={{
              borderColor: 'rgba(248,113,113,.35)',
              background: 'rgba(248,113,113,.07)',
              display: 'flex',
              alignItems: 'center',
              justifyContent: 'space-between',
              gap: 10,
            }}
          >
            <div style={{ fontSize: 12.5, color: '#fecaca' }}>
              无法连接 {activeProfile?.baseUrl}，请检查网络或中转配置。
            </div>
            <button
              type="button"
              className="btn sm"
              onClick={() => setSheetOpen(true)}
            >
              配置连接
            </button>
          </div>
        )}

        {linkState === 'auth' && (
          <div
            className="bento"
            style={{
              borderColor: 'rgba(251,191,36,.35)',
              background: 'rgba(251,191,36,.07)',
              display: 'flex',
              alignItems: 'center',
              justifyContent: 'space-between',
              gap: 10,
            }}
          >
            <div style={{ fontSize: 12.5, color: '#fde68a' }}>
              访问需要鉴权令牌（X-Auth-Token）。
            </div>
            <button
              type="button"
              className="btn sm primary"
              onClick={() => setSheetOpen(true)}
            >
              填入令牌
            </button>
          </div>
        )}

        {tab === 'remote' && (
          <RemoteView
            control={control}
            focus={focus}
            status={status}
            weather={weather}
            todos={todos}
            onControlChange={setControl}
            onFocusChange={setFocus}
            onWeatherChange={setWeather}
            onOpenCalendar={() => setTab('todo')}
            notify={notify}
          />
        )}

        {tab === 'todo' && (
          <TodosView
            todos={todos}
            onReload={reloadTodos}
            onPushCalendar={async () => {
              try {
                const next = await deviceClient.setControl({ page: 'calendar' });
                setControl(next);
                notify('桌面屏幕已切至日历页', 'ok');
              } catch (e) {
                notify(e instanceof Error ? e.message : '切屏失败', 'err');
              }
            }}
            onStartFocus={async (t) => {
              try {
                const next = await deviceClient.startFocus({
                  minutes: 25,
                  todo_id: t.id,
                  label: t.title,
                });
                setFocus(next);
                await deviceClient.setControl({ page: 'focus' });
                setTab('remote');
                notify(`已对「${t.title}」开启 25 分钟专注`, 'ok');
              } catch (e) {
                notify(e instanceof Error ? e.message : '启动专注失败', 'err');
              }
            }}
            notify={notify}
          />
        )}

        {tab === 'words' && (
          <WordsView
            online={linkState === 'ok'}
            syncTick={wordSyncTick}
            notify={notify}
          />
        )}

        {tab === 'ai' && <AiVoiceView notify={notify} />}

        {tab === 'device' && (
          <DeviceView
            info={info}
            status={status}
            control={control}
            onControlChange={setControl}
            onRefresh={syncAll}
            notify={notify}
          />
        )}
      </main>

      {/* Floating Translucent Glass Pill Dock */}
      <nav className="tabbar" aria-label="主导航">
        <button
          type="button"
          className={tab === 'remote' ? 'active' : ''}
          onClick={() => setTab('remote')}
        >
          <SlidersHorizontal size={19} strokeWidth={1.8} />
          <span>遥控</span>
        </button>
        <button
          type="button"
          className={tab === 'todo' ? 'active' : ''}
          onClick={() => setTab('todo')}
        >
          <CalendarDays size={19} strokeWidth={1.8} />
          <span>日程</span>
        </button>
        <button
          type="button"
          className={tab === 'words' ? 'active' : ''}
          onClick={() => setTab('words')}
        >
          <BookOpen size={19} strokeWidth={1.8} />
          <span>词库</span>
        </button>
        <button
          type="button"
          className={tab === 'ai' ? 'active' : ''}
          onClick={() => setTab('ai')}
        >
          <Mic size={19} strokeWidth={1.8} />
          <span>AI</span>
        </button>
        <button
          type="button"
          className={tab === 'device' ? 'active' : ''}
          onClick={() => setTab('device')}
        >
          <Cpu size={19} strokeWidth={1.8} />
          <span>设备</span>
        </button>
      </nav>

      {/* Device Profile Switcher Sheet */}
      <DeviceSheet
        open={sheetOpen}
        profiles={profiles}
        activeId={activeId}
        onSelect={(id) => {
          setActiveId(id);
          saveActiveProfileId(id);
          setSheetOpen(false);
        }}
        onSaveProfile={handleSaveProfile}
        onDeleteProfile={handleDeleteProfile}
        onClose={() => setSheetOpen(false)}
      />

      {toast && <div className={`toast ${toast.kind ?? ''}`}>{toast.msg}</div>}
    </div>
  );
}
