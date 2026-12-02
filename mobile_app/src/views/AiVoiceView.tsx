import React, { useEffect, useState } from 'react';
import { Volume2, Send, Trash2, Sparkles } from 'lucide-react';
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

/** Prompt-only shortcuts: they never trigger a request, they just prefill the composer. */
const QUICK_PROMPTS = ['今天有什么安排？', '给我讲个冷笑话', '现在几点了？', '用一句话夸夸我'];

export const AiVoiceView: React.FC<Props> = ({ notify }) => {
  const [tone, setTone] = useState('calm');
  const [lang, setLang] = useState('zh');
  const [speakText, setSpeakText] = useState('');
  const [speaking, setSpeaking] = useState(false);

  const [messages, setMessages] = useState<AiMessage[]>([]);
  const [prompt, setPrompt] = useState('');
  const [chatBusy, setChatBusy] = useState(false);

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

  const handleChat = async (e: React.FormEvent) => {
    e.preventDefault();
    const clean = prompt.trim();
    if (!clean) return;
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

  const handleClear = async () => {
    try {
      await deviceClient.clearAiHistory();
      setMessages([]);
      notify('已清空 AI 对话历史', 'ok');
    } catch (err) {
      notify(err instanceof Error ? err.message : '清空失败', 'err');
    }
  };

  return (
    <>
      {/* Remote TTS Speak Studio Bento */}
      <form
        className="bento spotlight stagger-item"
        style={{ '--i': 0 } as React.CSSProperties}
        onSubmit={handleSpeak}
        {...speakSpot}
      >
        <div className="bento-head">
          <div className="bento-title">
            <Volume2 size={15} /> 远程语音播报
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
          <div className="eyebrow" style={{ marginTop: 12 }}>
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

        <div className="ai-speak-row">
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

      {/* AI Chat Bento */}
      <section
        className="bento spotlight stagger-item"
        style={{ '--i': 1 } as React.CSSProperties}
        {...chatSpot}
      >
        <div className="bento-head">
          <div className="bento-title">
            <Sparkles size={15} /> 设备 AI 对话
          </div>
          <button
            type="button"
            className="btn sm"
            onClick={() => void handleClear()}
            disabled={messages.length === 0}
          >
            <Trash2 size={13} /> 清空
          </button>
        </div>

        <div className="chat-log">
          {messages.length === 0 && !chatBusy ? (
            <div className="chat-empty">
              <div className="chat-empty-mark" aria-hidden="true">
                <Sparkles size={16} />
              </div>
              <div className="chat-empty-title">与设备上的 DeepSeek 对话</div>
              <div className="hint">消息会同步显示到桌面屏幕上</div>
            </div>
          ) : (
            messages
              .filter((m) => m.role !== 'system')
              .map((m, i) => (
                <div
                  key={i}
                  className={`bubble ${m.role}`}
                  style={{ '--i': Math.min(i, 6) } as React.CSSProperties}
                >
                  {m.content}
                </div>
              ))
          )}
          {chatBusy && (
            <div className="bubble assistant typing" role="status" aria-live="polite">
              <PrismSpinner size={13} />
              <span>正在思考</span>
              <span className="caret" aria-hidden="true" />
            </div>
          )}
        </div>

        <div className="quick-row" role="group" aria-label="快捷指令">
          {QUICK_PROMPTS.map((q) => (
            <button
              key={q}
              type="button"
              className="quick-pill sheen"
              disabled={chatBusy}
              onClick={() => setPrompt(q)}
            >
              {q}
            </button>
          ))}
        </div>

        <form className="ai-composer" onSubmit={handleChat}>
          <input
            className="input"
            value={prompt}
            onChange={(e) => setPrompt(e.target.value)}
            placeholder="发消息给设备 AI…"
            disabled={chatBusy}
          />
          <button
            type="submit"
            className="btn primary send-btn"
            disabled={chatBusy || !prompt.trim()}
            aria-label={chatBusy ? '等待回复' : '发送'}
          >
            {chatBusy ? <PrismSpinner size={15} /> : <Send size={15} />}
          </button>
        </form>
      </section>
    </>
  );
};
