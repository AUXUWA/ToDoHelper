import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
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

interface Props {
  online: boolean;
  syncTick: number;
  notify: (msg: string, kind?: 'ok' | 'err') => void;
}

type SubTab = 'study' | 'books' | 'notebook' | 'plan';

export function WordsView({ online, syncTick, notify }: Props) {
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
    <div style={{ display: 'flex', flexDirection: 'column', gap: 12 }}>
      {/* Overview Bento */}
      <section className="bento">
        <div
          style={{
            display: 'flex',
            alignItems: 'center',
            justifyContent: 'space-between',
            gap: 8,
          }}
        >
          <div>
            <div style={{ fontSize: 11, color: 'var(--muted)', letterSpacing: '.06em' }}>
              自维护 SD 词库 · SSP-MMC
            </div>
            <div style={{ fontSize: 16, fontWeight: 600, marginTop: 2 }}>
              {stats?.book_title || loadTodayCache()?.bookTitle || '未加载词书'}
            </div>
          </div>
          <div style={{ display: 'flex', gap: 6, alignItems: 'center' }}>
            {usingCache && (
              <span
                className="status-pill warn"
                style={{ fontSize: 11, padding: '4px 8px' }}
              >
                <CloudOff size={12} /> 离线缓存
              </span>
            )}
            <button
              type="button"
              className="btn sm"
              disabled={!online || loading}
              onClick={() => void loadFromDevice()}
            >
              <RefreshCw size={13} /> {pendingCount > 0 ? `同步(${pendingCount})` : '刷新'}
            </button>
          </div>
        </div>

        <div
          style={{
            display: 'grid',
            gridTemplateColumns: 'repeat(4, 1fr)',
            gap: 8,
            marginTop: 12,
          }}
        >
          <div className="kv-cell">
            <div className="kv-k">今日已学</div>
            <div className="kv-v">{stats?.today_reviewed ?? 0}</div>
          </div>
          <div className="kv-cell">
            <div className="kv-k">连击天数</div>
            <div className="kv-v">{stats?.streak_days ?? 0}天</div>
          </div>
          <div className="kv-cell">
            <div className="kv-k">待复习</div>
            <div className="kv-v">{stats?.due ?? 0}</div>
          </div>
          <div className="kv-cell">
            <div className="kv-k">生词本</div>
            <div className="kv-v">{stats?.notebook_count ?? 0}</div>
          </div>
        </div>
      </section>

      {/* Sub-navigation */}
      <div style={{ display: 'grid', gridTemplateColumns: 'repeat(4, 1fr)', gap: 6 }}>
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
            className={`btn sm ${sub === id ? 'primary' : ''}`}
            onClick={() => setSub(id)}
          >
            {label}
          </button>
        ))}
      </div>

      {/* 1. Study Flashcards */}
      {sub === 'study' && (
        <section className="bento" style={{ display: 'flex', flexDirection: 'column', gap: 12 }}>
          {currentCard ? (
            <>
              <div
                style={{
                  display: 'flex',
                  justifyContent: 'space-between',
                  fontSize: 12,
                  color: 'var(--muted)',
                }}
              >
                <span>
                  第 {(cursor % queue.length) + 1} / {queue.length} 张
                  {currentCard.is_requeue ? ` · 错词回炉 #${currentCard.requeue_count}` : ''}
                </span>
                <span>
                  Lv.{currentCard.level ?? 0} · 半衰期 {(currentCard.halflife ?? 0).toFixed(1)}天
                </span>
              </div>

              <div
                role="button"
                tabIndex={0}
                onClick={() => setRevealed((r) => !r)}
                onKeyDown={(e) => e.key === 'Enter' && setRevealed((r) => !r)}
                style={{
                  minHeight: 200,
                  padding: '22px 16px',
                  borderRadius: 12,
                  border: '1px solid var(--border)',
                  background: 'var(--surface-2)',
                  display: 'flex',
                  flexDirection: 'column',
                  justifyContent: 'center',
                  alignItems: 'center',
                  textAlign: 'center',
                  cursor: 'pointer',
                  gap: 8,
                }}
              >
                <div style={{ fontSize: 28, fontWeight: 700, letterSpacing: '-0.02em' }}>
                  {currentCard.spelling}
                </div>
                {currentCard.phonetic && (
                  <div style={{ fontSize: 14, color: 'var(--muted)' }}>
                    {currentCard.phonetic}
                  </div>
                )}

                {revealed ? (
                  <div
                    style={{
                      marginTop: 10,
                      width: '100%',
                      borderTop: '1px solid var(--border)',
                      paddingTop: 12,
                      display: 'flex',
                      flexDirection: 'column',
                      gap: 6,
                    }}
                  >
                    <div style={{ fontSize: 16, fontWeight: 500 }}>
                      {currentCard.meaning || '（暂无释义）'}
                    </div>
                    {currentCard.example && (
                      <div style={{ fontSize: 13, color: 'var(--text-sub)', marginTop: 4 }}>
                        {currentCard.example}
                      </div>
                    )}
                    {currentCard.example_cn && (
                      <div style={{ fontSize: 12.5, color: 'var(--muted)' }}>
                        {currentCard.example_cn}
                      </div>
                    )}
                    {currentCard.note && (
                      <div style={{ fontSize: 12, color: '#fbbf24', marginTop: 4 }}>
                        笔记：{currentCard.note}
                      </div>
                    )}
                  </div>
                ) : (
                  <div style={{ fontSize: 12, color: 'var(--muted)', marginTop: 16 }}>
                    轻触卡片翻转查看释义与例句
                  </div>
                )}
              </div>

              {revealed && (
                <div style={{ display: 'grid', gridTemplateColumns: 'repeat(3, 1fr)', gap: 8 }}>
                  <button
                    type="button"
                    className="btn danger"
                    onClick={() => void handleGrade('unknown')}
                  >
                    不认识
                  </button>
                  <button
                    type="button"
                    className="btn"
                    style={{ borderColor: 'rgba(251,191,36,.45)', color: '#fde68a' }}
                    onClick={() => void handleGrade('fuzzy')}
                  >
                    模糊
                  </button>
                  <button
                    type="button"
                    className="btn primary"
                    onClick={() => void handleGrade('known')}
                  >
                    认识
                  </button>
                </div>
              )}

              <div style={{ display: 'flex', gap: 8, flexWrap: 'wrap' }}>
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
            <div style={{ textAlign: 'center', padding: '28px 12px', color: 'var(--muted)' }}>
              <BookOpen size={28} style={{ opacity: 0.5, marginBottom: 8 }} />
              <div>暂无可背单词，请连接设备同步或切换词书</div>
            </div>
          )}
        </section>
      )}

      {/* 2. Wordbooks Management & Streaming Upload */}
      {sub === 'books' && (
        <>
          <section className="bento" style={{ display: 'flex', flexDirection: 'column', gap: 8 }}>
            <div style={{ fontSize: 13, fontWeight: 600 }}>SD 卡词书列表（{books.length} 本）</div>
            {books.map((b) => (
              <div
                key={b.name}
                style={{
                  display: 'flex',
                  alignItems: 'center',
                  justifyContent: 'space-between',
                  gap: 8,
                  padding: '10px 12px',
                  borderRadius: 10,
                  border: `1px solid ${b.is_active ? 'rgba(96,165,250,.45)' : 'var(--border)'}`,
                  background: 'var(--surface-2)',
                }}
              >
                <div style={{ minWidth: 0 }}>
                  <div style={{ fontSize: 14, fontWeight: 600 }}>
                    {b.title} {b.is_active ? '· 当前' : ''}
                  </div>
                  <div style={{ fontSize: 11.5, color: 'var(--muted)' }}>
                    {b.name} · {b.word_count} 词 · {formatBytes(b.file_size)}
                  </div>
                </div>
                <div style={{ display: 'flex', gap: 6 }}>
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
                      className="btn sm danger"
                      disabled={!online}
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

          <section className="bento" style={{ display: 'flex', flexDirection: 'column', gap: 8 }}>
            <div style={{ fontSize: 13, fontWeight: 600 }}>
              <Upload size={14} style={{ verticalAlign: -2, marginRight: 6 }} />
              从手机导入词书到 SD 卡
            </div>
            <div style={{ fontSize: 12, color: 'var(--muted)' }}>
              支持 .jsonl / .json / .csv / .tsv（App 自动规范化并 4KB 流式写入设备 SD 卡，最高支持 12,000 词）
            </div>
            <div style={{ display: 'grid', gridTemplateColumns: '1fr 1fr', gap: 8 }}>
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
              accept=".jsonl,.json,.csv,.tsv,.txt"
              style={{ fontSize: 12, color: 'var(--muted)' }}
            />
            <button
              type="button"
              className="btn primary"
              disabled={!online || upBusy}
              onClick={() => void handleUploadFile()}
            >
              {upBusy ? '流式上传中…' : '转换并上传至设备'}
            </button>
          </section>
        </>
      )}

      {/* 3. Notebook & Search */}
      {sub === 'notebook' && (
        <>
          <section className="bento" style={{ display: 'flex', flexDirection: 'column', gap: 8 }}>
            <div style={{ fontSize: 13, fontWeight: 600 }}>新增生词（支持 AI 一键补全）</div>
            <div style={{ display: 'flex', gap: 6 }}>
              <input
                className="input"
                style={{ flex: 1 }}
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
                <Sparkles size={13} /> {aiBusy ? '补全中' : 'AI 补全'}
              </button>
            </div>
            <div style={{ display: 'grid', gridTemplateColumns: '1fr 1fr', gap: 6 }}>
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
            <div style={{ display: 'flex', gap: 8 }}>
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

          <section className="bento" style={{ display: 'flex', flexDirection: 'column', gap: 8 }}>
            <div style={{ display: 'flex', gap: 6 }}>
              <select
                className="input"
                style={{ width: 130 }}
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
                style={{ flex: 1 }}
                placeholder="搜索拼写或释义…"
                value={searchQ}
                onChange={(e) => setSearchQ(e.target.value)}
              />
              <button
                type="button"
                className="btn sm"
                onClick={() => void loadBrowse()}
              >
                <Search size={13} />
              </button>
            </div>
            <div style={{ fontSize: 11.5, color: 'var(--muted)' }}>
              共匹配 {browseTotal} 词（显示前 {browseItems.length} 条）
            </div>
            {browseItems.map((it) => (
              <div
                key={`${it.id}-${it.spelling}`}
                style={{
                  padding: '10px 12px',
                  borderRadius: 10,
                  border: '1px solid var(--border)',
                  background: 'var(--surface-2)',
                  display: 'flex',
                  justifyContent: 'space-between',
                  gap: 8,
                  alignItems: 'center',
                }}
              >
                <div style={{ minWidth: 0 }}>
                  <div style={{ fontWeight: 600, fontSize: 14 }}>
                    {it.spelling}{' '}
                    <span style={{ fontSize: 12, color: 'var(--muted)', fontWeight: 400 }}>
                      {it.phonetic}
                    </span>
                  </div>
                  <div style={{ fontSize: 12.5, color: 'var(--text-sub)', marginTop: 2 }}>
                    {it.meaning}
                  </div>
                </div>
                <div style={{ display: 'flex', gap: 6, flexShrink: 0 }}>
                  <button
                    type="button"
                    className="btn sm"
                    onClick={() => void handlePushDesktop(it, true)}
                    title="推到桌面"
                  >
                    <MonitorUp size={13} />
                  </button>
                  {browseBook === 'notebook' && (
                    <button
                      type="button"
                      className="btn sm danger"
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
        <section className="bento" style={{ display: 'flex', flexDirection: 'column', gap: 10 }}>
          <div style={{ fontSize: 13, fontWeight: 600 }}>每日学习配额</div>
          <div style={{ display: 'grid', gridTemplateColumns: '1fr 1fr', gap: 8 }}>
            <label style={{ fontSize: 12, color: 'var(--muted)' }}>
              每日新词上限
              <input
                type="number"
                className="input"
                min={1}
                max={200}
                value={dailyNew}
                onChange={(e) => setDailyNew(Number(e.target.value) || 15)}
                style={{ marginTop: 4 }}
              />
            </label>
            <label style={{ fontSize: 12, color: 'var(--muted)' }}>
              每日复习上限
              <input
                type="number"
                className="input"
                min={5}
                max={300}
                value={dailyRev}
                onChange={(e) => setDailyRev(Number(e.target.value) || 60)}
                style={{ marginTop: 4 }}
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

          <div
            style={{
              borderTop: '1px solid var(--border)',
              paddingTop: 10,
              display: 'flex',
              flexDirection: 'column',
              gap: 8,
            }}
          >
            <div style={{ fontSize: 13, fontWeight: 600 }}>
              跨书记忆曲线档案（已追踪 {stats?.memory_total ?? 0} 词）
            </div>
            <div style={{ fontSize: 12, color: 'var(--muted)' }}>
              按单词拼写永久保存 SSP-MMC 半衰期与难度，切换词书自动继承；可随时导出备份或在换卡后合并恢复。
            </div>
            <div style={{ display: 'flex', gap: 8 }}>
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
