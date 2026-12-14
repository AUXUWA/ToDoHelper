export type ThemeMode = 'liquid-dark' | 'liquid-light' | 'oled';
export type AccentId = 'sky' | 'violet' | 'emerald' | 'amber' | 'rose' | 'mono';
export type GlassLevel = 'rich' | 'lite';

export interface ThemePrefs {
  mode: ThemeMode;
  accent: AccentId;
  glass: GlassLevel;
}

export interface AccentSpec {
  id: AccentId;
  label: string;
  swatch: string;
  darkAccent: string;
  darkRgb: string;
  lightAccent: string;
  lightRgb: string;
  orbA: string;
  orbB: string;
}

export const ACCENT_PRESETS: AccentSpec[] = [
  {
    id: 'sky',
    label: '晴空蓝',
    swatch: '#38bdf8',
    darkAccent: '#5cc8ff',
    darkRgb: '92, 200, 255',
    lightAccent: '#0284c7',
    lightRgb: '2, 132, 199',
    orbA: 'rgba(56, 189, 248, 0.24)',
    orbB: 'rgba(139, 92, 246, 0.2)',
  },
  {
    id: 'violet',
    label: '极光紫',
    swatch: '#a78bfa',
    darkAccent: '#b49bff',
    darkRgb: '180, 155, 255',
    lightAccent: '#7c3aed',
    lightRgb: '124, 58, 237',
    orbA: 'rgba(167, 139, 250, 0.26)',
    orbB: 'rgba(56, 189, 248, 0.2)',
  },
  {
    id: 'emerald',
    label: '翠玉绿',
    swatch: '#34d399',
    darkAccent: '#3ee0a8',
    darkRgb: '62, 224, 168',
    lightAccent: '#059669',
    lightRgb: '5, 150, 105',
    orbA: 'rgba(52, 211, 153, 0.24)',
    orbB: 'rgba(56, 189, 248, 0.18)',
  },
  {
    id: 'amber',
    label: '琥珀金',
    swatch: '#fbbf24',
    darkAccent: '#fcd34d',
    darkRgb: '252, 211, 77',
    lightAccent: '#d97706',
    lightRgb: '217, 119, 6',
    orbA: 'rgba(251, 191, 36, 0.22)',
    orbB: 'rgba(251, 113, 133, 0.18)',
  },
  {
    id: 'rose',
    label: '珊瑚粉',
    swatch: '#fb7185',
    darkAccent: '#ff8da1',
    darkRgb: '255, 141, 161',
    lightAccent: '#e11d48',
    lightRgb: '225, 29, 72',
    orbA: 'rgba(251, 113, 133, 0.24)',
    orbB: 'rgba(167, 139, 250, 0.2)',
  },
  {
    id: 'mono',
    label: '极简银',
    swatch: '#e4e4e7',
    darkAccent: '#f4f4f5',
    darkRgb: '244, 244, 245',
    lightAccent: '#18181b',
    lightRgb: '24, 24, 27',
    orbA: 'rgba(255, 255, 255, 0.14)',
    orbB: 'rgba(148, 163, 184, 0.14)',
  },
];

const STORAGE_KEY = 'th_mobile_theme_v1';

const DEFAULT_PREFS: ThemePrefs = {
  mode: 'liquid-dark',
  accent: 'sky',
  glass: 'rich',
};

export function loadThemePrefs(): ThemePrefs {
  try {
    const raw = localStorage.getItem(STORAGE_KEY);
    if (!raw) return DEFAULT_PREFS;
    const parsed = JSON.parse(raw) as Partial<ThemePrefs>;
    const mode: ThemeMode =
      parsed.mode === 'liquid-light' || parsed.mode === 'oled' || parsed.mode === 'liquid-dark'
        ? parsed.mode
        : DEFAULT_PREFS.mode;
    const accent: AccentId = ACCENT_PRESETS.some((a) => a.id === parsed.accent)
      ? (parsed.accent as AccentId)
      : DEFAULT_PREFS.accent;
    const glass: GlassLevel = parsed.glass === 'lite' ? 'lite' : 'rich';
    return { mode, accent, glass };
  } catch {
    return DEFAULT_PREFS;
  }
}

export function applyThemePrefs(prefs: ThemePrefs): void {
  const root = document.documentElement;
  root.dataset.theme = prefs.mode;
  root.dataset.glass = prefs.glass;
  root.dataset.accent = prefs.accent;

  const spec = ACCENT_PRESETS.find((a) => a.id === prefs.accent) ?? ACCENT_PRESETS[0];
  const isLight = prefs.mode === 'liquid-light';
  const accentColor = isLight ? spec.lightAccent : spec.darkAccent;
  const accentRgb = isLight ? spec.lightRgb : spec.darkRgb;

  root.style.setProperty('--accent', accentColor);
  root.style.setProperty('--accent-rgb', accentRgb);
  root.style.setProperty('--orb-a', spec.orbA);
  root.style.setProperty('--orb-b', spec.orbB);

  const metaTheme = document.querySelector('meta[name="theme-color"]');
  if (metaTheme) {
    metaTheme.setAttribute(
      'content',
      isLight ? '#edf2f9' : prefs.mode === 'oled' ? '#000000' : '#080a10',
    );
  }
}

export function saveThemePrefs(prefs: ThemePrefs): void {
  try {
    localStorage.setItem(STORAGE_KEY, JSON.stringify(prefs));
  } catch {
    /* ignore storage quota errors */
  }
  applyThemePrefs(prefs);
}

export function initTheme(): ThemePrefs {
  const prefs = loadThemePrefs();
  applyThemePrefs(prefs);
  return prefs;
}
