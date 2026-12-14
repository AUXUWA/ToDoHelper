import type { ScheduleData, ScheduleItem, ScheduleNode } from '../api/device';

export const SCHEDULE_MAX_NODES = 14;
export const SCHEDULE_MAX_ITEMS = 96;

export const SCHEDULE_PALETTE = [
  '#4EA8DE', // 0: Sky Blue
  '#30D158', // 1: Emerald
  '#F2994A', // 2: Amber
  '#BF5AF2', // 3: Violet
  '#FF453A', // 4: Coral
  '#64D2FF', // 5: Cyan
  '#FFD60A', // 6: Gold
  '#FF6B8B', // 7: Rose
] as const;

export const DEFAULT_SCHEDULE_NODES: ScheduleNode[] = [
  { node: 1, start: '08:00', end: '08:45' },
  { node: 2, start: '08:55', end: '09:40' },
  { node: 3, start: '10:00', end: '10:45' },
  { node: 4, start: '10:55', end: '11:40' },
  { node: 5, start: '14:00', end: '14:45' },
  { node: 6, start: '14:55', end: '15:40' },
  { node: 7, start: '16:00', end: '16:45' },
  { node: 8, start: '16:55', end: '17:40' },
  { node: 9, start: '19:00', end: '19:45' },
  { node: 10, start: '19:55', end: '20:40' },
  { node: 11, start: '20:50', end: '21:35' },
  { node: 12, start: '21:40', end: '22:25' },
  { node: 13, start: '22:30', end: '23:15' },
  { node: 14, start: '23:20', end: '23:59' },
];

export const WEEKDAY_SHORT = ['一', '二', '三', '四', '五', '六', '日'] as const;

export function createEmptySchedule(): ScheduleData {
  return {
    term_name: '默认学期',
    start_date: '',
    max_week: 20,
    node_count: 12,
    show_weekend: false,
    nodes: DEFAULT_SCHEDULE_NODES.slice(0, 12).map((n) => ({ ...n })),
    items: [],
  };
}

export function hashCourseColor(name: string): number {
  let h = 2166136261;
  for (let i = 0; i < name.length; i++) {
    h ^= name.charCodeAt(i);
    h = Math.imul(h, 16777619);
  }
  return (h >>> 0) % SCHEDULE_PALETTE.length;
}

export function parseHhMmToMin(str?: string): number {
  if (!str) return -1;
  const m = /^(\d{1,2}):(\d{1,2})$/.exec(str.trim());
  if (!m) return -1;
  const hh = Number(m[1]);
  const mm = Number(m[2]);
  if (hh < 0 || hh > 23 || mm < 0 || mm > 59) return -1;
  return hh * 60 + mm;
}

export function padHhMm(raw?: string, fallback = '08:00'): string {
  if (!raw) return fallback;
  const m = /^(\d{1,2}):(\d{1,2})/.exec(raw.trim());
  if (!m) return fallback;
  const hh = Math.min(23, Math.max(0, Number(m[1])));
  const mm = Math.min(59, Math.max(0, Number(m[2])));
  const res = `${String(hh).padStart(2, '0')}:${String(mm).padStart(2, '0')}`;
  return res === '00:00' ? fallback : res;
}

export function normalizeDateStr(raw?: string): string {
  if (!raw) return '';
  const m = /(\d{4})[-/](\d{1,2})[-/](\d{1,2})/.exec(raw.trim());
  if (!m) return '';
  return `${m[1]}-${String(Number(m[2])).padStart(2, '0')}-${String(Number(m[3])).padStart(2, '0')}`;
}

/**
 * Compute current week (1..max_week), returning 0 when unconfigured or outside term range.
 */
export function calcScheduleWeek(startDate: string, maxWeek: number, now = new Date()): number {
  const norm = normalizeDateStr(startDate);
  if (!norm) return 0;
  const [y, m, d] = norm.split('-').map(Number);
  const startUtc = Date.UTC(y, m - 1, d);
  const nowUtc = Date.UTC(now.getFullYear(), now.getMonth(), now.getDate());
  const diffDays = Math.floor((nowUtc - startUtc) / 86400000);
  if (diffDays < 0) return 0;
  const week = Math.floor(diffDays / 7) + 1;
  if (week > Math.max(1, maxWeek)) return 0;
  return week;
}

export function isItemActiveInWeek(item: ScheduleItem, week: number): boolean {
  if (week <= 0) return true;
  if (week < item.start_week || week > item.end_week) return false;
  if (item.week_type === 1 && week % 2 === 0) return false;
  if (item.week_type === 2 && week % 2 === 1) return false;
  return true;
}

export function resolveItemTimeRange(
  item: ScheduleItem,
  nodes: ScheduleNode[],
): { start: string; end: string } {
  const cs = item.custom_start?.trim();
  const ce = item.custom_end?.trim();
  if (cs && ce) return { start: cs, end: ce };
  const sIdx = Math.max(0, Math.min(nodes.length - 1, item.start_node - 1));
  const eIdx = Math.max(sIdx, Math.min(nodes.length - 1, item.start_node + item.step - 2));
  const start = nodes[sIdx]?.start ?? '08:00';
  const end = nodes[eIdx]?.end ?? '09:40';
  return { start, end };
}

function clampItem(raw: Partial<ScheduleItem>, fallbackId: number, maxNodes: number): ScheduleItem {
  const name = String(raw.name ?? '未命名课程').trim() || '未命名课程';
  const startNode = Math.max(1, Math.min(maxNodes, Number(raw.start_node) || 1));
  const step = Math.max(1, Math.min(maxNodes - startNode + 1, Number(raw.step) || 1));
  const startWeek = Math.max(1, Math.min(30, Number(raw.start_week) || 1));
  const endWeek = Math.max(startWeek, Math.min(30, Number(raw.end_week) || startWeek));
  const day = Math.max(1, Math.min(7, Number(raw.day) || 1));
  const weekType = [0, 1, 2].includes(Number(raw.week_type)) ? Number(raw.week_type) : 0;
  const colorIdx =
    typeof raw.color_idx === 'number' && raw.color_idx >= 0 && raw.color_idx < SCHEDULE_PALETTE.length
      ? raw.color_idx
      : hashCourseColor(name);

  return {
    id: Number(raw.id) > 0 ? Number(raw.id) : fallbackId,
    name: name.slice(0, 48),
    room: String(raw.room ?? '').trim().slice(0, 32),
    teacher: String(raw.teacher ?? '').trim().slice(0, 32),
    day,
    start_node: startNode,
    step,
    start_week: startWeek,
    end_week: endWeek,
    week_type: weekType,
    color_idx: colorIdx,
    custom_start: raw.custom_start ? padHhMm(raw.custom_start, '') : '',
    custom_end: raw.custom_end ? padHhMm(raw.custom_end, '') : '',
  };
}

function buildNodes(rawNodes: unknown[], nodeCountHint?: number): ScheduleNode[] {
  const byNum = new Map<number, { start: string; end: string }>();
  let maxValidNode = 0;
  for (let idx = 0; idx < rawNodes.length; idx++) {
    const src = rawNodes[idx] as Record<string, unknown> | undefined;
    if (!src || typeof src !== 'object') continue;
    const nNum = Number(src.node ?? idx + 1);
    if (!Number.isFinite(nNum) || nNum < 1 || nNum > SCHEDULE_MAX_NODES) continue;
    const st = padHhMm(String(src.start ?? src.startTime ?? ''), '');
    const et = padHhMm(String(src.end ?? src.endTime ?? ''), '');
    if (st && et && et > st) {
      byNum.set(Math.round(nNum), { start: st, end: et });
      if (Math.round(nNum) > maxValidNode) maxValidNode = Math.round(nNum);
    }
  }
  const count = Math.max(
    1,
    Math.min(SCHEDULE_MAX_NODES, nodeCountHint || maxValidNode || 12),
  );
  const out: ScheduleNode[] = [];
  for (let i = 0; i < count; i++) {
    const def = DEFAULT_SCHEDULE_NODES[i] ?? { node: i + 1, start: '08:00', end: '08:45' };
    const hit = byNum.get(i + 1);
    out.push({
      node: i + 1,
      start: hit ? hit.start : def.start,
      end: hit ? hit.end : def.end,
    });
  }
  return out;
}

function mapWakeupCourseList(
  rows: Record<string, unknown>[],
  colorMap: Map<string, number>,
  maxNodes: number,
  maxWeek: number,
): ScheduleItem[] {
  const items: ScheduleItem[] = [];
  let nextId = 1;
  for (const r of rows) {
    if (items.length >= SCHEDULE_MAX_ITEMS) break;
    const cid = String(r.id ?? '');
    const name = String(r.courseName ?? r.name ?? '').trim();
    if (!name && !cid) continue;
    const displayName = name || `课程 ${cid || nextId}`;
    let colorIdx = colorMap.get(displayName);
    if (colorIdx === undefined) {
      colorIdx = hashCourseColor(displayName);
      colorMap.set(displayName, colorIdx);
    }
    const startNode = Math.max(1, Math.min(maxNodes, Number(r.startNode ?? r.start_node) || 1));
    const step = Math.max(1, Math.min(maxNodes - startNode + 1, Number(r.step) || 2));
    const startWeek = Math.max(1, Number(r.startWeek ?? r.start_week) || 1);
    const endWeek = Math.max(startWeek, Math.min(maxWeek, Number(r.endWeek ?? r.end_week) || maxWeek));
    const wt = Number(r.type ?? r.week_type ?? 0);
    items.push(
      clampItem(
        {
          id: nextId++,
          name: displayName,
          room: String(r.room ?? ''),
          teacher: String(r.teacher ?? ''),
          day: Number(r.day) || 1,
          start_node: startNode,
          step,
          start_week: startWeek,
          end_week: endWeek,
          week_type: wt === 1 || wt === 2 ? wt : 0,
          color_idx: colorIdx,
          custom_start: String(r.ownTime ? r.startTime ?? '' : r.custom_start ?? ''),
          custom_end: String(r.ownTime ? r.endTime ?? '' : r.custom_end ?? ''),
        },
        nextId,
        maxNodes,
      ),
    );
  }
  return items;
}

function unescapeIcs(s: string): string {
  return s.replace(/\\n/gi, '\n').replace(/\\,/g, ',').replace(/\\;/g, ';').replace(/\\\\/g, '\\');
}

function parseIcsDt(val: string): { ms: number; dayMs: number; hh: number; mm: number } | null {
  const m = /^(\d{4})(\d{2})(\d{2})(?:T(\d{2})(\d{2})(\d{2})(Z)?)?/.exec(val.trim());
  if (!m) return null;
  const y = Number(m[1]);
  const mo = Number(m[2]);
  const d = Number(m[3]);
  const hh = m[4] ? Number(m[4]) : 0;
  const mm = m[5] ? Number(m[5]) : 0;
  const ss = m[6] ? Number(m[6]) : 0;
  const isUtc = Boolean(m[7]);
  const ms = Date.UTC(y, mo - 1, d, hh, mm, ss) + (isUtc ? 8 * 3600 * 1000 : 0);
  const dt = new Date(ms);
  return {
    ms,
    dayMs: Date.UTC(dt.getUTCFullYear(), dt.getUTCMonth(), dt.getUTCDate()),
    hh: dt.getUTCHours(),
    mm: dt.getUTCMinutes(),
  };
}

function parseIcsSchedule(text: string): ScheduleData {
  const unfolded = text.replace(/\r?\n[ \t]/g, '');
  const rawLines = unfolded.split(/\r?\n/);
  interface IcsEv {
    summary?: string;
    dtstart?: { ms: number; dayMs: number; hh: number; mm: number };
    dtend?: { ms: number; dayMs: number; hh: number; mm: number };
    rrule?: string;
    location?: string;
    description?: string;
  }
  const events: IcsEv[] = [];
  let cur: IcsEv | null = null;
  let inAlarm = false;
  for (const raw of rawLines) {
    const line = raw.trim();
    if (!line) continue;
    if (line === 'BEGIN:VEVENT') {
      cur = {};
      inAlarm = false;
      continue;
    }
    if (line === 'END:VEVENT') {
      if (cur && cur.summary && cur.dtstart) events.push(cur);
      cur = null;
      inAlarm = false;
      continue;
    }
    if (!cur) continue;
    if (line === 'BEGIN:VALARM') {
      inAlarm = true;
      continue;
    }
    if (line === 'END:VALARM') {
      inAlarm = false;
      continue;
    }
    if (inAlarm) continue;
    const ci = line.indexOf(':');
    if (ci < 0) continue;
    const key = line.slice(0, ci).split(';')[0].toUpperCase();
    const val = line.slice(ci + 1);
    if (key === 'SUMMARY') cur.summary = unescapeIcs(val).trim();
    else if (key === 'DTSTART') cur.dtstart = parseIcsDt(val) ?? undefined;
    else if (key === 'DTEND') cur.dtend = parseIcsDt(val) ?? undefined;
    else if (key === 'RRULE') cur.rrule = val;
    else if (key === 'LOCATION') cur.location = unescapeIcs(val).trim();
    else if (key === 'DESCRIPTION') cur.description = unescapeIcs(val);
  }
  if (events.length === 0) {
    throw new Error('ICS 文件中未找到有效课程事件');
  }

  let minDayMs = events[0].dtstart!.dayMs;
  for (const ev of events) {
    if (ev.dtstart!.dayMs < minDayMs) minDayMs = ev.dtstart!.dayMs;
  }
  const minDt = new Date(minDayMs);
  const minDow = minDt.getUTCDay() === 0 ? 7 : minDt.getUTCDay();
  const termMonMs = minDayMs - (minDow - 1) * 86400000;
  const monDt = new Date(termMonMs);
  const startDate = `${monDt.getUTCFullYear()}-${String(monDt.getUTCMonth() + 1).padStart(2, '0')}-${String(monDt.getUTCDate()).padStart(2, '0')}`;

  const items: ScheduleItem[] = [];
  let maxEndW = 16;
  let maxEndNode = 10;
  for (const ev of events) {
    if (items.length >= SCHEDULE_MAX_ITEMS) break;
    const ds = ev.dtstart!;
    const de = ev.dtend;
    const dow = new Date(ds.dayMs).getUTCDay();
    const day = dow === 0 ? 7 : dow;
    const sw = Math.max(1, Math.min(30, Math.floor((ds.dayMs - termMonMs) / (7 * 86400000)) + 1));
    let ew = sw;
    let interval = 1;
    if (ev.rrule) {
      const im = /INTERVAL=(\d+)/i.exec(ev.rrule);
      if (im) interval = Math.max(1, Number(im[1]));
      const um = /UNTIL=([0-9TZ]+)/i.exec(ev.rrule);
      const cm = /COUNT=(\d+)/i.exec(ev.rrule);
      if (um) {
        const udt = parseIcsDt(um[1]);
        if (udt && udt.ms >= ds.ms) {
          let lastMs = ds.ms;
          const stepMs = interval * 7 * 86400000;
          while (lastMs + stepMs <= udt.ms) lastMs += stepMs;
          const ldt = new Date(lastMs);
          const lastDayMs = Date.UTC(ldt.getUTCFullYear(), ldt.getUTCMonth(), ldt.getUTCDate());
          ew = Math.max(sw, Math.min(30, Math.floor((lastDayMs - termMonMs) / (7 * 86400000)) + 1));
        }
      } else if (cm) {
        ew = Math.max(sw, Math.min(30, sw + (Math.max(1, Number(cm[1])) - 1) * interval));
      }
    }
    const wt = interval === 2 ? (sw % 2 === 1 ? 1 : 2) : 0;
    let snode = 1;
    let step = 2;
    let room = '';
    let teacher = '';
    const dlines = ev.description ? ev.description.split(/\r?\n/) : [];
    const nm = dlines.length > 0 ? /第\s*(\d+)\s*(?:[-~到至]\s*(\d+))?\s*节/.exec(dlines[0]) : null;
    if (nm) {
      snode = Math.max(1, Math.min(SCHEDULE_MAX_NODES, Number(nm[1])));
      const enode = nm[2] ? Math.max(snode, Math.min(SCHEDULE_MAX_NODES, Number(nm[2]))) : snode;
      step = Math.max(1, Math.min(6, enode - snode + 1));
      room = (dlines[1] || '').trim();
      teacher = (dlines[2] || '').trim();
    } else {
      const startMin = ds.hh * 60 + ds.mm;
      let best = 1;
      let bestDiff = 1e9;
      for (let i = 0; i < DEFAULT_SCHEDULE_NODES.length; i++) {
        const nmMin = parseHhMmToMin(DEFAULT_SCHEDULE_NODES[i].start);
        if (nmMin >= 0 && Math.abs(nmMin - startMin) < bestDiff) {
          bestDiff = Math.abs(nmMin - startMin);
          best = i + 1;
        }
      }
      snode = best;
      if (de) {
        const dur = de.hh * 60 + de.mm - startMin;
        step = Math.max(1, Math.min(6, Math.round(dur / 50) || 1));
      }
      room = ev.location || '';
    }
    if (ew > maxEndW) maxEndW = ew;
    if (snode + step - 1 > maxEndNode) maxEndNode = snode + step - 1;
    items.push(
      clampItem(
        {
          id: items.length + 1,
          name: ev.summary!,
          room,
          teacher,
          day,
          start_node: snode,
          step,
          start_week: sw,
          end_week: ew,
          week_type: wt,
          color_idx: hashCourseColor(ev.summary!),
        },
        items.length + 1,
        SCHEDULE_MAX_NODES,
      ),
    );
  }
  const nc = Math.max(12, Math.min(SCHEDULE_MAX_NODES, maxEndNode));
  return {
    term_name: '导入课表',
    start_date: startDate,
    max_week: Math.max(1, Math.min(30, maxEndW)),
    node_count: nc,
    show_weekend: items.some((it) => it.day > 5),
    nodes: DEFAULT_SCHEDULE_NODES.slice(0, nc).map((n) => ({ ...n })),
    items,
  };
}

/**
 * Parse WakeUp 5-line `.wakeup_schedule` text, `.ics` iCalendar, native ScheduleData JSON, or a flat item array.
 */
export function parseScheduleText(rawText: string): ScheduleData {
  const text = rawText.replace(/^\uFEFF/, '').trim();
  if (!text) {
    throw new Error('导入内容为空');
  }
  if (/BEGIN:VCALENDAR/i.test(text)) {
    return parseIcsSchedule(text);
  }

  const lines = text
    .split(/\r?\n/)
    .map((l) => l.trim())
    .filter((l) => l.length > 0);

  // Format A: WakeUp `.wakeup_schedule` 5-line JSON lines
  if (lines.length >= 5 && lines[0].startsWith('{') && lines[1].startsWith('[')) {
    const timeCfg = JSON.parse(lines[0]) as Record<string, unknown>;
    const nodesArr = JSON.parse(lines[1]) as Record<string, unknown>[];
    const tableCfg = JSON.parse(lines[2]) as Record<string, unknown>;
    const courseDefs = JSON.parse(lines[3]) as Record<string, unknown>[];
    const courseEntries = JSON.parse(lines[4]) as Record<string, unknown>[];

    const maxWeek = Math.max(1, Math.min(30, Number(tableCfg.maxWeek) || 20));
    const tableNodesHint = Number(tableCfg.nodes);
    const nodeCount =
      Number.isFinite(tableNodesHint) && tableNodesHint >= 1
        ? Math.min(SCHEDULE_MAX_NODES, Math.round(tableNodesHint))
        : undefined;
    void timeCfg;
    const nodes = buildNodes(nodesArr, nodeCount);

    const defById = new Map<string, Record<string, unknown>>();
    const colorMap = new Map<string, number>();
    for (const def of courseDefs) {
      const id = String(def.id ?? '');
      const name = String(def.courseName ?? '').trim();
      if (id) defById.set(id, def);
      if (name && !colorMap.has(name)) {
        colorMap.set(name, hashCourseColor(name));
      }
    }

    const mergedRows: Record<string, unknown>[] = [];
    for (const entry of courseEntries) {
      const def = defById.get(String(entry.id ?? ''));
      mergedRows.push({
        ...(def || {}),
        ...entry,
        courseName: def?.courseName ?? entry.courseName ?? entry.name ?? '',
      });
    }

    const items = mapWakeupCourseList(mergedRows, colorMap, nodes.length, maxWeek);
    return {
      term_name: String(tableCfg.tableName ?? 'WakeUp 课表').trim().slice(0, 32) || 'WakeUp 课表',
      start_date: normalizeDateStr(String(tableCfg.startDate ?? '')),
      max_week: maxWeek,
      node_count: nodes.length,
      show_weekend: Boolean(tableCfg.showSat || tableCfg.showSun || items.some((it) => it.day > 5)),
      nodes,
      items,
    };
  }

  // Format B / C: JSON object or flat array
  const parsed = JSON.parse(text) as unknown;
  if (Array.isArray(parsed)) {
    const colorMap = new Map<string, number>();
    const items = mapWakeupCourseList(
      parsed.filter((v): v is Record<string, unknown> => Boolean(v && typeof v === 'object')),
      colorMap,
      12,
      20,
    );
    return {
      term_name: '导入课表',
      start_date: '',
      max_week: 20,
      node_count: 12,
      show_weekend: items.some((it) => it.day > 5),
      nodes: DEFAULT_SCHEDULE_NODES.slice(0, 12).map((n) => ({ ...n })),
      items,
    };
  }

  if (parsed && typeof parsed === 'object') {
    const obj = parsed as Record<string, unknown>;
    const rawNodes = Array.isArray(obj.nodes) ? obj.nodes : [];
    const maxWeek = Math.max(1, Math.min(30, Number(obj.max_week ?? obj.maxWeek) || 20));
    const nodes = buildNodes(rawNodes, Number(obj.node_count ?? obj.nodeCount) || undefined);
    const rawItems = Array.isArray(obj.items)
      ? obj.items
      : Array.isArray(obj.courses)
        ? obj.courses
        : [];
    const colorMap = new Map<string, number>();
    const items = mapWakeupCourseList(
      rawItems.filter((v): v is Record<string, unknown> => Boolean(v && typeof v === 'object')),
      colorMap,
      nodes.length,
      maxWeek,
    );
    return {
      term_name: String(obj.term_name ?? obj.termName ?? '我的课表').trim().slice(0, 32) || '我的课表',
      start_date: normalizeDateStr(String(obj.start_date ?? obj.startDate ?? '')),
      max_week: maxWeek,
      node_count: nodes.length,
      show_weekend:
        obj.show_weekend !== undefined
          ? Boolean(obj.show_weekend)
          : items.some((it) => it.day > 5),
      nodes,
      items,
    };
  }

  throw new Error('无法识别的课表格式，请使用 .wakeup_schedule 或 JSON');
}
