import React, { useEffect, useMemo, useRef, useState } from 'react';
import {
  ChevronDown,
  ChevronUp,
  ExternalLink,
  Globe,
  Monitor,
  RefreshCw,
  Settings2,
} from 'lucide-react';
import type { SiteSummary } from '../api/device';
import { PrismSpinner } from './PrismSpinner';
import { useSpotlight } from '../hooks/useSpotlight';

interface Props {
  summary: SiteSummary | null;
  onCast: () => void;
  onRefresh: () => Promise<void>;
  onSaveUrl: (url: string) => Promise<void>;
  staggerIndex?: number;
}

interface HeatmapCell {
  key: string;
  idx: number;
  level: number;
  dateStr: string;
}

function parseIsoUtcMs(ymd?: string): number {
  if (!ymd) return Number.NaN;
  const m = /^(\d{4})-(\d{2})-(\d{2})/.exec(ymd.trim());
  if (!m) return Number.NaN;
  return Date.UTC(Number(m[1]), Number(m[2]) - 1, Number(m[3]));
}

function fmtUtcYmd(ms: number): string {
  const d = new Date(ms);
  const y = d.getUTCFullYear();
  const m = String(d.getUTCMonth() + 1).padStart(2, '0');
  const day = String(d.getUTCDate()).padStart(2, '0');
  return `${y}-${m}-${day}`;
}

function safeHttpUrl(raw?: string): string {
  if (!raw) return '';
  const trimmed = raw.trim();
  return /^https?:\/\//i.test(trimmed) ? trimmed : '';
}

export const SiteCard: React.FC<Props> = ({
  summary,
  onCast,
  onRefresh,
  onSaveUrl,
  staggerIndex = 7,
}) => {
  const spot = useSpotlight<HTMLElement>();
  const hmWrapRef = useRef<HTMLDivElement>(null);

  const [busySync, setBusySync] = useState(false);
  const [busyCfg, setBusyCfg] = useState(false);
  const [selectedIdx, setSelectedIdx] = useState<number>(-1);
  const [expandedSlug, setExpandedSlug] = useState<string | null>(null);
  const [cfgOpen, setCfgOpen] = useState(false);
  const [siteUrl, setSiteUrl] = useState(summary?.site_url || '');

  useEffect(() => {
    if (summary?.site_url) {
      setSiteUrl(summary.site_url);
    }
  }, [summary?.site_url]);

  const gh = summary?.github;
  const blog = summary?.blog;

  const cells = useMemo<HeatmapCell[]>(() => {
    const levels = Array.isArray(gh?.levels) ? gh.levels : [];
    let toMs = parseIsoUtcMs(gh?.to);
    if (!Number.isFinite(toMs) && Number.isFinite(parseIsoUtcMs(gh?.from)) && levels.length > 0) {
      toMs = parseIsoUtcMs(gh?.from) + (levels.length - 1) * 86400000;
    }

    const out: HeatmapCell[] = [];
    if (!gh?.valid || levels.length === 0 || !Number.isFinite(toMs)) {
      for (let i = 0; i < 52 * 7; i++) {
        out.push({ key: `empty-${i}`, idx: -1, level: 0, dateStr: '' });
      }
      return out;
    }

    const lastIdx = levels.length - 1;
    const lastWday = new Date(toMs).getUTCDay();
    const lastPos = 51 * 7 + lastWday;

    for (let col = 0; col < 52; col++) {
      for (let row = 0; row < 7; row++) {
        const pos = col * 7 + row;
        const delta = lastPos - pos;
        const idx = lastIdx - delta;
        if (idx >= 0 && idx < levels.length) {
          const lvl = Math.max(0, Math.min(4, Number(levels[idx]) || 0));
          const dateStr = fmtUtcYmd(toMs - delta * 86400000);
          out.push({ key: `${col}-${row}`, idx, level: lvl, dateStr });
        } else {
          out.push({ key: `${col}-${row}`, idx: -1, level: 0, dateStr: '' });
        }
      }
    }
    return out;
  }, [gh]);

  useEffect(() => {
    if (gh?.valid && gh.levels.length > 0) {
      setSelectedIdx((prev) =>
        prev >= 0 && prev < gh.levels.length ? prev : gh.levels.length - 1,
      );
    } else {
      setSelectedIdx(-1);
    }
  }, [gh?.valid, gh?.levels?.length]);

  useEffect(() => {
    const el = hmWrapRef.current;
    if (el && gh?.valid) {
      el.scrollLeft = el.scrollWidth;
    }
  }, [gh?.valid, gh?.to]);

  const selectedCell = useMemo(
    () => (selectedIdx >= 0 ? cells.find((c) => c.idx === selectedIdx) ?? null : null),
    [cells, selectedIdx],
  );

  const handleRefresh = async () => {
    if (busySync) return;
    setBusySync(true);
    try {
      await onRefresh();
    } finally {
      window.setTimeout(() => setBusySync(false), 2500);
    }
  };

  const handleSaveCfg = async (e: React.FormEvent) => {
    e.preventDefault();
    const trimmed = siteUrl.trim();
    if (!trimmed) return;
    setBusyCfg(true);
    try {
      await onSaveUrl(trimmed);
      setCfgOpen(false);
    } finally {
      setBusyCfg(false);
    }
  };

  const srcBadge = !summary
    ? '未支持'
    : summary.refreshing || busySync
      ? '同步中'
      : blog?.valid
        ? blog.from_rss_fallback
          ? 'RSS'
          : 'JSON'
        : gh?.valid
          ? 'GitHub'
          : '未同步';

  const posts = Array.isArray(blog?.posts) ? blog.posts : [];

  return (
    <section
      className="bento stagger-item spotlight"
      style={{ '--i': staggerIndex } as React.CSSProperties}
      {...spot}
    >
      <div className="bento-head">
        <div className="bento-title" style={{ minWidth: 0 }}>
          <Globe size={15} color="var(--success)" />
          <span style={{ overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap' }}>
            {gh?.valid && gh.username ? `@${gh.username}` : '站点动态 · 博客 & GitHub'}
          </span>
          <span className={`chip ${blog?.from_rss_fallback ? 'pri-1' : ''}`}>{srcBadge}</span>
        </div>
        <div style={{ display: 'flex', gap: 6, flexShrink: 0 }}>
          <button type="button" className="btn sm" onClick={onCast} title="切设备屏幕到站点动态">
            <Monitor size={12} /> 上屏
          </button>
          <button
            type="button"
            className="btn sm icon-only"
            disabled={busySync}
            onClick={() => void handleRefresh()}
            title="刷新站点动态"
            aria-label="刷新站点动态"
          >
            {busySync ? <PrismSpinner size={13} /> : <RefreshCw size={13} />}
          </button>
        </div>
      </div>

      {/* Stats chips */}
      {summary ? (
        <div className="site-chip-row">
          {gh?.valid ? (
            <>
              <span className="chip site-chip-ok">全年 {gh.total} 提交</span>
              <span className="chip">当前连更 {gh.streak_current} 天</span>
              <span className="chip">最长连更 {gh.streak_longest} 天</span>
              <span className="chip">今日 {gh.today_count}</span>
              <span className="chip">活跃 {gh.active_days} 天</span>
            </>
          ) : (
            <span className="chip">GitHub 热力图等待同步</span>
          )}
        </div>
      ) : (
        <div style={{ fontSize: 12.5, color: 'var(--muted)', marginBottom: 8 }}>
          当前设备固件未提供站点动态接口，或暂未获取到缓存。
        </div>
      )}

      {/* 52x7 Heatmap */}
      <div className="site-hm-wrap" ref={hmWrapRef}>
        <div className="site-hm-grid" role="grid" aria-label="GitHub 贡献热力图">
          {cells.map((c) =>
            c.idx >= 0 ? (
              <button
                key={c.key}
                type="button"
                className={`site-hm-cell l${c.level}${c.idx === selectedIdx ? ' sel' : ''}`}
                title={`${c.dateStr} · 等级 ${c.level}`}
                aria-label={`${c.dateStr} 等级 ${c.level}`}
                onClick={() => setSelectedIdx(c.idx)}
              />
            ) : (
              <span key={c.key} className="site-hm-cell empty" aria-hidden="true" />
            ),
          )}
        </div>
      </div>

      <div className="site-hm-foot">
        <span className="mono" style={{ fontSize: 11.5 }}>
          {selectedCell
            ? `${selectedCell.dateStr} · 等级 ${selectedCell.level}`
            : gh?.valid
              ? '点击方格查看日期与等级'
              : '暂无热力图数据'}
        </span>
        <span className="site-hm-legend">
          <span>少</span>
          {[0, 1, 2, 3, 4].map((lv) => (
            <i key={lv} className={`l${lv}`} />
          ))}
          <span>多</span>
        </span>
      </div>

      {/* Blog posts */}
      <div className="site-blog-head">
        <span className="eyebrow" style={{ marginBottom: 0 }}>
          博客文章 {blog?.valid ? `(${blog.total_posts || posts.length})` : ''}
        </span>
        <button
          type="button"
          className="btn sm"
          style={{ minHeight: 28, padding: '0 9px', fontSize: 11.5 }}
          onClick={() => setCfgOpen((v) => !v)}
        >
          <Settings2 size={12} /> 站点地址
        </button>
      </div>

      {cfgOpen && (
        <form className="site-cfg-form" onSubmit={(e) => void handleSaveCfg(e)}>
          <input
            type="url"
            className="input"
            value={siteUrl}
            onChange={(e) => setSiteUrl(e.target.value)}
            placeholder="https://blog.example.com"
            aria-label="个人站点地址"
            style={{ minHeight: 36, fontSize: 13 }}
          />
          <button type="submit" className="btn sm primary" disabled={busyCfg}>
            {busyCfg ? '保存中…' : '保存并同步'}
          </button>
        </form>
      )}

      {posts.length === 0 ? (
        <div style={{ fontSize: 12.5, color: 'var(--muted)', marginTop: 8 }}>
          暂无公开博客文章，点击右上角刷新尝试同步。
        </div>
      ) : (
        <div className="site-post-list">
          {posts.map((post) => {
            const key = post.slug || post.title;
            const isOpen = expandedSlug === key;
            const safeUrl = safeHttpUrl(post.url);
            const isLife = post.category.includes('生活');
            return (
              <div key={key} className="site-post-card">
                <div className="site-post-meta">
                  <span className={`chip ${isLife ? 'site-cat-life' : 'site-cat-tech'}`}>
                    {post.category || '文章'}
                  </span>
                  {post.pinned && <span className="chip pri-1">置顶</span>}
                  {post.date && (
                    <span className="mono" style={{ fontSize: 11, color: 'var(--muted)' }}>
                      {post.date}
                    </span>
                  )}
                  <button
                    type="button"
                    className="site-post-toggle"
                    onClick={() => setExpandedSlug(isOpen ? null : key)}
                    aria-label={isOpen ? '收起摘要' : '展开摘要'}
                  >
                    {isOpen ? <ChevronUp size={14} /> : <ChevronDown size={14} />}
                  </button>
                </div>

                {safeUrl ? (
                  <a
                    className="site-post-link"
                    href={safeUrl}
                    target="_blank"
                    rel="noopener noreferrer"
                  >
                    <span>{post.title}</span>
                    <ExternalLink size={12} style={{ flexShrink: 0, opacity: 0.7 }} />
                  </a>
                ) : (
                  <div className="site-post-title">{post.title}</div>
                )}

                {isOpen && post.description && (
                  <div className="site-post-desc">{post.description}</div>
                )}
              </div>
            );
          })}
        </div>
      )}
    </section>
  );
};
