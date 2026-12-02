import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import type { CSSProperties } from 'react';
import {
  BookOpen,
  CloudOff,
  Download,
  MonitorUp,
  Plus,
  RefreshCw,
  Search,
  Sparkles,
  Star,
  Trash2,
  Upload,
  Volume2,
} from 'lucide-react';
import {
  WordBookInfo,
  WordItem,
  WordReviewGrade,
  WordStats,
  deviceClient,
  formatBytes,
} from '../api/device';
import {
  convertTextToJsonl,
  enqueueOfflineReview,
  flushPendingReviews,
  loadPendingReviews,
  loadTodayCache,
  saveTodayCache,
} from '../lib/wordOffline';
import { PrismSpinner } from '../components/PrismSpinner';
import { useSpotlight } from '../hooks/useSpotlight';

interface Props {
  online: boolean;
  syncTick: number;
  notify: (msg: string, kind?: 'ok' | 'err') => void;
}

type SubTab = 'study' | 'books' | 'notebook' | 'plan';

/** Stagger index for .stagger-item / .grade-btn (baseline caps at 6). */
const idx = (i: number): CSSProperties => ({ '--i': Math.min(i, 6) } as CSSProperties);

export function WordsView({ online, syncTick, notify }: Props) {
  const spot = useSpotlight<HTMLElement>();
  const [sub, setSub] = useState<SubTab>('study');
  const [stats, setStats] = useState<WordStats | null>(null);
  const [books, setBooks] = useState<WordBookInfo[]>([]);
  const [queue, setQueue] = useState<WordItem[]>(() => loadTodayCache()?.items ?? []);
  const [cursor, setCursor] = useState(0);
  const [revealed, setRevealed] = useState(false);
  const [usingCache, setUsingCache] = useState(!online);
  const [pendingCount, setPendingCount] = useState(() => loadPendingReviews().length);
  const [loading, setLoading] = useState(false);

  // Upload book form
  const [upName, setUpName] = useState('');
  const [upTitle, setUpTitle] = useState('');
  const [upBusy, setUpBusy] = useState(false);
  const fileRef = useRef<HTMLInputElement | null>(null);
  const memFileRef = useRef<HTMLInputElement | null>(null);

  // Browse / notebook / search
  const [browseBook, setBrowseBook] = useState('notebook');
  const [searchQ, setSearchQ] = useState('');
  const [browseItems, setBrowseItems] = useState<WordItem[]>([]);
  const [browseTotal, setBrowseTotal] = useState(0);
  const [nbSpelling, setNbSpelling] = useState('');
  const [nbPhonetic, setNbPhonetic] = useState('');
  const [nbMeaning, setNbMeaning] = useState('');
  const [nbExample, setNbExample] = useState('');
  const [nbExampleCn, setNbExampleCn] = useState('');
  const [nbNote, setNbNote] = useState('');
  const [aiBusy, setAiBusy] = useState(false);

  // Quota form
  const [dailyNew, setDailyNew] = useState(15);
  const [dailyRev, setDailyRev] = useState(60);

  const loadFromDevice = useCallback(async () => {
    setLoading(true);
    try {
      if (loadPendingReviews().length > 0) {
        const res = await flushPendingReviews();
        setPendingCount(res.remaining);
        if (res.synced > 0) {
          notify(`已自动回传 ${res.synced} 条离线背词记录`, 'ok');
        }
      }
      const [today, bookRes] = await Promise.all([
        deviceClient.getTodayWords(80),
        deviceClient.getWordBooks(),
      ]);
      const items = Array.isArray(today.items) ? today.items : [];
      setQueue(items);
      setCursor(0);
      setRevealed(false);
      setUsingCache(false);
      if (today.stats) {
        setStats(today.stats);
        setDailyNew(today.stats.daily_new ?? today.stats.daily_count ?? 15);
        setDailyRev(today.stats.daily_review_max ?? 60);
      }
      setBooks(Array.isArray(bookRes.items) ? bookRes.items : []);
      saveTodayCache({
        book: today.book || 'cet6',
        bookTitle: today.book_title || today.book || '词书',
        cachedAt: Date.now(),
        items,
      });
    } catch {
      const cached = loadTodayCache();
      if (cached) {
        setQueue(cached.items);
        setUsingCache(true);
      }
    } finally {
      setLoading(false);
    }
  }, [notify]);

  useEffect(() => {
    if (online) {
      void loadFromDevice();
    } else {
      setUsingCache(true);
    }
  }, [online, syncTick, loadFromDevice]);

  const loadBrowse = useCallback(async () => {
    if (!online) return;
    try {
      const res = await deviceClient.browseWordBook(browseBook, 0, 40, searchQ.trim());
      setBrowseItems(Array.isArray(res.items) ? res.items : []);
      setBrowseTotal(res.total ?? 0);
    } catch {
      setBrowseItems([]);
      setBrowseTotal(0);
    }
  }, [online, browseBook, searchQ]);

  useEffect(() => {
    if (sub === 'notebook' && online) {
      void loadBrowse();
    }
  }, [sub, online, loadBrowse]);

  const currentCard = useMemo(
    () => (queue.length > 0 ? queue[cursor % queue.length] : null),
    [queue, cursor],
  );

  const handleGrade = async (grade: WordReviewGrade) => {
    if (!currentCard) return;
    const card = currentCard;
    const isRequeue = !!card.is_requeue;
    const rqCount = card.requeue_count ?? 0;

    // Local same-session re-queue mirrors firmware behavior
    setQueue((prev) => {
      const next = prev.slice();
      if (rqCount < 3 && (grade === 'unknown' || grade === 'fuzzy')) {
        const gap = grade === 'unknown' ? 3 : 6;
        const pos = Math.min(cursor + 1 + gap, next.length);
        next.splice(pos, 0, {
          ...card,
          is_requeue: true,
          requeue_count: rqCount + 1,
        });
      }
      return next;
    });
    setCursor((c) => c + 1);
    setRevealed(false);

    if (isRequeue) return;

    if (online) {
      try {
        const r = await deviceClient.reviewWordBySpelling(card.spelling, grade);
        setStats((s) =>
          s
            ? {
                ...s,
                today_reviewed: r.today_reviewed,
                streak_days: r.streak_days,
              }
            : s,
        );
        return;
      } catch {
        /* fallback to offline queue */
      }
    }
    const pending = enqueueOfflineReview(card.spelling, grade);
    setPendingCount(pending.length);
    setUsingCache(true);
  };

  const handleToggleStar = async (item: WordItem) => {
    if (!online) {
      notify('离线模式暂不支持修改生词本', 'err');
      return;
    }
    try {
      if (item.in_notebook) {
        await deviceClient.removeNotebookWord(item.spelling);
        notify(`已移出生词本：${item.spelling}`, 'ok');
      } else {
        await deviceClient.upsertNotebookWord(item);
        notify(`已收藏进生词本：${item.spelling}`, 'ok');
      }
      setQueue((prev) =>
        prev.map((w) =>
          w.spelling.toLowerCase() === item.spelling.toLowerCase()
            ? { ...w, in_notebook: !item.in_notebook }
            : w,
        ),
      );
      if (sub === 'notebook') void loadBrowse();
    } catch (e) {
      notify(e instanceof Error ? e.message : '操作失败', 'err');
    }
  };

  const handlePushDesktop = async (item: WordItem, speak = false) => {
    if (!online) {
      notify('请先连接设备', 'err');
      return;
    }
    try {
      await deviceClient.pushWordToDesktop(item, speak);
      notify(`已推送「${item.spelling}」到桌面屏幕`, 'ok');
    } catch (e) {
      notify(e instanceof Error ? e.message : '推送失败', 'err');
    }
  };

  const handleSpeak = async (spelling: string) => {
    if (!online) {
      notify('请先连接设备朗读', 'err');
      return;
    }
    try {
      await deviceClient.speakVoice({ text: spelling, lang: 'en', tone: 'calm' });
      notify(`设备正在朗读 ${spelling}`, 'ok');
    } catch (e) {
      notify(e instanceof Error ? e.message : '语音未配置', 'err');
    }
  };

  const handleUploadFile = async () => {
    const f = fileRef.current?.files?.[0];
    if (!f) {
      notify('请先选择 .jsonl / .json / .csv 词书文件', 'err');
      return;
    }
    const slug = (upName.trim() || f.name.replace(/\.[^.]+$/, ''))
      .replace(/[^a-zA-Z0-9_-]/g, '_')
      .slice(0, 30);
    if (!slug) {
      notify('请输入有效的英文/数字词书代号', 'err');
      return;
    }
    setUpBusy(true);
    try {
      const txt = await f.text();
      const { jsonl, count } = convertTextToJsonl(txt, f.name, upTitle.trim() || slug);
      if (count === 0) throw new Error('未解析出有效词条');
      await deviceClient.uploadWordBook(slug, jsonl, true);
      notify(`上传成功：${slug}（${count} 词，已自动切换）`, 'ok');
      setUpName('');
      setUpTitle('');
      if (fileRef.current) fileRef.current.value = '';
      setTimeout(() => void loadFromDevice(), 600);
    } catch (e) {
      notify(e instanceof Error ? e.message : '上传失败', 'err');
    } finally {
      setUpBusy(false);
    }
  };

  const handleAiFill = async () => {
    const sp = nbSpelling.trim();
    if (!sp) {
      notify('先输入单词拼写再让 AI 补全', 'err');
      return;
    }
    if (!online) {
      notify('需要连接设备调用 AI', 'err');
      return;
    }
    setAiBusy(true);
    try {
      const prompt = `请严格只返回一段 JSON（不要 Markdown 代码块），字段为 phonetic, meaning, example, example_cn, note，为英文单词 "${sp}" 生成简明英美音标、中文词性释义、1句实用英文例句及中文翻译和简短助记。`;
      const res = await deviceClient.sendAiChat(prompt);
      const raw = res.reply || res.text || '';
      const m = raw.match(/\{[\s\S]*\}/);
      if (!m) throw new Error('AI 未返回标准 JSON');
      const obj = JSON.parse(m[0]) as Record<string, string>;
      if (obj.phonetic) setNbPhonetic(obj.phonetic);
      if (obj.meaning) setNbMeaning(obj.meaning);
      if (obj.example) setNbExample(obj.example);
      if (obj.example_cn) setNbExampleCn(obj.example_cn);
      if (obj.note) setNbNote(obj.note);
      notify('AI 已自动补全释义与例句', 'ok');
    } catch (e) {
      notify(e instanceof Error ? e.message : 'AI 补全失败', 'err');
    } finally {
      setAiBusy(false);
    }
  };

  const handleAddNotebook = async () => {
    const sp = nbSpelling.trim();
    if (!sp) {
      notify('请输入单词拼写', 'err');
      return;
    }
    try {
      await deviceClient.upsertNotebookWord({
        spelling: sp,
        phonetic: nbPhonetic.trim(),
        meaning: nbMeaning.trim(),
        example: nbExample.trim(),
        example_cn: nbExampleCn.trim(),
        note: nbNote.trim(),
      });
      notify(`已存入生词本：${sp}`, 'ok');
      setNbSpelling('');
      setNbPhonetic('');
      setNbMeaning('');
      setNbExample('');
      setNbExampleCn('');
      setNbNote('');
      void loadBrowse();
      void loadFromDevice();
    } catch (e) {
      notify(e instanceof Error ? e.message : '保存失败', 'err');
    }
  };

  const handleExportMemory = async () => {
    try {
      const data = await deviceClient.exportWordMemory();
      const blob = new Blob([JSON.stringify(data, null, 2)], {
        type: 'application/json',
      });
      const a = document.createElement('a');
      a.href = URL.createObjectURL(blob);
      a.download = `todohelper-memory-${new Date().toISOString().slice(0, 10)}.json`;
      a.click();
      notify('记忆曲线已导出', 'ok');
    } catch (e) {
      notify(e instanceof Error ? e.message : '导出失败', 'err');
    }
  };

  const handleImportMemory = async (file: File) => {
    try {
      const txt = await file.text();
      const r = await deviceClient.importWordMemory(txt);
      notify(`已合并 ${r.merged} 条记忆记录`, 'ok');
      void loadFromDevice();
    } catch (e) {
      notify(e instanceof Error ? e.message : '导入失败', 'err');
    }
  };

  return (
    <div className="words-view">
      {/* Overview Bento */}
      <section className="bento spotlight stagger-item" {...spot} style={idx(0)}>
        <div className="ov-head">
          <div style={{ minWidth: 0 }}>
            <div className="ov-kicker">SD Lexicon · SSP-MMC</div>
            <div className="ov-title">
              {stats?.book_title || loadTodayCache()?.bookTitle || '未加载词书'}
            </div>
          </div>
          <div className="ov-actions">
            {usingCache && (
              <span className="status-pill warn cache-pill">
                <CloudOff size={11} /> 离线缓存
              </span>
            )}
            <button
              type="button"
              className="btn sm"
              disabled={!online || loading}
              onClick={() => void loadFromDevice()}
            >
              {loading ? <PrismSpinner size={13} /> : <RefreshCw size={13} />}{' '}
              {pendingCount > 0 ? `同步(${pendingCount})` : '刷新'}
            </button>
          </div>
        </div>

        <div className="ov-grid">
          <div className="kv-cell stagger-item" style={idx(0)}>
            <div className="kv-k">今日已学</div>
            <div className="kv-v mono">{stats?.today_reviewed ?? 0}</div>
          </div>
          <div className="kv-cell stagger-item" style={idx(1)}>
            <div className="kv-k">连击天数</div>
            <div className="kv-v mono is-success">
              {stats?.streak_days ?? 0}
              <span style={{ fontSize: 10, fontWeight: 500 }}> 天</span>
            </div>
          </div>
          <div className="kv-cell stagger-item" style={idx(2)}>
            <div className="kv-k">待复习</div>
            <div className="kv-v mono is-cool">{stats?.due ?? 0}</div>
          </div>
          <div className="kv-cell stagger-item" style={idx(3)}>
            <div className="kv-k">生词本</div>
            <div className="kv-v mono">{stats?.notebook_count ?? 0}</div>
          </div>
        </div>
      </section>

      {/* Sub-navigation */}
      <div className="subtab-group">
        {(
          [
            ['study', '今日刷词'],
            ['books', '词书管理'],
            ['notebook', '生词/搜词'],
            ['plan', '计划/备份'],
          ] as Array<[SubTab, string]>
        ).map(([id, label]) => (
          <button
            key={id}
            type="button"
            className={`subtab${sub === id ? ' active' : ''}`}
            aria-pressed={sub === id}
            onClick={() => setSub(id)}
          >
            {label}
          </button>
        ))}
      </div>

      {/* 1. Study Flashcards */}
      {sub === 'study' && (
        <section className="bento spotlight stack-col" {...spot}>
          {currentCard ? (
            <>
              <div className="fc-meta">
                <span className="mono">
                  第 {(cursor % queue.length) + 1} / {queue.length} 张
                  {currentCard.is_requeue
                    ? ` · 回炉 #${currentCard.requeue_count ?? 0}`
                    : ''}
                </span>
                <span className="mono">
                  Lv.{currentCard.level ?? 0} · 半衰期{' '}
                  {(currentCard.halflife ?? 0).toFixed(1)}d
                </span>
              </div>

              <div
                key={`${cursor}-${currentCard.spelling}`}
                className="flashcard"
                role="button"
                tabIndex={0}
                aria-pressed={revealed}
                aria-label={`${currentCard.spelling}，轻触翻转查看释义`}
                onClick={() => setRevealed((r) => !r)}
                onKeyDown={(e) => e.key === 'Enter' && setRevealed((r) => !r)}
              >
                <div className={`flashcard-inner${revealed ? ' revealed' : ''}`}>
                  <div className="flashcard-face front">
                    <div className="fc-front-top">
                      <span className="fc-kicker">Obsidian Words</span>
                      <span className="fc-kicker">
                        {currentCard.is_requeue ? 'Requeue' : 'Front'}
                      </span>
                    </div>
                    <div className="fc-word-wrap">
                      <div className="fc-word">{currentCard.spelling}</div>
                      {currentCard.phonetic && (
                        <div className="fc-phonetic mono">{currentCard.phonetic}</div>
                      )}
                    </div>
                    <div className="fc-hint">轻触翻转查看释义与例句</div>
                  </div>

                  <div className="flashcard-face back">
                    <div className="fc-back-head">
                      <span className="fc-back-word">{currentCard.spelling}</span>
                      {currentCard.phonetic && (
                        <span className="fc-back-phon mono">{currentCard.phonetic}</span>
                      )}
                    </div>
                    <div className="fc-back-scroll">
                      <div className="fc-meaning">
                        {currentCard.meaning || '（暂无释义）'}
                      </div>
                      {currentCard.example && (
                        <div className="fc-example">{currentCard.example}</div>
                      )}
                      {currentCard.example_cn && (
                        <div className="fc-example-cn">{currentCard.example_cn}</div>
                      )}
                      {currentCard.note && (
                        <div className="fc-note">笔记 · {currentCard.note}</div>
                      )}
                    </div>
                    <div className="fc-back-foot">轻触返回 · 选择记忆评分</div>
                  </div>
                </div>
              </div>

              {revealed && (
                <div className="grade-row">
                  <button
                    type="button"
                    className="btn danger grade-btn"
                    style={idx(0)}
                    onClick={() => void handleGrade('unknown')}
                  >
                    不认识
                  </button>
                  <button
                    type="button"
                    className="btn grade-btn fuzzy"
                    style={idx(1)}
                    onClick={() => void handleGrade('fuzzy')}
                  >
                    模糊
                  </button>
                  <button
                    type="button"
                    className="btn primary grade-btn"
                    style={idx(2)}
                    onClick={() => void handleGrade('known')}
                  >
                    认识
                  </button>
                </div>
              )}

              <div className="card-tools">
                <button
                  type="button"
                  className="btn sm"
                  onClick={() => void handleSpeak(currentCard.spelling)}
                >
                  <Volume2 size={14} /> 设备朗读
                </button>
                <button
                  type="button"
                  className="btn sm"
                  onClick={() => void handleToggleStar(currentCard)}
                >
                  <Star
                    size={14}
                    fill={currentCard.in_notebook ? '#fbbf24' : 'none'}
                    color={currentCard.in_notebook ? '#fbbf24' : 'currentColor'}
                  />
                  {currentCard.in_notebook ? '已收藏' : '生词本'}
                </button>
                <button
                  type="button"
                  className="btn sm"
                  onClick={() => void handlePushDesktop(currentCard, true)}
                >
                  <MonitorUp size={14} /> 推到桌面
                </button>
              </div>
            </>
          ) : (
            <div className="words-empty">
              <div className="empty-orb">
                <BookOpen size={22} strokeWidth={1.6} />
              </div>
              <div className="empty-title">暂无可背单词</div>
              <div className="empty-sub">
                连接设备同步今日词表，或在「词书管理」中切换一本词书
              </div>
            </div>
          )}
        </section>
      )}

      {/* 2. Wordbooks Management & Streaming Upload */}
      {sub === 'books' && (
        <>
          <section
            className="bento spotlight stack-col stagger-item"
            {...spot}
            style={idx(0)}
          >
            <div className="panel-head">
              <BookOpen size={14} /> SD 卡词书
              <span className="panel-count">{books.length} 本</span>
            </div>
            {books.length === 0 && (
              <div className="hint">设备尚未返回词书列表，连接后会自动载入。</div>
            )}
            {books.map((b, i) => (
              <div
                key={b.name}
                className={`book-row stagger-item${b.is_active ? ' active' : ''}`}
                style={idx(i)}
              >
                <div className="row-main">
                  <div className="row-title">
                    <span>{b.title}</span>
                    {b.is_active && <span className="book-tag">当前</span>}
                  </div>
                  <div className="row-sub mono">
                    {b.name} · {b.word_count} 词 · {formatBytes(b.file_size)}
                  </div>
                </div>
                <div className="row-actions">
                  {!b.is_active && (
                    <button
                      type="button"
                      className="btn sm primary"
                      disabled={!online}
                      onClick={async () => {
                        try {
                          await deviceClient.selectWordBook(b.name);
                          notify(`正在切换词书：${b.title}`, 'ok');
                          setTimeout(() => void loadFromDevice(), 600);
                        } catch (e) {
                          notify(e instanceof Error ? e.message : '切换失败', 'err');
                        }
                      }}
                    >
                      切换
                    </button>
                  )}
                  {!b.is_builtin && !b.is_notebook && (
                    <button
                      type="button"
                      className="btn sm danger icon-only"
                      disabled={!online}
                      aria-label={`删除词书 ${b.title}`}
                      onClick={async () => {
                        try {
                          await deviceClient.deleteWordBook(b.name);
                          notify(`已删除 ${b.name}`, 'ok');
                          void loadFromDevice();
                        } catch (e) {
                          notify(e instanceof Error ? e.message : '删除失败', 'err');
                        }
                      }}
                    >
                      <Trash2 size={13} />
                    </button>
                  )}
                </div>
              </div>
            ))}
          </section>

          <section
            className="bento spotlight stack-col stagger-item"
            {...spot}
            style={idx(1)}
          >
            <div className="panel-head">
              <Upload size={14} /> 从手机导入词书到 SD 卡
            </div>
            <div className="hint">
              支持 .jsonl / .json / .csv / .tsv（App 自动规范化并 4KB 流式写入设备 SD
              卡，最高支持 12,000 词）
            </div>
            <div className="grid-2">
              <input
                className="input"
                placeholder="词书代号（如 ielts）"
                value={upName}
                onChange={(e) => setUpName(e.target.value)}
              />
              <input
                className="input"
                placeholder="展示标题（如 雅思核心）"
                value={upTitle}
                onChange={(e) => setUpTitle(e.target.value)}
              />
            </div>
            <input
              ref={fileRef}
              type="file"
              className="file-field"
              accept=".jsonl,.json,.csv,.tsv,.txt"
            />
            <button
              type="button"
              className="btn primary"
              disabled={!online || upBusy}
              onClick={() => void handleUploadFile()}
            >
              {upBusy && <PrismSpinner size={13} />}
              {upBusy ? '流式上传中…' : '转换并上传至设备'}
            </button>
          </section>
        </>
      )}

      {/* 3. Notebook & Search */}
      {sub === 'notebook' && (
        <>
          <section
            className="bento spotlight stack-col stagger-item"
            {...spot}
            style={idx(0)}
          >
            <div className="panel-head">
              <Sparkles size={14} /> 新增生词 · AI 一键补全
            </div>
            <div style={{ display: 'flex', gap: 6 }}>
              <input
                className="input"
                style={{ flex: 1, minWidth: 0 }}
                placeholder="输入英文单词"
                value={nbSpelling}
                onChange={(e) => setNbSpelling(e.target.value)}
              />
              <button
                type="button"
                className="btn sm"
                disabled={!online || aiBusy}
                onClick={() => void handleAiFill()}
              >
                {aiBusy ? <PrismSpinner size={13} /> : <Sparkles size={13} />}{' '}
                {aiBusy ? '补全中' : 'AI 补全'}
              </button>
            </div>
            <div className="grid-2">
              <input
                className="input"
                placeholder="音标"
                value={nbPhonetic}
                onChange={(e) => setNbPhonetic(e.target.value)}
              />
              <input
                className="input"
                placeholder="释义"
                value={nbMeaning}
                onChange={(e) => setNbMeaning(e.target.value)}
              />
            </div>
            <input
              className="input"
              placeholder="英文例句（可选）"
              value={nbExample}
              onChange={(e) => setNbExample(e.target.value)}
            />
            <input
              className="input"
              placeholder="例句中文（可选）"
              value={nbExampleCn}
              onChange={(e) => setNbExampleCn(e.target.value)}
            />
            <input
              className="input"
              placeholder="助记笔记（可选）"
              value={nbNote}
              onChange={(e) => setNbNote(e.target.value)}
            />
            <div className="card-tools">
              <button
                type="button"
                className="btn sm primary"
                disabled={!online}
                onClick={() => void handleAddNotebook()}
              >
                <Plus size={13} /> 存入生词本
              </button>
              <button
                type="button"
                className="btn sm"
                disabled={!online || !nbSpelling.trim()}
                onClick={() =>
                  void handlePushDesktop(
                    {
                      spelling: nbSpelling.trim(),
                      phonetic: nbPhonetic.trim(),
                      meaning: nbMeaning.trim(),
                      example: nbExample.trim(),
                      example_cn: nbExampleCn.trim(),
                      note: nbNote.trim(),
                    },
                    true,
                  )
                }
              >
                <MonitorUp size={13} /> 推到桌面
              </button>
            </div>
          </section>

          <section
            className="bento spotlight stack-col stagger-item"
            {...spot}
            style={idx(1)}
          >
            <div className="panel-head">
              <Search size={14} /> 生词本 / 词书检索
              <span className="panel-count">匹配 {browseTotal}</span>
            </div>
            <div style={{ display: 'flex', gap: 6 }}>
              <select
                className="input"
                style={{ width: 124, flexShrink: 0 }}
                value={browseBook}
                onChange={(e) => setBrowseBook(e.target.value)}
              >
                <option value="notebook">我的生词本</option>
                {books
                  .filter((b) => b.name !== 'notebook')
                  .map((b) => (
                    <option key={b.name} value={b.name}>
                      {b.title}
                    </option>
                  ))}
              </select>
              <input
                className="input"
                style={{ flex: 1, minWidth: 0 }}
                placeholder="搜索拼写或释义…"
                value={searchQ}
                onChange={(e) => setSearchQ(e.target.value)}
              />
              <button
                type="button"
                className="btn sm icon-only"
                aria-label="搜索"
                onClick={() => void loadBrowse()}
              >
                <Search size={13} />
              </button>
            </div>
            <div className="hint">
              共匹配 {browseTotal} 词（显示前 {browseItems.length} 条）
            </div>
            {browseItems.map((it, i) => (
              <div
                key={`${it.id}-${it.spelling}`}
                className="browse-row stagger-item"
                style={idx(i)}
              >
                <div className="row-main">
                  <div className="browse-word">
                    <span>{it.spelling}</span>
                    <em className="mono">{it.phonetic}</em>
                  </div>
                  <div className="browse-meaning">{it.meaning}</div>
                </div>
                <div className="row-actions">
                  <button
                    type="button"
                    className="btn sm icon-only"
                    title="推到桌面"
                    aria-label={`推送 ${it.spelling} 到桌面`}
                    onClick={() => void handlePushDesktop(it, true)}
                  >
                    <MonitorUp size={13} />
                  </button>
                  {browseBook === 'notebook' && (
                    <button
                      type="button"
                      className="btn sm danger icon-only"
                      aria-label={`移出生词本 ${it.spelling}`}
                      onClick={async () => {
                        await deviceClient.removeNotebookWord(it.spelling);
                        notify(`已删除 ${it.spelling}`, 'ok');
                        void loadBrowse();
                      }}
                    >
                      <Trash2 size={13} />
                    </button>
                  )}
                </div>
              </div>
            ))}
          </section>
        </>
      )}

      {/* 4. Plan & Cross-Book Memory Backup */}
      {sub === 'plan' && (
        <section
          className="bento spotlight stack-col stagger-item"
          {...spot}
          style={idx(0)}
        >
          <div className="panel-head">每日学习配额</div>
          <div className="grid-2">
            <label className="field-label">
              每日新词上限
              <input
                type="number"
                className="input mono"
                min={1}
                max={200}
                value={dailyNew}
                onChange={(e) => setDailyNew(Number(e.target.value) || 15)}
              />
            </label>
            <label className="field-label">
              每日复习上限
              <input
                type="number"
                className="input mono"
                min={5}
                max={300}
                value={dailyRev}
                onChange={(e) => setDailyRev(Number(e.target.value) || 60)}
              />
            </label>
          </div>
          <button
            type="button"
            className="btn primary"
            disabled={!online}
            onClick={async () => {
              try {
                await deviceClient.updateWordConfig({
                  daily_new: dailyNew,
                  daily_review_max: dailyRev,
                });
                notify('学习配额已同步至设备', 'ok');
                void loadFromDevice();
              } catch (e) {
                notify(e instanceof Error ? e.message : '保存失败', 'err');
              }
            }}
          >
            保存学习计划
          </button>

          <div className="stack-col seam-top" style={{ paddingTop: 10 }}>
            <div className="panel-head">
              跨书记忆曲线档案
              <span className="panel-count mono">
                已追踪 {stats?.memory_total ?? 0} 词
              </span>
            </div>
            <div className="hint">
              按单词拼写永久保存 SSP-MMC 半衰期与难度，切换词书自动继承；可随时导出备份或在换卡后合并恢复。
            </div>
            <div className="mem-actions">
              <button
                type="button"
                className="btn sm"
                disabled={!online}
                onClick={() => void handleExportMemory()}
              >
                <Download size={13} /> 导出记忆 JSON
              </button>
              <button
                type="button"
                className="btn sm"
                disabled={!online}
                onClick={() => memFileRef.current?.click()}
              >
                <Upload size={13} /> 导入/合并记忆
              </button>
              <input
                ref={memFileRef}
                type="file"
                accept=".json"
                hidden
                onChange={(e) => {
                  const f = e.target.files?.[0];
                  if (f) void handleImportMemory(f);
                  e.target.value = '';
                }}
              />
            </div>
          </div>
        </section>
      )}
    </div>
  );
}
