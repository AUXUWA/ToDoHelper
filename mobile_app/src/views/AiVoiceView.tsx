import React, { useEffect, useRef, useState } from 'react';
import { Volume2, Send, Trash2, Sparkles, Copy, Check, RefreshCw } from 'lucide-react';
import { AiMessage, deviceClient } from '../api/device';
import { PrismSpinner } from '../components/PrismSpinner';
import { useSpotlight } from '../hooks/useSpotlight';

interface Props {
  notify: (msg: string, kind?: 'ok' | 'err') => void;
}

const TONES = [
  { id: 'calm', label: '平稳' },
  { id: 'tsundere', label: '傲娇' },
  { id: 'angry', label: '生气' },
  { id: 'surprised', label: '惊讶' },
  { id: 'proud', label: '得意' },
  { id: 'mock', label: '嘲讽' },
  { id: 'command', label: '命令' },
  { id: 'quip', label: '吐槽' },
];

const LANGS = [
  { id: 'zh', label: '中文' },
  { id: 'ja', label: '日文' },
  { id: 'en', label: '英文' },
  { id: 'auto', label: '自动' },
];

const QUICK_PROMPTS = [
  '今天有什么课？',
  '今天有哪些待办？',
  '帮我开启 25 分钟专注',
  '给我讲个冷笑话',
];

function renderFormattedText(content: string): React.ReactNode {
  const parts = content.split(/(```[\s\S]*?```)/g);
  return parts.map((part, idx) => {
    if (part.startsWith('```') && part.endsWith('```')) {
      const inner = part.replace(/^```[^\n]*\n?/, '').replace(/```$/, '');
      return (
        <code key={idx} className="msg-code">
          {inner}
        </code>
      );
    }
    return <React.Fragment key={idx}>{part}</React.Fragment>;
  });
}

export const AiVoiceView: React.FC<Props> = ({ notify }) => {
  const [subMode, setSubMode] = useState<'chat' | 'tts'>('chat');
  const [tone, setTone] = useState('calm');
  const [lang, setLang] = useState('zh');
  const [speakText, setSpeakText] = useState('');
  const [speaking, setSpeaking] = useState(false);

  const [messages, setMessages] = useState<AiMessage[]>([]);
  const [prompt, setPrompt] = useState('');
  const [chatBusy, setChatBusy] = useState(false);
  const [copiedIdx, setCopiedIdx] = useState<number | null>(null);

  const logEndRef = useRef<HTMLDivElement | null>(null);
  const speakSpot = useSpotlight<HTMLFormElement>();
  const chatSpot = useSpotlight<HTMLElement>();

  const loadHistory = async () => {
    try {
      const data = await deviceClient.getAiHistory();
      const list = data?.items ?? data?.messages ?? [];
      setMessages(Array.isArray(list) ? list : []);
    } catch {
      /* ignore if AI not configured */
    }
  };

  useEffect(() => {
    void loadHistory();
  }, []);

  useEffect(() => {
    if (subMode === 'chat') {
      logEndRef.current?.scrollIntoView({ behavior: 'smooth', block: 'end' });
    }
  }, [messages, chatBusy, subMode]);

  const handleSpeak = async (e: React.FormEvent) => {
    e.preventDefault();
    const clean = speakText.trim();
    if (!clean) return;
    setSpeaking(true);
    try {
      await deviceClient.speakVoice({
        text: clean,
        tone,
        lang,
        split: 'cut5',
      });
      notify('已发送到设备喇叭播放', 'ok');
      setSpeakText('');
    } catch (err) {
      notify(err instanceof Error ? err.message : '播报失败', 'err');
    } finally {
      setSpeaking(false);
    }
  };

  const submitChat = async () => {
    const clean = prompt.trim();
    if (!clean || chatBusy) return;
    setPrompt('');
    setMessages((prev) => [...prev, { role: 'user', content: clean }]);
    setChatBusy(true);
    try {
      const res = await deviceClient.sendAiChat(clean);
      const reply = res?.reply ?? res?.text ?? '（无回复内容）';
      setMessages((prev) => [...prev, { role: 'assistant', content: reply }]);
    } catch (err) {
      notify(err instanceof Error ? err.message : 'AI 对话失败', 'err');
    } finally {
      setChatBusy(false);
    }
  };

  const handleChat = (e: React.FormEvent) => {
    e.preventDefault();
    void submitChat();
  };

  const handleClear = async () => {
    try {
      await deviceClient.clearAiHistory();
      setMessages([]);
      notify('已清空 AI 对话历史', 'ok');
    } catch (err) {
      notify(err instanceof Error ? err.message : '清空失败', 'err');
    }
  };

  const handleCopy = async (text: string, idx: number) => {
    try {
      await navigator.clipboard.writeText(text);
      setCopiedIdx(idx);
      window.setTimeout(() => setCopiedIdx(null), 1500);
    } catch {
      notify('复制失败', 'err');
    }
  };

  const visibleMessages = messages.filter((m) => m.role !== 'system');

  return (
    <div className="ai-workspace">
      {/* RikkaHub-style Mode Switcher */}
      <div
        className="seg"
        style={
          {
            '--seg-count': 2,
            '--seg-idx': subMode === 'chat' ? 0 : 1,
          } as React.CSSProperties
        }
      >
        <button
          type="button"
          className={subMode === 'chat' ? 'active' : ''}
          onClick={() => setSubMode('chat')}
        >
          AI 对话{visibleMessages.length > 0 ? ` (${visibleMessages.length})` : ''}
        </button>
        <button
          type="button"
          className={subMode === 'tts' ? 'active' : ''}
          onClick={() => setSubMode('tts')}
        >
          远程语音播报
        </button>
      </div>

      {subMode === 'chat' ? (
        <section
          className="bento spotlight ai-chat-shell stagger-item"
          style={{ '--i': 0 } as React.CSSProperties}
          {...chatSpot}
        >
          <div className="bento-head" style={{ marginBottom: 8 }}>
            <div className="bento-title">
              <Sparkles size={15} color="var(--accent)" /> DeepSeek 助手
            </div>
            <div style={{ display: 'flex', gap: 6 }}>
              <button
                type="button"
                className="btn sm"
                onClick={() => void loadHistory()}
                aria-label="刷新对话"
              >
                <RefreshCw size={13} />
              </button>
              <button
                type="button"
                className="btn sm"
                onClick={() => void handleClear()}
                disabled={visibleMessages.length === 0}
              >
                <Trash2 size={13} /> 清空
              </button>
            </div>
          </div>

          <div className="chat-log">
            {visibleMessages.length === 0 && !chatBusy ? (
              <div className="chat-empty" style={{ margin: 'auto 0' }}>
                <div className="chat-empty-mark" aria-hidden="true">
                  <Sparkles size={18} color="var(--accent)" />
                </div>
                <div className="chat-empty-title">与桌面 DeepSeek 对话</div>
                <div className="hint">支持查询课表、管理待办、开启番茄专注与生词本</div>
              </div>
            ) : (
              visibleMessages.map((m, i) => (
                <div
                  key={i}
                  className={`msg-row ${m.role}`}
                  style={{ '--i': Math.min(i, 6) } as React.CSSProperties}
                >
                  {m.role === 'assistant' && (
                    <div className="msg-meta">
                      <span className="msg-avatar" aria-hidden="true">
                        <Sparkles size={10} />
                      </span>
                      <span>DeepSeek</span>
                      <button
                        type="button"
                        className="msg-copy-btn"
                        onClick={() => void handleCopy(m.content, i)}
                        aria-label="复制回复"
                      >
                        {copiedIdx === i ? <Check size={11} /> : <Copy size={11} />}
                        {copiedIdx === i ? '已复制' : '复制'}
                      </button>
                    </div>
                  )}
                  <div className="msg-bubble">{renderFormattedText(m.content)}</div>
                </div>
              ))
            )}

            {chatBusy && (
              <div className="msg-row assistant">
                <div className="msg-bubble typing" role="status" aria-live="polite" style={{ display: 'inline-flex', alignItems: 'center', gap: 8 }}>
                  <PrismSpinner size={13} />
                  <span>正在思考…</span>
                </div>
              </div>
            )}
            <div ref={logEndRef} />
          </div>

          <div className="quick-row" role="group" aria-label="快捷指令">
            {QUICK_PROMPTS.map((q) => (
              <button
                key={q}
                type="button"
                className="quick-pill"
                disabled={chatBusy}
                onClick={() => setPrompt(q)}
              >
                {q}
              </button>
            ))}
          </div>

          <form className="ai-pill-composer" onSubmit={handleChat}>
            <textarea
              rows={1}
              value={prompt}
              onChange={(e) => setPrompt(e.target.value)}
              onKeyDown={(e) => {
                if (e.key === 'Enter' && !e.shiftKey) {
                  e.preventDefault();
                  void submitChat();
                }
              }}
              placeholder="发消息给设备 AI…"
              disabled={chatBusy}
            />
            <button
              type="submit"
              className="btn primary ai-pill-send"
              disabled={chatBusy || !prompt.trim()}
              aria-label={chatBusy ? '等待回复' : '发送'}
            >
              {chatBusy ? <PrismSpinner size={15} /> : <Send size={15} />}
            </button>
          </form>
        </section>
      ) : (
        <form
          className="bento spotlight stagger-item"
          style={{ '--i': 0 } as React.CSSProperties}
          onSubmit={handleSpeak}
          {...speakSpot}
        >
          <div className="bento-head">
            <div className="bento-title">
              <Volume2 size={15} color="var(--accent)" /> 远程语音播报
            </div>
            <span className="hint">设备喇叭实时发声</span>
          </div>

          <div className="stagger-item" style={{ '--i': 1 } as React.CSSProperties}>
            <div className="eyebrow">情绪语气</div>
            <div className="grid-4 ai-pad-grid">
              {TONES.map((t) => (
                <button
                  key={t.id}
                  type="button"
                  className={`pad-btn compact ${tone === t.id ? 'active' : ''}`}
                  onClick={() => setTone(t.id)}
                >
                  {t.label}
                </button>
              ))}
            </div>
          </div>

          <div className="stagger-item" style={{ '--i': 2 } as React.CSSProperties}>
            <div className="eyebrow" style={{ marginTop: 14 }}>
              语言
            </div>
            <div className="grid-4 ai-pad-grid">
              {LANGS.map((l) => (
                <button
                  key={l.id}
                  type="button"
                  className={`pad-btn compact ${lang === l.id ? 'active' : ''}`}
                  onClick={() => setLang(l.id)}
                >
                  {l.label}
                </button>
              ))}
            </div>
          </div>

          <div className="ai-speak-row" style={{ marginTop: 16 }}>
            <input
              className="input"
              value={speakText}
              onChange={(e) => setSpeakText(e.target.value)}
              maxLength={511}
              placeholder="输入想让桌面助手念出的话…"
            />
            <button
              type="submit"
              className="btn primary"
              disabled={speaking || !speakText.trim()}
            >
              {speaking ? (
                <>
                  <PrismSpinner size={13} /> 合成中…
                </>
              ) : (
                '播报'
              )}
            </button>
          </div>
        </form>
      )}
    </div>
  );
};
