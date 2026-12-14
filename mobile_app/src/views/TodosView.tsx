import React, { useEffect, useMemo, useState } from 'react';
import { createPortal } from 'react-dom';
import {
  Check,
  Plus,
  Search,
  Trash2,
  Edit3,
  X,
  Timer,
  ChevronLeft,
  ChevronRight,
  Calendar as CalendarIcon,
  Monitor,
} from 'lucide-react';
import { TodoItem, TodoRepeat, ScheduleData, deviceClient } from '../api/device';
import { ScheduleSection } from '../components/ScheduleSection';
import { useSpotlight } from '../hooks/useSpotlight';

interface Props {
  todos: TodoItem[];
  schedule: ScheduleData | null;
  onScheduleChange: (next: ScheduleData | null) => void;
  onReload: () => Promise<void>;
  onStartFocus?: (todo: TodoItem) => void;
  onPushCalendar?: () => void;
  notify: (msg: string, kind?: 'ok' | 'err') => void;
}

const PRI_LABELS = ['普通', '重要', '紧急'];
const REPEAT_LABELS: Record<TodoRepeat, string> = {
  none: '不重复',
  daily: '每日',
  weekdays: '工作日',
  weekly: '每周',
};
const WEEKDAYS = ['日', '一', '二', '三', '四', '五', '六'];

function toDateKey(y: number, m: number, d: number): string {
  return `${y}-${String(m).padStart(2, '0')}-${String(d).padStart(2, '0')}`;
}

function dateKeyFromTs(ts?: number): string | null {
  if (!ts || ts <= 0) return null;
  const d = new Date(ts * 1000);
  return toDateKey(d.getFullYear(), d.getMonth() + 1, d.getDate());
}

function dateKeyToUnixNoon(key: string): number {
  if (!key) return 0;
  const parts = key.split('-').map(Number);
  if (parts.length !== 3 || parts.some((n) => Number.isNaN(n))) return 0;
  const d = new Date(parts[0], parts[1] - 1, parts[2], 18, 0, 0);
  return Math.floor(d.getTime() / 1000);
}

export const TodosView: React.FC<Props> = ({
  todos,
  schedule,
  onScheduleChange,
  onReload,
  onStartFocus,
  onPushCalendar,
  notify,
}) => {
  const [subTab, setSubTab] = useState<'todo' | 'schedule'>('todo');
  const now = new Date();
  const todayKey = toDateKey(now.getFullYear(), now.getMonth() + 1, now.getDate());

  const [calYear, setCalYear] = useState(now.getFullYear());
  const [calMonth, setCalMonth] = useState(now.getMonth() + 1);
  const [calMode, setCalMode] = useState<'week' | 'month'>('month');
  const [selectedDate, setSelectedDate] = useState<string | null>(null);

  const [title, setTitle] = useState('');
  const [desc, setDesc] = useState('');
  const [dueDateStr, setDueDateStr] = useState('');
  const [priority, setPriority] = useState(0);
  const [repeat, setRepeat] = useState<TodoRepeat>('none');
  const [showMore, setShowMore] = useState(false);
  const [filter, setFilter] = useState<'all' | 'open' | 'done'>('all');
  const [query, setQuery] = useState('');
  const [busy, setBusy] = useState(false);
  const [armedDelete, setArmedDelete] = useState<number | null>(null);
  const [editing, setEditing] = useState<TodoItem | null>(null);

  // Same modal depth contract as the App-level sheet: the canvas recedes and
  // background scrolling freezes while the edit sheet is open.
  useEffect(() => {
    const root = document.documentElement;
    root.classList.toggle('sheet-lock', Boolean(editing));
    return () => root.classList.remove('sheet-lock');
  }, [editing]);

  const calendarSpot = useSpotlight<HTMLElement>();
  const addSpot = useSpotlight<HTMLElement>();

  const dayMarks = useMemo(() => {
    const map = new Map<string, { open: number; done: number }>();
    for (const t of todos) {
      const k = dateKeyFromTs(t.due_ts);
      if (!k) continue;
      const cur = map.get(k) ?? { open: 0, done: 0 };
      if (t.done) cur.done++;
      else cur.open++;
      map.set(k, cur);
    }
    return map;
  }, [todos]);

  const calendarCells = useMemo(() => {
    const first = new Date(calYear, calMonth - 1, 1);
    const startWday = first.getDay();
    const daysInMonth = new Date(calYear, calMonth, 0).getDate();
    const cells: { key: string; day: number; inMonth: boolean }[] = [];

    for (let i = 0; i < startWday; i++) {
      const d = new Date(calYear, calMonth - 1, -(startWday - 1 - i));
      cells.push({
        key: toDateKey(d.getFullYear(), d.getMonth() + 1, d.getDate()),
        day: d.getDate(),
        inMonth: false,
      });
    }
    for (let d = 1; d <= daysInMonth; d++) {
      cells.push({
        key: toDateKey(calYear, calMonth, d),
        day: d,
        inMonth: true,
      });
    }
    while (cells.length % 7 !== 0) {
      const nextIdx = cells.length - startWday - daysInMonth + 1;
      const d = new Date(calYear, calMonth, nextIdx);
      cells.push({
        key: toDateKey(d.getFullYear(), d.getMonth() + 1, d.getDate()),
        day: d.getDate(),
        inMonth: false,
      });
    }

    if (calMode === 'week') {
      const focusKey = selectedDate ?? todayKey;
      const idx = cells.findIndex((c) => c.key === focusKey);
      const row = idx >= 0 ? Math.floor(idx / 7) : 0;
      return cells.slice(row * 7, row * 7 + 7);
    }
    return cells;
  }, [calYear, calMonth, calMode, selectedDate, todayKey]);

  const shiftMonth = (delta: number) => {
    let m = calMonth + delta;
    let y = calYear;
    while (m < 1) {
      m += 12;
      y--;
    }
    while (m > 12) {
      m -= 12;
      y++;
    }
    setCalYear(y);
    setCalMonth(m);
  };

  const jumpToday = () => {
    const n = new Date();
    setCalYear(n.getFullYear());
    setCalMonth(n.getMonth() + 1);
    setSelectedDate(toDateKey(n.getFullYear(), n.getMonth() + 1, n.getDate()));
  };

  const visible = useMemo(() => {
    const kw = query.trim().toLowerCase();
    return todos.filter((t) => {
      if (filter === 'open' && t.done) return false;
      if (filter === 'done' && !t.done) return false;
      if (selectedDate) {
        const k = dateKeyFromTs(t.due_ts);
        if (k !== selectedDate) return false;
      }
      if (!kw) return true;
      return (
        t.title.toLowerCase().includes(kw) ||
        (t.desc ?? '').toLowerCase().includes(kw)
      );
    });
  }, [todos, filter, query, selectedDate]);

  const openCount = todos.filter((t) => !t.done).length;

  const handleAdd = async (e: React.FormEvent) => {
    e.preventDefault();
    const clean = title.trim();
    if (!clean) return;
    setBusy(true);
    try {
      const effectiveDate = dueDateStr || selectedDate || '';
      await deviceClient.addTodo({
        title: clean,
        desc: desc.trim(),
        due_ts: effectiveDate ? dateKeyToUnixNoon(effectiveDate) : 0,
        priority,
        repeat,
      });
      setTitle('');
      setDesc('');
      setDueDateStr('');
      setPriority(0);
      setRepeat('none');
      setShowMore(false);
      await onReload();
      notify(effectiveDate ? `已添加至 ${effectiveDate}` : '已添加待办', 'ok');
    } catch (err) {
      notify(err instanceof Error ? err.message : '添加失败', 'err');
    } finally {
      setBusy(false);
    }
  };

  const handleToggle = async (item: TodoItem) => {
    try {
      await deviceClient.toggleTodo(item.id, !item.done);
      await onReload();
    } catch (err) {
      notify(err instanceof Error ? err.message : '状态切换失败', 'err');
    }
  };

  const handleDelete = async (id: number) => {
    if (armedDelete !== id) {
      setArmedDelete(id);
      window.setTimeout(() => {
        setArmedDelete((cur) => (cur === id ? null : cur));
      }, 3000);
      return;
    }
    setArmedDelete(null);
    try {
      await deviceClient.deleteTodo(id);
      await onReload();
      notify('已删除待办', 'ok');
    } catch (err) {
      notify(err instanceof Error ? err.message : '删除失败', 'err');
    }
  };

  const handleSaveEdit = async (e: React.FormEvent) => {
    e.preventDefault();
    if (!editing || !editing.title.trim()) return;
    try {
      await deviceClient.updateTodo(editing.id, {
        title: editing.title.trim(),
        desc: (editing.desc ?? '').trim(),
        due_ts: editing.due_ts ?? 0,
        done: editing.done,
        priority: editing.priority,
        repeat: editing.repeat ?? 'none',
      });
      setEditing(null);
      await onReload();
      notify('已更新待办', 'ok');
    } catch (err) {
      notify(err instanceof Error ? err.message : '更新失败', 'err');
    }
  };

  // Presentation-only copy for the empty state (same conditions as before).
  const emptyTitle = selectedDate
    ? `${selectedDate} 暂无到期待办`
    : todos.length === 0
      ? '暂无待办，添加第一条吧'
      : '没有匹配的待办';
  const emptyHint = selectedDate
    ? '换个日期，或点按「查看全部」回到全量日程'
    : todos.length === 0
      ? '在上方输入标题即可同步到桌面屏幕'
      : '试试调整筛选条件或搜索关键词';

  return (
    <>
      <div
        className="seg"
        style={
          {
            '--seg-count': 2,
            '--seg-idx': subTab === 'todo' ? 0 : 1,
            marginBottom: 12,
          } as React.CSSProperties
        }
      >
        <button
          type="button"
          className={subTab === 'todo' ? 'active' : ''}
          onClick={() => setSubTab('todo')}
        >
          待办日历
        </button>
        <button
          type="button"
          className={subTab === 'schedule' ? 'active' : ''}
          onClick={() => setSubTab('schedule')}
        >
          课程表{schedule && schedule.items.length > 0 ? ` (${schedule.items.length})` : ''}
        </button>
      </div>

      {subTab === 'schedule' ? (
        <ScheduleSection
          schedule={schedule}
          onScheduleChange={onScheduleChange}
          onPushCalendar={onPushCalendar}
          notify={notify}
        />
      ) : (
        <>
          {/* Editorial Interactive Calendar Bento */}
          <section
            className="bento calendar-hero stagger-item"
            style={{ '--i': 0 } as React.CSSProperties}
            {...calendarSpot}
          >
        <div className="bento-head cal-toolbar" style={{ marginBottom: 10 }}>
          <div className="cal-nav">
            <button
              type="button"
              className="btn sm icon-only"
              onClick={() => shiftMonth(-1)}
              aria-label="上个月"
            >
              <ChevronLeft size={14} />
            </button>
            <span className="mono cal-month">
              {calYear}年{String(calMonth).padStart(2, '0')}月
            </span>
            <button
              type="button"
              className="btn sm icon-only"
              onClick={() => shiftMonth(1)}
              aria-label="下个月"
            >
              <ChevronRight size={14} />
            </button>
          </div>

          <div className="cal-actions">
            <button type="button" className="btn sm" onClick={jumpToday}>
              今天
            </button>
            <button
              type="button"
              className="btn sm"
              onClick={() => setCalMode((m) => (m === 'month' ? 'week' : 'month'))}
            >
              {calMode === 'month' ? '收起' : '展开'}
            </button>
            {onPushCalendar && (
              <button
                type="button"
                className="btn sm icon-only"
                onClick={onPushCalendar}
                title="桌面屏打开日历"
                aria-label="桌面屏打开日历"
              >
                <Monitor size={13} />
              </button>
            )}
          </div>
        </div>

        <div className="cal-weekdays">
          {WEEKDAYS.map((w, idx) => (
            <div key={w} className={`cal-weekday ${idx === 0 || idx === 6 ? 'wk' : ''}`}>
              {w}
            </div>
          ))}
        </div>

        <div className="cal-grid" key={`${calYear}-${calMonth}`}>
          {calendarCells.map((cell) => {
            const mark = dayMarks.get(cell.key);
            const isToday = cell.key === todayKey;
            const isSelected = cell.key === selectedDate;
            const dotCls =
              mark && mark.open > 0 ? 'open' : mark && mark.done > 0 ? 'done' : '';
            return (
              <button
                key={cell.key}
                type="button"
                className={`cal-cell ${!cell.inMonth ? 'outside' : ''} ${isToday ? 'today' : ''} ${isSelected ? 'selected' : ''}`}
                onClick={() =>
                  setSelectedDate((cur) => (cur === cell.key ? null : cell.key))
                }
              >
                <span>{cell.day}</span>
                {dotCls ? <span className={`cal-dot ${dotCls}`} /> : <span style={{ height: 5 }} />}
              </button>
            );
          })}
        </div>

        {selectedDate && (
          <div className="cal-selected-bar">
            <span className="cal-selected-label">
              <CalendarIcon size={13} color="var(--accent)" />
              <span>
                正在查看 <strong className="mono">{selectedDate}</strong> 日程
              </span>
            </span>
            <button
              type="button"
              className="btn sm"
              onClick={() => setSelectedDate(null)}
            >
              查看全部
            </button>
          </div>
        )}
      </section>

      {/* Quick Add Bento */}
      <form
        className="bento quick-add stagger-item"
        onSubmit={handleAdd}
        style={{ '--i': 1 } as React.CSSProperties}
        {...addSpot}
      >
        <div className="quick-add-row">
          <input
            className="input"
            value={title}
            onChange={(e) => setTitle(e.target.value)}
            maxLength={127}
            placeholder={
              selectedDate
                ? `为 ${selectedDate} 新增日程待办…`
                : '新增待办，实时同步到桌面屏幕…'
            }
          />
          <button type="submit" className="btn primary" disabled={busy || !title.trim()}>
            <Plus size={16} /> 添加
          </button>
        </div>

        <button
          type="button"
          className="quick-add-toggle"
          aria-expanded={showMore}
          onClick={() => setShowMore((v) => !v)}
        >
          {showMore ? '－ 收起日期、备注与优先级' : '＋ 设置日期、备注与优先级'}
        </button>

        {showMore && (
          <div className="expand-block">
            <input
              type="date"
              className="input"
              value={dueDateStr || selectedDate || ''}
              onChange={(e) => setDueDateStr(e.target.value)}
            />
            <textarea
              className="textarea"
              value={desc}
              onChange={(e) => setDesc(e.target.value)}
              maxLength={255}
              placeholder="备注说明（可选）"
            />
            <div
              className="seg"
              style={{ '--seg-count': 3, '--seg-idx': priority } as React.CSSProperties}
            >
              {PRI_LABELS.map((lbl, idx) => (
                <button
                  key={lbl}
                  type="button"
                  className={priority === idx ? 'active' : ''}
                  onClick={() => setPriority(idx)}
                >
                  {lbl}
                </button>
              ))}
            </div>
            <div className="grid-4">
              {(['none', 'daily', 'weekdays', 'weekly'] as TodoRepeat[]).map((r) => (
                <button
                  key={r}
                  type="button"
                  className={`pad-btn compact ${repeat === r ? 'active' : ''}`}
                  onClick={() => setRepeat(r)}
                >
                  {REPEAT_LABELS[r]}
                </button>
              ))}
            </div>
          </div>
        )}
      </form>

      {/* Filter & Search */}
      <div
        className="filter-bar stagger-item"
        style={{ '--i': 2 } as React.CSSProperties}
      >
        <div
          className="seg seg-filters"
          style={
            {
              '--seg-count': 3,
              '--seg-idx': filter === 'all' ? 0 : filter === 'open' ? 1 : 2,
            } as React.CSSProperties
          }
        >
          <button
            type="button"
            className={filter === 'all' ? 'active' : ''}
            onClick={() => setFilter('all')}
          >
            全部 ({todos.length})
          </button>
          <button
            type="button"
            className={filter === 'open' ? 'active' : ''}
            onClick={() => setFilter('open')}
          >
            未完成 ({openCount})
          </button>
          <button
            type="button"
            className={filter === 'done' ? 'active' : ''}
            onClick={() => setFilter('done')}
          >
            已完成 ({todos.length - openCount})
          </button>
        </div>

        <div style={{ position: 'relative' }}>
          <Search
            size={15}
            color="var(--muted)"
            style={{ position: 'absolute', left: 13, top: '50%', transform: 'translateY(-50%)' }}
          />
          <input
            className="input"
            style={{ paddingLeft: 36 }}
            value={query}
            onChange={(e) => setQuery(e.target.value)}
            placeholder="搜索标题或备注…"
          />
        </div>
      </div>

      {/* Todo List */}
      {visible.length === 0 ? (
        <div
          className="bento empty-state stagger-item"
          style={{ '--i': 3 } as React.CSSProperties}
        >
          <div className="empty-glyph" aria-hidden="true">
            <CalendarIcon size={20} strokeWidth={1.6} />
          </div>
          <div className="empty-title">{emptyTitle}</div>
          <div className="hint empty-hint">{emptyHint}</div>
        </div>
      ) : (
        <div className="todo-list">
          {visible.map((t, idx) => {
            const dk = dateKeyFromTs(t.due_ts);
            return (
              <div
                key={t.id}
                className={`todo-item stagger-item ${t.done ? 'done' : ''}`}
                style={{ '--i': Math.min(idx, 6) } as React.CSSProperties}
              >
                <button
                  type="button"
                  className={`check-circle ${t.done ? 'checked' : ''}`}
                  onClick={() => void handleToggle(t)}
                  aria-label={t.done ? '标记未完成' : '标记已完成'}
                >
                  {t.done && <Check size={13} strokeWidth={3} />}
                </button>

                <div className="todo-main">
                  <div className={`todo-title ${t.done ? 'done' : ''}`}>{t.title}</div>
                  {t.desc && <div className="todo-desc">{t.desc}</div>}
                  {(dk || t.priority > 0 || (t.repeat && t.repeat !== 'none')) && (
                    <div className="todo-meta">
                      {dk && <span className="chip mono">{dk.slice(5)}</span>}
                      {t.priority > 0 && (
                        <span className={`chip pri-${t.priority}`}>
                          {PRI_LABELS[t.priority] ?? '普通'}
                        </span>
                      )}
                      {t.repeat && t.repeat !== 'none' && (
                        <span className="chip">循环 · {REPEAT_LABELS[t.repeat]}</span>
                      )}
                    </div>
                  )}
                </div>

                <div className="todo-actions">
                  {!t.done && onStartFocus && (
                    <button
                      type="button"
                      className="btn sm icon-only"
                      onClick={() => onStartFocus(t)}
                      aria-label="开启专注"
                    >
                      <Timer size={13} />
                    </button>
                  )}
                  <button
                    type="button"
                    className="btn sm icon-only"
                    onClick={() => setEditing({ ...t })}
                    aria-label="编辑"
                  >
                    <Edit3 size={13} />
                  </button>
                  <button
                    type="button"
                    className={`btn sm danger ${armedDelete === t.id ? 'armed' : 'icon-only'}`}
                    onClick={() => void handleDelete(t.id)}
                    aria-label="删除"
                  >
                    {armedDelete === t.id ? '确认' : <Trash2 size={13} />}
                  </button>
                </div>
              </div>
            );
          })}
        </div>
      )}

      {/* Edit Bottom Sheet — portaled so the depth transform never captures it */}
      {editing &&
        createPortal(
          <div className="sheet-backdrop" onClick={() => setEditing(null)}>
            <form
            className="sheet-panel"
            onClick={(e) => e.stopPropagation()}
            onSubmit={handleSaveEdit}
            style={{ display: 'flex', flexDirection: 'column', gap: 10 }}
          >
            <div className="sheet-grabber" aria-hidden="true" />
            <div className="bento-head">
              <div className="bento-title">
                编辑日程 <span className="mono">#{editing.id}</span>
              </div>
              <button type="button" className="btn sm icon-only" onClick={() => setEditing(null)}>
                <X size={15} />
              </button>
            </div>
            <input
              className="input"
              value={editing.title}
              onChange={(e) => setEditing({ ...editing, title: e.target.value })}
              maxLength={127}
              required
            />
            <input
              type="date"
              className="input"
              value={dateKeyFromTs(editing.due_ts) ?? ''}
              onChange={(e) =>
                setEditing({
                  ...editing,
                  due_ts: e.target.value ? dateKeyToUnixNoon(e.target.value) : 0,
                })
              }
            />
            <textarea
              className="textarea"
              value={editing.desc ?? ''}
              onChange={(e) => setEditing({ ...editing, desc: e.target.value })}
              maxLength={255}
              placeholder="备注说明"
            />
            <div
              className="seg"
              style={
                {
                  '--seg-count': 3,
                  '--seg-idx': editing.priority,
                } as React.CSSProperties
              }
            >
              {PRI_LABELS.map((lbl, idx) => (
                <button
                  key={lbl}
                  type="button"
                  className={editing.priority === idx ? 'active' : ''}
                  onClick={() => setEditing({ ...editing, priority: idx })}
                >
                  {lbl}
                </button>
              ))}
            </div>
            <div className="grid-4">
              {(['none', 'daily', 'weekdays', 'weekly'] as TodoRepeat[]).map((r) => (
                <button
                  key={r}
                  type="button"
                  className={`pad-btn compact ${(editing.repeat ?? 'none') === r ? 'active' : ''}`}
                  onClick={() => setEditing({ ...editing, repeat: r })}
                >
                  {REPEAT_LABELS[r]}
                </button>
              ))}
            </div>
            <button type="submit" className="btn primary full" style={{ marginTop: 4 }}>
              保存修改
            </button>
            </form>
          </div>,
          document.body,
        )}
        </>
      )}
    </>
  );
};
