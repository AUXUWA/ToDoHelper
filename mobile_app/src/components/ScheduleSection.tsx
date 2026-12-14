import React, { useEffect, useMemo, useRef, useState } from 'react';
import { createPortal } from 'react-dom';
import { Calendar, ChevronLeft, ChevronRight, Plus, Upload, Download, Trash2, Monitor, Clock, MapPin, User, X } from 'lucide-react';
import { deviceClient, ScheduleData, ScheduleItem } from '../api/device';
import {
  calcScheduleWeek,
  createEmptySchedule,
  DEFAULT_SCHEDULE_NODES,
  hashCourseColor,
  isItemActiveInWeek,
  parseHhMmToMin,
  parseScheduleText,
  resolveItemTimeRange,
  SCHEDULE_PALETTE,
  WEEKDAY_SHORT,
} from '../lib/wakeupParser';

interface Props {
  schedule: ScheduleData | null;
  onScheduleChange: (next: ScheduleData | null) => void;
  onPushCalendar?: () => void;
  notify: (msg: string, kind?: 'ok' | 'err') => void;
}

type SchedSubView = 'week' | 'today';

const WEEK_TYPE_LABELS = ['全周', '单周', '双周'] as const;

export const ScheduleSection: React.FC<Props> = ({
  schedule,
  onScheduleChange,
  onPushCalendar,
  notify,
}) => {
  const data = useMemo<ScheduleData>(
    () => (schedule && schedule.nodes && schedule.nodes.length > 0 ? schedule : createEmptySchedule()),
    [schedule],
  );

  const now = new Date();
  const todayDow = now.getDay() === 0 ? 7 : now.getDay(); // 1..7
  const nowMinutes = now.getHours() * 60 + now.getMinutes();

  const currentWeek = useMemo(
    () =>
      data.current_week && data.current_week > 0
        ? data.current_week
        : calcScheduleWeek(data.start_date, data.max_week),
    [data.current_week, data.start_date, data.max_week],
  );

  const [view, setView] = useState<SchedSubView>('week');
  const [viewWeek, setViewWeek] = useState<number>(() => (currentWeek > 0 ? currentWeek : 1));
  const userTouchedWeekRef = useRef(false);
  const [selectedDay, setSelectedDay] = useState<number>(todayDow);
  const [saving, setSaving] = useState(false);

  useEffect(() => {
    if (!userTouchedWeekRef.current && currentWeek > 0) {
      setViewWeek(currentWeek);
    }
  }, [currentWeek]);

  // Selected course detail modal
  const [detailItem, setDetailItem] = useState<ScheduleItem | null>(null);

  // Import panel / preview state
  const [importOpen, setImportOpen] = useState(false);
  const [importText, setImportText] = useState('');
  const [previewData, setPreviewData] = useState<ScheduleData | null>(null);
  const fileRef = useRef<HTMLInputElement | null>(null);

  // Term settings editor state
  const [termEditOpen, setTermEditOpen] = useState(false);
  const [termName, setTermName] = useState(data.term_name);
  const [startDate, setStartDate] = useState(data.start_date);
  const [maxWeek, setMaxWeek] = useState(data.max_week);
  const [showWeekend, setShowWeekend] = useState(data.show_weekend);

  // Manual add course modal
  const [addOpen, setAddOpen] = useState(false);
  const [newName, setNewName] = useState('');
  const [newRoom, setNewRoom] = useState('');
  const [newTeacher, setNewTeacher] = useState('');
  const [newDay, setNewDay] = useState(todayDow <= 5 ? todayDow : 1);
  const [newStartNode, setNewStartNode] = useState(1);
  const [newStep, setNewStep] = useState(2);
  const [newStartWeek, setNewStartWeek] = useState(1);
  const [newEndWeek, setNewEndWeek] = useState(16);
  const [newWeekType, setNewWeekType] = useState(0);

  // 2-tap clear confirm
  const [clearArmed, setClearArmed] = useState(false);

  const activeWeek = Math.max(1, Math.min(data.max_week || 20, viewWeek));
  const daysShown = useMemo(
    () => (data.show_weekend ? [1, 2, 3, 4, 5, 6, 7] : [1, 2, 3, 4, 5]),
    [data.show_weekend],
  );

  const nodeCount = Math.max(1, Math.min(14, data.node_count || data.nodes.length || 12));
  const nodes = useMemo(
    () => (data.nodes && data.nodes.length > 0 ? data.nodes.slice(0, nodeCount) : DEFAULT_SCHEDULE_NODES.slice(0, nodeCount)),
    [data.nodes, nodeCount],
  );

  const weekItems = useMemo(
    () => data.items.filter((it) => isItemActiveInWeek(it, activeWeek)),
    [data.items, activeWeek],
  );

  const todayItems = useMemo(() => {
    return data.items
      .filter((it) => it.day === selectedDay && isItemActiveInWeek(it, activeWeek))
      .sort((a, b) => a.start_node - b.start_node);
  }, [data.items, selectedDay, activeWeek]);

  async function persistToDevice(next: ScheduleData, toastMsg: string) {
    setSaving(true);
    try {
      const saved = await deviceClient.saveSchedule(next);
      onScheduleChange(saved && Array.isArray(saved.items) ? saved : next);
      notify(toastMsg, 'ok');
    } catch (e) {
      notify(e instanceof Error ? e.message : '保存课表失败', 'err');
    } finally {
      setSaving(false);
    }
  }

  function handleParsePreview(text: string) {
    try {
      const parsed = parseScheduleText(text);
      setPreviewData(parsed);
      notify(`识别成功：${parsed.items.length} 条课程`, 'ok');
    } catch (e) {
      setPreviewData(null);
      notify(e instanceof Error ? e.message : '课表解析失败', 'err');
    }
  }

  function handleFilePick(e: React.ChangeEvent<HTMLInputElement>) {
    const file = e.target.files?.[0];
    e.target.value = '';
    if (!file) return;
    const reader = new FileReader();
    reader.onload = () => {
      const content = String(reader.result ?? '');
      setImportText(content);
      handleParsePreview(content);
    };
    reader.readAsText(file, 'utf-8');
  }

  async function handleCommitImport() {
    if (!previewData) return;
    await persistToDevice(previewData, `已写入 ${previewData.items.length} 门课程`);
    const cw = calcScheduleWeek(previewData.start_date, previewData.max_week);
    userTouchedWeekRef.current = false;
    setViewWeek(cw > 0 ? cw : 1);
    setImportOpen(false);
    setPreviewData(null);
    setImportText('');
  }

  async function handleSaveTerm(e: React.FormEvent) {
    e.preventDefault();
    const next: ScheduleData = {
      ...data,
      term_name: termName.trim() || '我的课表',
      start_date: startDate.trim(),
      max_week: Math.max(1, Math.min(30, Number(maxWeek) || 20)),
      show_weekend: showWeekend,
    };
    await persistToDevice(next, '学期设置已保存');
    setTermEditOpen(false);
  }

  async function handleAddCourse(e: React.FormEvent) {
    e.preventDefault();
    const name = newName.trim();
    if (!name) {
      notify('请输入课程名称', 'err');
      return;
    }
    const maxId = data.items.reduce((acc, it) => Math.max(acc, it.id), 0);
    const sn = Math.max(1, Math.min(nodeCount, newStartNode));
    const st = Math.max(1, Math.min(nodeCount - sn + 1, newStep));
    const sw = Math.max(1, Math.min(data.max_week, newStartWeek));
    const ew = Math.max(sw, Math.min(data.max_week, newEndWeek));
    const newItem: ScheduleItem = {
      id: maxId + 1,
      name: name.slice(0, 48),
      room: newRoom.trim().slice(0, 32),
      teacher: newTeacher.trim().slice(0, 32),
      day: Math.max(1, Math.min(7, newDay)),
      start_node: sn,
      step: st,
      start_week: sw,
      end_week: ew,
      week_type: newWeekType,
      color_idx: hashCourseColor(name),
    };
    const next: ScheduleData = {
      ...data,
      show_weekend: data.show_weekend || newItem.day > 5,
      items: [...data.items, newItem],
    };
    await persistToDevice(next, `已添加「${newItem.name}」`);
    setAddOpen(false);
    setNewName('');
    setNewRoom('');
    setNewTeacher('');
  }

  async function handleDeleteCourse(id: number) {
    const next: ScheduleData = {
      ...data,
      items: data.items.filter((it) => it.id !== id),
    };
    await persistToDevice(next, '已删除课程');
    setDetailItem(null);
  }

  async function handleClearAll() {
    if (!clearArmed) {
      setClearArmed(true);
      window.setTimeout(() => setClearArmed(false), 3000);
      return;
    }
    setSaving(true);
    try {
      await deviceClient.clearSchedule();
      onScheduleChange(createEmptySchedule());
      setClearArmed(false);
      notify('已清空设备课表', 'ok');
    } catch (e) {
      notify(e instanceof Error ? e.message : '清空失败', 'err');
    } finally {
      setSaving(false);
    }
  }

  function handleExportJson() {
    const blob = new Blob([JSON.stringify(data, null, 2)], { type: 'application/json' });
    const url = URL.createObjectURL(blob);
    const a = document.createElement('a');
    a.href = url;
    a.download = `${data.term_name || 'schedule'}.json`;
    a.click();
    URL.revokeObjectURL(url);
    notify('已导出课表 JSON', 'ok');
  }

  function openTermModal() {
    setTermName(data.term_name);
    setStartDate(data.start_date);
    setMaxWeek(data.max_week);
    setShowWeekend(data.show_weekend);
    setTermEditOpen(true);
  }

  // Track next upcoming class for today badge
  const nextUpcomingId = useMemo(() => {
    if (selectedDay !== todayDow) return -1;
    for (const it of todayItems) {
      const { start } = resolveItemTimeRange(it, nodes);
      const sMin = parseHhMmToMin(start);
      if (sMin > nowMinutes) return it.id;
    }
    return -1;
  }, [todayItems, selectedDay, todayDow, nodes, nowMinutes]);

  const rowHeight = 32;

  return (
    <>
      {/* Top Term Header & Quick Switch Bento */}
      <section className="bento sched-head-card">
        <div className="bento-head">
          <div>
            <div className="bento-title" style={{ display: 'flex', alignItems: 'center', gap: 8 }}>
              <Calendar size={15} />
              <span>{data.term_name || '课程表'}</span>
              <span className="sched-week-tag mono">
                {currentWeek > 0 ? `第 ${currentWeek} 周` : '未开学 / 未设首周'}
              </span>
            </div>
            <div className="bento-sub mono">
              {data.items.length} 节安排 · {nodeCount} 节/日
              {data.start_date ? ` · 开学 ${data.start_date}` : ''}
            </div>
          </div>
          <div style={{ display: 'flex', gap: 6 }}>
            {onPushCalendar && (
              <button
                type="button"
                className="btn sm"
                onClick={onPushCalendar}
                title="投屏到设备日历/课表页"
              >
                <Monitor size={13} /> 上屏
              </button>
            )}
            <button type="button" className="btn sm" onClick={openTermModal}>
              设置
            </button>
          </div>
        </div>

        {/* Sub-view Switcher & Week Stepper */}
        <div className="sched-toolbar">
          <div
            className="seg"
            style={{ '--seg-count': 2, '--seg-idx': view === 'week' ? 0 : 1, flex: 1 } as React.CSSProperties}
          >
            <button
              type="button"
              className={view === 'week' ? 'active' : ''}
              onClick={() => setView('week')}
            >
              周览网格
            </button>
            <button
              type="button"
              className={view === 'today' ? 'active' : ''}
              onClick={() => setView('today')}
            >
              今日时间轴
            </button>
          </div>

          <div className="sched-stepper">
            <button
              type="button"
              className="btn sm"
              aria-label="上一周"
              onClick={() => {
                userTouchedWeekRef.current = true;
                setViewWeek((w) => Math.max(1, w - 1));
              }}
            >
              <ChevronLeft size={14} />
            </button>
            <button
              type="button"
              className="sched-week-pill mono"
              onClick={() => {
                userTouchedWeekRef.current = true;
                setViewWeek(currentWeek > 0 ? currentWeek : 1);
              }}
              title="点击回到本周"
            >
              W{activeWeek}
              {currentWeek > 0 && activeWeek === currentWeek ? ' 本周' : ''}
            </button>
            <button
              type="button"
              className="btn sm"
              aria-label="下一周"
              onClick={() => {
                userTouchedWeekRef.current = true;
                setViewWeek((w) => Math.min(data.max_week || 20, w + 1));
              }}
            >
              <ChevronRight size={14} />
            </button>
          </div>
        </div>

        {/* Quick Actions Row */}
        <div className="sched-actions">
          <button
            type="button"
            className="btn sm primary"
            onClick={() => setImportOpen((v) => !v)}
          >
            <Upload size={13} /> 导入 WakeUp
          </button>
          <button type="button" className="btn sm" onClick={() => setAddOpen(true)}>
            <Plus size={13} /> 加课
          </button>
          <button type="button" className="btn sm" onClick={handleExportJson}>
            <Download size={13} /> 导出
          </button>
          <button
            type="button"
            className={`btn sm ${clearArmed ? 'danger' : ''}`}
            onClick={handleClearAll}
            disabled={saving}
          >
            <Trash2 size={13} /> {clearArmed ? '再点确认' : '清空'}
          </button>
        </div>
      </section>

      {/* Collapsible WakeUp / JSON Importer */}
      {importOpen && (
        <section className="bento sched-import-card">
          <div className="bento-head">
            <div className="bento-title">导入 .wakeup_schedule / .ics / JSON</div>
            <button
              type="button"
              className="btn sm"
              onClick={() => {
                setImportOpen(false);
                setPreviewData(null);
              }}
            >
              <X size={13} />
            </button>
          </div>
          <input
            ref={fileRef}
            type="file"
            accept=".wakeup_schedule,.ics,.json,.txt,text/calendar,application/json,text/plain"
            style={{ display: 'none' }}
            onChange={handleFilePick}
          />
          <div style={{ display: 'flex', gap: 8, marginBottom: 10 }}>
            <button
              type="button"
              className="btn sm"
              style={{ flex: 1 }}
              onClick={() => fileRef.current?.click()}
            >
              选择 .wakeup_schedule / .ics 文件
            </button>
            <button
              type="button"
              className="btn sm"
              onClick={() => handleParsePreview(importText)}
              disabled={!importText.trim()}
            >
              解析文本
            </button>
          </div>
          <textarea
            className="input mono"
            rows={4}
            value={importText}
            onChange={(e) => setImportText(e.target.value)}
            placeholder="也可直接粘贴 WakeUp 分享文本 / 5行 .wakeup_schedule 内容 / 原生 JSON..."
            style={{ fontSize: 11.5, resize: 'vertical' }}
          />
          {previewData && (
            <div className="sched-preview-box">
              <div>
                <strong>{previewData.term_name}</strong> · {previewData.items.length} 条课程 ·{' '}
                {previewData.node_count} 节/日
                {previewData.start_date ? ` · 开学 ${previewData.start_date}` : ''}
              </div>
              <button
                type="button"
                className="btn sm primary"
                disabled={saving}
                onClick={handleCommitImport}
              >
                {saving ? '写入中...' : '确认写入设备'}
              </button>
            </div>
          )}
        </section>
      )}

      {/* Main Week Grid OR Today Timeline */}
      {view === 'week' ? (
        <section className="bento sched-grid-card">
          <div
            className="sched-grid-header"
            style={{ gridTemplateColumns: `34px repeat(${daysShown.length}, minmax(0, 1fr))` }}
          >
            <div className="sched-axis-corner mono">节</div>
            {daysShown.map((d) => (
              <div
                key={d}
                className={`sched-day-hdr ${d === todayDow && activeWeek === currentWeek ? 'today' : ''}`}
              >
                周{WEEKDAY_SHORT[d - 1]}
              </div>
            ))}
          </div>

          <div
            className="sched-grid-body"
            style={{
              gridTemplateColumns: `34px repeat(${daysShown.length}, minmax(0, 1fr))`,
              height: nodeCount * rowHeight,
            }}
          >
            {/* Left time/node axis */}
            <div className="sched-axis-col">
              {nodes.map((n) => (
                <div key={n.node} className="sched-axis-cell" style={{ height: rowHeight }}>
                  <span className="mono">{n.node}</span>
                  <small className="mono">{n.start}</small>
                </div>
              ))}
            </div>

            {/* Day columns with positioned blocks */}
            {daysShown.map((day) => {
              const colItems = weekItems.filter((it) => it.day === day);
              return (
                <div key={day} className="sched-day-col">
                  {nodes.map((n) => (
                    <div key={n.node} className="sched-slot-line" style={{ height: rowHeight }} />
                  ))}
                  {colItems.map((it) => {
                    const top = (Math.max(1, it.start_node) - 1) * rowHeight + 2;
                    const height = Math.max(1, it.step) * rowHeight - 4;
                    const accent = SCHEDULE_PALETTE[it.color_idx % SCHEDULE_PALETTE.length];
                    const { start, end } = resolveItemTimeRange(it, nodes);
                    const sMin = parseHhMmToMin(start);
                    const eMin = parseHhMmToMin(end);
                    const isLive =
                      activeWeek === currentWeek &&
                      day === todayDow &&
                      sMin >= 0 &&
                      nowMinutes >= sMin &&
                      nowMinutes <= eMin;

                    return (
                      <button
                        key={`${it.id}-${it.start_node}`}
                        type="button"
                        className={`sched-course-block ${isLive ? 'live' : ''}`}
                        style={{
                          top,
                          height,
                          borderLeftColor: accent,
                          backgroundColor: `${accent}24`,
                          boxShadow: isLive ? `0 0 0 1.5px ${accent}` : undefined,
                        }}
                        onClick={() => setDetailItem(it)}
                      >
                        <div className="sched-course-name">{it.name}</div>
                        {it.room && <div className="sched-course-room">@{it.room}</div>}
                      </button>
                    );
                  })}
                </div>
              );
            })}
          </div>
          {data.items.length === 0 && (
            <div className="sched-empty-hint">
              暂无课表数据，点击上方「导入 WakeUp」或「加课」开始配置
            </div>
          )}
        </section>
      ) : (
        <section className="bento sched-today-card">
          <div className="sched-day-pills">
            {[1, 2, 3, 4, 5, 6, 7].map((d) => (
              <button
                key={d}
                type="button"
                className={`sched-day-pill ${selectedDay === d ? 'active' : ''}`}
                onClick={() => setSelectedDay(d)}
              >
                {WEEKDAY_SHORT[d - 1]}
                {d === todayDow && <span className="sched-today-dot" />}
              </button>
            ))}
          </div>

          {todayItems.length === 0 ? (
            <div className="sched-empty-hint">周{WEEKDAY_SHORT[selectedDay - 1]} 暂无排课</div>
          ) : (
            <div className="sched-timeline">
              {todayItems.map((it) => {
                const accent = SCHEDULE_PALETTE[it.color_idx % SCHEDULE_PALETTE.length];
                const { start, end } = resolveItemTimeRange(it, nodes);
                const sMin = parseHhMmToMin(start);
                const eMin = parseHhMmToMin(end);

                let statusLabel = '待上课';
                let statusCls = 'pending';
                if (selectedDay === todayDow && activeWeek === currentWeek && sMin >= 0 && eMin >= 0) {
                  if (nowMinutes >= sMin && nowMinutes <= eMin) {
                    statusLabel = '上课中';
                    statusCls = 'live';
                  } else if (nowMinutes > eMin) {
                    statusLabel = '已结束';
                    statusCls = 'done';
                  } else if (it.id === nextUpcomingId) {
                    statusLabel = '下一节';
                    statusCls = 'next';
                  }
                }

                return (
                  <button
                    key={`${it.id}-${it.start_node}`}
                    type="button"
                    className="sched-timeline-item"
                    style={{ borderLeftColor: accent }}
                    onClick={() => setDetailItem(it)}
                  >
                    <div className="sched-tl-time mono">
                      <strong>{start}</strong>
                      <span>{end}</span>
                    </div>
                    <div className="sched-tl-main">
                      <div className="sched-tl-title">{it.name}</div>
                      <div className="sched-tl-meta">
                        {it.room && <span>@{it.room}</span>}
                        {it.teacher && <span>{it.teacher}</span>}
                        <span className="mono">
                          第{it.start_node}-{it.start_node + it.step - 1}节
                        </span>
                      </div>
                    </div>
                    <span className={`sched-status-badge ${statusCls}`}>{statusLabel}</span>
                  </button>
                );
              })}
            </div>
          )}
        </section>
      )}

      {/* Course Detail Modal */}
      {detailItem &&
        createPortal(
          <div className="modal-backdrop" onClick={() => setDetailItem(null)}>
            <div className="modal-card" onClick={(e) => e.stopPropagation()}>
              <div className="bento-head" style={{ marginBottom: 10 }}>
                <div className="bento-title" style={{ display: 'flex', alignItems: 'center', gap: 8 }}>
                  <span
                    style={{
                      width: 10,
                      height: 10,
                      borderRadius: 99,
                      background: SCHEDULE_PALETTE[detailItem.color_idx % SCHEDULE_PALETTE.length],
                    }}
                  />
                  {detailItem.name}
                </div>
                <button type="button" className="btn sm" onClick={() => setDetailItem(null)}>
                  <X size={14} />
                </button>
              </div>
              <div className="sched-detail-list">
                <div>
                  <Clock size={14} />
                  <span>
                    周{WEEKDAY_SHORT[detailItem.day - 1]} · 第{detailItem.start_node}-
                    {detailItem.start_node + detailItem.step - 1}节 (
                    {resolveItemTimeRange(detailItem, nodes).start} -{' '}
                    {resolveItemTimeRange(detailItem, nodes).end})
                  </span>
                </div>
                <div>
                  <Calendar size={14} />
                  <span>
                    第 {detailItem.start_week}-{detailItem.end_week} 周 ·{' '}
                    {WEEK_TYPE_LABELS[detailItem.week_type] ?? '全周'}
                  </span>
                </div>
                {detailItem.room && (
                  <div>
                    <MapPin size={14} />
                    <span>教室：{detailItem.room}</span>
                  </div>
                )}
                {detailItem.teacher && (
                  <div>
                    <User size={14} />
                    <span>教师：{detailItem.teacher}</span>
                  </div>
                )}
              </div>
              <button
                type="button"
                className="btn danger full"
                style={{ marginTop: 14 }}
                disabled={saving}
                onClick={() => handleDeleteCourse(detailItem.id)}
              >
                删除该课程安排
              </button>
            </div>
          </div>,
          document.body,
        )}

      {/* Term Settings Modal */}
      {termEditOpen &&
        createPortal(
          <div className="modal-backdrop" onClick={() => setTermEditOpen(false)}>
            <form
              className="modal-card"
              onClick={(e) => e.stopPropagation()}
              onSubmit={handleSaveTerm}
            >
              <div className="bento-head" style={{ marginBottom: 12 }}>
                <div className="bento-title">学期设置</div>
                <button type="button" className="btn sm" onClick={() => setTermEditOpen(false)}>
                  <X size={14} />
                </button>
              </div>
              <label className="sched-field">
                <span>学期名称</span>
                <input
                  className="input"
                  value={termName}
                  maxLength={32}
                  onChange={(e) => setTermName(e.target.value)}
                />
              </label>
              <label className="sched-field">
                <span>开学第一周周一（YYYY-MM-DD）</span>
                <input
                  className="input mono"
                  type="date"
                  value={startDate}
                  onChange={(e) => setStartDate(e.target.value)}
                />
              </label>
              <div style={{ display: 'grid', gridTemplateColumns: '1fr 1fr', gap: 10 }}>
                <label className="sched-field">
                  <span>总周数</span>
                  <input
                    className="input mono"
                    type="number"
                    min={1}
                    max={30}
                    value={maxWeek}
                    onChange={(e) => setMaxWeek(Number(e.target.value) || 20)}
                  />
                </label>
                <label className="sched-field" style={{ justifyContent: 'flex-end' }}>
                  <span>显示周末</span>
                  <button
                    type="button"
                    className={`btn sm ${showWeekend ? 'primary' : ''}`}
                    onClick={() => setShowWeekend((v) => !v)}
                  >
                    {showWeekend ? '已显示 (7天)' : '仅工作日 (5天)'}
                  </button>
                </label>
              </div>
              <button type="submit" className="btn primary full" style={{ marginTop: 14 }} disabled={saving}>
                保存学期配置
              </button>
            </form>
          </div>,
          document.body,
        )}

      {/* Add Course Modal */}
      {addOpen &&
        createPortal(
          <div className="modal-backdrop" onClick={() => setAddOpen(false)}>
            <form
              className="modal-card"
              onClick={(e) => e.stopPropagation()}
              onSubmit={handleAddCourse}
            >
              <div className="bento-head" style={{ marginBottom: 12 }}>
                <div className="bento-title">手动添加课程</div>
                <button type="button" className="btn sm" onClick={() => setAddOpen(false)}>
                  <X size={14} />
                </button>
              </div>
              <label className="sched-field">
                <span>课程名称</span>
                <input
                  className="input"
                  required
                  value={newName}
                  maxLength={48}
                  placeholder="例：数字信号处理"
                  onChange={(e) => setNewName(e.target.value)}
                />
              </label>
              <div style={{ display: 'grid', gridTemplateColumns: '1fr 1fr', gap: 8 }}>
                <label className="sched-field">
                  <span>教室</span>
                  <input
                    className="input"
                    value={newRoom}
                    maxLength={32}
                    placeholder="教学楼"
                    onChange={(e) => setNewRoom(e.target.value)}
                  />
                </label>
                <label className="sched-field">
                  <span>教师</span>
                  <input
                    className="input"
                    value={newTeacher}
                    maxLength={32}
                    placeholder="选填"
                    onChange={(e) => setNewTeacher(e.target.value)}
                  />
                </label>
              </div>
              <div style={{ display: 'grid', gridTemplateColumns: '1fr 1fr 1fr', gap: 8 }}>
                <label className="sched-field">
                  <span>星期</span>
                  <select
                    className="input"
                    value={newDay}
                    onChange={(e) => setNewDay(Number(e.target.value))}
                  >
                    {WEEKDAY_SHORT.map((lbl, idx) => (
                      <option key={lbl} value={idx + 1}>
                        周{lbl}
                      </option>
                    ))}
                  </select>
                </label>
                <label className="sched-field">
                  <span>起始节</span>
                  <input
                    className="input mono"
                    type="number"
                    min={1}
                    max={nodeCount}
                    value={newStartNode}
                    onChange={(e) => setNewStartNode(Number(e.target.value) || 1)}
                  />
                </label>
                <label className="sched-field">
                  <span>连续节数</span>
                  <input
                    className="input mono"
                    type="number"
                    min={1}
                    max={6}
                    value={newStep}
                    onChange={(e) => setNewStep(Number(e.target.value) || 2)}
                  />
                </label>
              </div>
              <div style={{ display: 'grid', gridTemplateColumns: '1fr 1fr 1fr', gap: 8 }}>
                <label className="sched-field">
                  <span>起始周</span>
                  <input
                    className="input mono"
                    type="number"
                    min={1}
                    max={data.max_week}
                    value={newStartWeek}
                    onChange={(e) => setNewStartWeek(Number(e.target.value) || 1)}
                  />
                </label>
                <label className="sched-field">
                  <span>结束周</span>
                  <input
                    className="input mono"
                    type="number"
                    min={1}
                    max={data.max_week}
                    value={newEndWeek}
                    onChange={(e) => setNewEndWeek(Number(e.target.value) || 16)}
                  />
                </label>
                <label className="sched-field">
                  <span>单双周</span>
                  <select
                    className="input"
                    value={newWeekType}
                    onChange={(e) => setNewWeekType(Number(e.target.value))}
                  >
                    <option value={0}>全周</option>
                    <option value={1}>单周</option>
                    <option value={2}>双周</option>
                  </select>
                </label>
              </div>
              <button type="submit" className="btn primary full" style={{ marginTop: 14 }} disabled={saving}>
                添加到课表
              </button>
            </form>
          </div>,
          document.body,
        )}
    </>
  );
};
