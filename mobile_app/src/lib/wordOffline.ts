import { WordItem, WordReviewGrade, deviceClient } from '../api/device';

const CACHE_KEY = 'th_word_today_cache_v1';
const PENDING_KEY = 'th_word_pending_reviews_v1';

export interface CachedTodayPack {
  book: string;
  bookTitle: string;
  cachedAt: number;
  items: WordItem[];
}

export interface PendingReview {
  spelling: string;
  result: WordReviewGrade;
  at: number; // Unix seconds
}

export function saveTodayCache(pack: CachedTodayPack): void {
  try {
    localStorage.setItem(CACHE_KEY, JSON.stringify(pack));
  } catch {
    /* quota ignored */
  }
}

export function loadTodayCache(): CachedTodayPack | null {
  try {
    const raw = localStorage.getItem(CACHE_KEY);
    if (!raw) return null;
    const parsed = JSON.parse(raw) as CachedTodayPack;
    if (parsed && Array.isArray(parsed.items)) return parsed;
  } catch {
    /* ignore */
  }
  return null;
}

export function loadPendingReviews(): PendingReview[] {
  try {
    const raw = localStorage.getItem(PENDING_KEY);
    if (!raw) return [];
    const parsed = JSON.parse(raw);
    return Array.isArray(parsed) ? (parsed as PendingReview[]) : [];
  } catch {
    return [];
  }
}

export function savePendingReviews(list: PendingReview[]): void {
  try {
    localStorage.setItem(PENDING_KEY, JSON.stringify(list));
  } catch {
    /* ignore */
  }
}

export function enqueueOfflineReview(
  spelling: string,
  result: WordReviewGrade,
): PendingReview[] {
  const list = loadPendingReviews();
  const entry: PendingReview = {
    spelling,
    result,
    at: Math.floor(Date.now() / 1000),
  };
  list.push(entry);
  savePendingReviews(list);
  return list;
}

export async function flushPendingReviews(): Promise<{
  synced: number;
  remaining: number;
}> {
  const list = loadPendingReviews();
  if (list.length === 0) return { synced: 0, remaining: 0 };

  let synced = 0;
  let rest = list.slice();
  while (rest.length > 0) {
    const batch = rest.slice(0, 20);
    await deviceClient.syncWordReviews(batch);
    synced += batch.length;
    rest = rest.slice(batch.length);
    savePendingReviews(rest);
  }
  return { synced, remaining: 0 };
}

/**
 * Convert user-selected .jsonl / .json / .csv / .tsv file text into
 * ToDoHelper's standard .jsonl format before streaming to ESP32 SD card.
 */
export function convertTextToJsonl(
  text: string,
  filename: string,
  title: string,
): { jsonl: string; count: number } {
  const trimmed = text.replace(/^\uFEFF/, '').trim();
  if (/\.jsonl$/i.test(filename)) {
    const lines = trimmed
      .split(/\r?\n/)
      .map((l) => l.trim())
      .filter(Boolean);
    const hasMeta = lines.length > 0 && lines[0].includes('"_meta"');
    const out = hasMeta
      ? lines
      : [
          JSON.stringify({ _meta: true, title, lang: 'en', version: 2 }),
          ...lines,
        ];
    return {
      jsonl: out.join('\n') + '\n',
      count: Math.max(0, out.length - 1),
    };
  }

  const out: string[] = [
    JSON.stringify({ _meta: true, title, lang: 'en', version: 2 }),
  ];
  const seen = new Set<string>();
  let seq = 1;

  const pushOne = (w: {
    spelling: string;
    phonetic?: string;
    meaning?: string;
    example?: string;
    example_cn?: string;
    note?: string;
  }) => {
    const sp = (w.spelling || '').trim();
    if (!sp) return;
    const key = sp.toLowerCase();
    if (seen.has(key)) return;
    seen.add(key);
    const obj: Record<string, unknown> = {
      id: seq++,
      spelling: sp.slice(0, 63),
      phonetic: (w.phonetic || '').trim().slice(0, 63),
      meaning: (w.meaning || '').trim().slice(0, 250),
      example: (w.example || '').trim().slice(0, 250),
    };
    if (w.example_cn?.trim()) obj.example_cn = w.example_cn.trim().slice(0, 250);
    if (w.note?.trim()) obj.note = w.note.trim().slice(0, 180);
    out.push(JSON.stringify(obj));
  };

  if (trimmed.startsWith('{') || trimmed.startsWith('[')) {
    const parsed = JSON.parse(trimmed) as
      | Array<Record<string, unknown>>
      | { name?: string; words?: Array<Record<string, unknown>>; items?: Array<Record<string, unknown>> };
    const arr = Array.isArray(parsed)
      ? parsed
      : parsed.words || parsed.items || [];
    if (!Array.isArray(parsed) && parsed.name && !title) {
      out[0] = JSON.stringify({
        _meta: true,
        title: parsed.name,
        lang: 'en',
        version: 2,
      });
    }
    for (const el of arr) {
      pushOne({
        spelling: String(el.spelling || el.word || el.headWord || ''),
        phonetic: String(el.phonetic || el.usphone || el.ukphone || ''),
        meaning: String(el.meaning || el.translation || el.trans || ''),
        example: String(el.example || el.sentence || ''),
        example_cn: String(el.example_cn || el.sentence_cn || ''),
        note: String(el.note || ''),
      });
    }
    return { jsonl: out.join('\n') + '\n', count: seq - 1 };
  }

  // CSV / TSV fallback: spelling,phonetic,meaning,example,example_cn,note
  const rows = trimmed.split(/\r?\n/);
  const sep = rows[0]?.includes('\t') ? '\t' : ',';
  rows.forEach((rawRow, idx) => {
    const cols = rawRow.split(sep).map((c) => c.replace(/^"|"$/g, '').trim());
    const sp = cols[0] || '';
    if (!sp || (idx === 0 && /^(word|spelling)$/i.test(sp))) return;
    pushOne({
      spelling: sp,
      phonetic: cols[1] || '',
      meaning: cols[2] || '',
      example: cols[3] || '',
      example_cn: cols[4] || '',
      note: cols[5] || '',
    });
  });

  return { jsonl: out.join('\n') + '\n', count: seq - 1 };
}
