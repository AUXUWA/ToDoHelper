import React, { useEffect, useRef, useState } from 'react';

/**
 * Pure-white procedural "idle eyes" — a browser port of the firmware component
 * in `components/idle_face` (FR6). No bitmaps, no dependencies, one rAF loop.
 *
 * Motion model (deliberately close to the firmware):
 *   - every expression is a row of eight parameters, cross-faded from the value
 *     currently on screen (never a snap);
 *   - randomised blinking (single / double / partial / asymmetric) with a damped
 *     eyelid overshoot, plus volume-preserving squash & stretch;
 *   - 2-D gaze: slow Lissajous wander, scheduled glances (with occasional
 *     double-takes), micro-saccades and a light pointer follow on the stage;
 *   - breathing modulates both eye height and the whole pair's vertical offset;
 *   - the stage variant adds four mini-skits (wink / curious tilt / giggle /
 *     starry joy), sparkles, brows, motes and vector Zzz props;
 *   - pauses on `document.hidden` and when scrolled out of view;
 *   - `prefers-reduced-motion` renders one static frame of the current mood.
 */

export type IdleEyesState =
  | 'normal'
  | 'happy'
  | 'syncing'
  | 'thinking'
  | 'error'
  | 'sleepy'
  | 'listening'
  | 'focus';

export interface IdleEyesProps {
  /** Expression to play. */
  state?: IdleEyesState;
  /** `badge` is the compact 32px header mark, `stage` the full-size hero face. */
  variant?: 'badge' | 'stage';
  className?: string;
  /** Fired on tap/click (stage variant), after the playful feedback starts. */
  onTap?: () => void;
}

interface Geo {
  w: number;
  h: number;
  cx: [number, number];
  cy: number;
  rx: number;
  ry: number;
  stroke: number;
  pupil: number;
  travelX: number;
  travelY: number;
  props: boolean;
  browGap: number;
  browWidth: number;
}

const GEO: Record<'badge' | 'stage', Geo> = {
  badge: {
    w: 32,
    h: 32,
    cx: [9.4, 22.6],
    cy: 16,
    rx: 4.6,
    ry: 5.3,
    stroke: 1.7,
    pupil: 1.5,
    travelX: 1.5,
    travelY: 1.3,
    props: false,
    browGap: 3,
    browWidth: 4,
  },
  stage: {
    w: 100,
    h: 46,
    cx: [30, 70],
    cy: 23,
    rx: 13.2,
    ry: 15.4,
    stroke: 2.4,
    pupil: 4.1,
    travelX: 4.2,
    travelY: 3.8,
    props: true,
    browGap: 3.4,
    browWidth: 10.5,
  },
};

interface Face {
  open: number;
  dx: number;
  dy: number;
  arc: number;
  cross: number;
  eyeDy: number;
  brow: number;
  browAsym: number;
  pupil: number;
  sparkle: number;
  zzz: number;
  syncMix: number;
}

const FACES: Record<IdleEyesState, Face> = {
  normal: {
    open: 1, dx: 0, dy: 0, arc: 0, cross: 0, eyeDy: 0,
    brow: 0, browAsym: 0, pupil: 1, sparkle: 0, zzz: 0, syncMix: 0,
  },
  happy: {
    open: 0.6, dx: 0, dy: -0.18, arc: 1, cross: 0, eyeDy: -0.12,
    brow: 0.35, browAsym: 0, pupil: 0.9, sparkle: 0.9, zzz: 0, syncMix: 0,
  },
  syncing: {
    open: 1, dx: 0, dy: 0, arc: 0, cross: 0, eyeDy: 0,
    brow: 0, browAsym: 0, pupil: 1, sparkle: 0, zzz: 0, syncMix: 1,
  },
  thinking: {
    open: 0.92, dx: 0.35, dy: -0.55, arc: 0, cross: 0, eyeDy: -0.12,
    brow: 0.55, browAsym: 0.55, pupil: 0.95, sparkle: 0, zzz: 0, syncMix: 0,
  },
  error: {
    open: 0.95, dx: 0, dy: 0, arc: 0, cross: 1, eyeDy: 0.04,
    brow: -0.6, browAsym: 0.3, pupil: 0, sparkle: 0, zzz: 0, syncMix: 0,
  },
  sleepy: {
    open: 0.44, dx: 0, dy: 0.26, arc: 0, cross: 0, eyeDy: 0.34,
    brow: -0.35, browAsym: 0.16, pupil: 0.88, sparkle: 0, zzz: 1, syncMix: 0,
  },
  listening: {
    open: 1.12, dx: 0, dy: -0.12, arc: 0, cross: 0, eyeDy: -0.05,
    brow: 0.22, browAsym: 0.08, pupil: 0.86, sparkle: 0, zzz: 0, syncMix: 0,
  },
  focus: {
    open: 1.06, dx: 0.06, dy: -0.05, arc: 0, cross: 0, eyeDy: -0.03,
    brow: 0.18, browAsym: 0.08, pupil: 0.88, sparkle: 0, zzz: 0, syncMix: 0,
  },
};

type SkitKind = 'wink' | 'curious' | 'giggle' | 'starry';

const SKIT_DUR: Record<SkitKind, number> = {
  wink: 950,
  curious: 1250,
  giggle: 1500,
  starry: 1750,
};

interface Runtime {
  t: number;
  last: number;
  cur: Face;
  blink: {
    active: boolean;
    start: number;
    dur: number;
    depthL: number;
    depthR: number;
    next: number;
    chain: boolean;
    double: boolean;
  };
  look: { active: boolean; start: number; to: number; hold: number; next: number };
  sac: { start: number; dur: number; ax: number; ay: number; next: number };
  breathPeriod: number;
  breathPhase: number;
  skit: { kind: SkitKind | null; start: number; dur: number; next: number; last: SkitKind | null };
  poke: { kind: SkitKind; start: number; dur: number } | null;
  followX: number;
  followY: number;
  followTX: number;
  followTY: number;
  followOn: boolean;
}

interface Frame {
  openL: number;
  openR: number;
  dxL: number;
  dxR: number;
  dy: number;
  arc: number;
  cross: number;
  eyeDy: number;
  browL: number;
  browR: number;
  tilt: number;
  shake: number;
  drift: number;
  sparkle: number;
  zzz: number;
  mote: number;
  pupil: number;
}

const clamp = (v: number, lo: number, hi: number): number =>
  v < lo ? lo : v > hi ? hi : v;

const smooth = (t: number): number => {
  const x = clamp(t, 0, 1);
  return x * x * (3 - 2 * x);
};

/** easeOutBack: overshoots past 1, which is exactly the eyelid spring we want. */
const easeOutBack = (t: number, s: number): number => {
  const u = clamp(t, 0, 1) - 1;
  return 1 + (s + 1) * u * u * u + s * u * u;
};

const rand = (a: number, b: number): number => a + Math.random() * (b - a);

function createRuntime(): Runtime {
  return {
    t: 0,
    last: 0,
    cur: { ...FACES.normal },
    blink: {
      active: false,
      start: 0,
      dur: 150,
      depthL: 1,
      depthR: 1,
      next: rand(2600, 7500),
      chain: false,
      double: false,
    },
    look: { active: false, start: 0, to: 0, hold: 1200, next: rand(3000, 7000) },
    sac: {
      start: -9999,
      dur: 400,
      ax: 0,
      ay: 0,
      next: rand(1800, 5200),
    },
    breathPeriod: rand(12000, 19000),
    breathPhase: Math.random(),
    skit: { kind: null, start: 0, dur: 0, next: rand(2800, 5200), last: null },
    poke: null,
    followX: 0,
    followY: 0,
    followTX: 0,
    followTY: 0,
    followOn: false,
  };
}

/** Returns the closed fraction (~0..1.1) that each eyelid applies this frame. */
function updateBlink(st: Runtime, suppress: boolean): [number, number] {
  const b = st.blink;
  if (suppress) {
    b.active = false;
    if (b.next < st.t + 900) b.next = st.t + 900;
    return [0, 0];
  }
  if (!b.active) {
    if (st.t < b.next) return [0, 0];
    const slow = Math.random() < 0.09;
    const dur = slow ? rand(240, 380) : rand(110, 165);
    const depth = Math.random() < 0.28 ? rand(0.42, 0.62) : 1;
    const asym = Math.random() < 0.3 ? rand(0.12, 0.3) : 0;
    b.active = true;
    b.start = st.t;
    b.dur = dur;
    b.depthL = depth;
    b.depthR = depth * (1 - asym);
    b.double = !b.chain && Math.random() < 0.18;
    b.chain = false;
    return [0, 0];
  }
  const u = (st.t - b.start) / b.dur;
  if (u >= 1) {
    b.active = false;
    const wasChain = b.chain;
    b.chain = b.double && !wasChain;
    b.next = st.t + (b.chain ? 260 : rand(2600, 7500));
    b.double = false;
    return [0, 0];
  }
  const closePortion = 0.42;
  let amount: number;
  if (u < closePortion) {
    amount = smooth(u / closePortion);
  } else {
    // reopen with an overshoot so the lid settles instead of hitting a stop
    amount = 1 - easeOutBack((u - closePortion) / (1 - closePortion), 1.5);
  }
  return [amount * b.depthL, amount * b.depthR];
}

/** Scheduled glances: attack, hold, release, with a 22% double-take. */
function updateLook(st: Runtime): number {
  const l = st.look;
  if (!l.active) {
    if (st.t < l.next) return 0;
    l.active = true;
    l.start = st.t;
    l.to = (Math.random() < 0.5 ? -1 : 1) * rand(0.72, 0.95);
    l.hold = rand(900, 2000);
    return 0;
  }
  const attack = 190;
  const release = 280;
  const age = st.t - l.start;
  if (age < attack) return l.to * smooth(age / attack);
  if (age < attack + l.hold) return l.to;
  const rel = age - attack - l.hold;
  if (rel < release) return l.to * (1 - smooth(rel / release));
  l.active = false;
  l.next = st.t + rand(4000, 12000);
  if (Math.random() < 0.22) {
    const opposite = l.to > 0 ? -1 : 1;
    l.active = true;
    l.start = st.t;
    l.to = opposite * rand(0.55, 0.8);
    l.hold = rand(700, 1300);
  }
  return 0;
}

function updateSaccade(st: Runtime): void {
  const s = st.sac;
  if (st.t < s.next) return;
  s.start = st.t;
  s.dur = rand(220, 700);
  s.ax = rand(-0.1, 0.1);
  s.ay = rand(-0.08, 0.08);
  s.next = st.t + rand(1800, 5200);
}

function saccadeOffset(st: Runtime, t: number): number {
  const age = t - st.sac.start;
  if (age < 0 || age > st.sac.dur) return 0;
  return st.sac.ax * Math.sin((age / st.sac.dur) * Math.PI);
}

function startSkit(st: Runtime): void {
  const all: SkitKind[] = ['wink', 'curious', 'giggle', 'starry'];
  const pool = all.filter((k) => k !== st.skit.last);
  const kind = pool[Math.floor(Math.random() * pool.length)] ?? 'wink';
  st.skit.kind = kind;
  st.skit.start = st.t;
  st.skit.dur = SKIT_DUR[kind];
  st.skit.last = kind;
}

function updateSkit(st: Runtime, variant: 'badge' | 'stage'): void {
  if (st.poke) {
    if (st.t - st.poke.start > st.poke.dur) st.poke = null;
    return;
  }
  const s = st.skit;
  if (s.kind) {
    if (st.t - s.start > s.dur) {
      s.kind = null;
      s.next = st.t + rand(5500, 12500);
    }
    return;
  }
  if (variant === 'stage' && st.t >= s.next) startSkit(st);
}

interface SkitFrame {
  openMulL: number;
  openMulR: number;
  arc: number;
  tilt: number;
  bounce: number;
  sparkle: number;
  mote: number;
  pupil: number;
  dy: number;
}

function skitFrame(kind: SkitKind, u: number): SkitFrame {
  const out: SkitFrame = {
    openMulL: 1,
    openMulR: 1,
    arc: 0,
    tilt: 0,
    bounce: 0,
    sparkle: 0,
    mote: 0,
    pupil: 1,
    dy: 0,
  };
  if (kind === 'wink') {
    const close = u < 0.3 ? smooth(u / 0.3) : u < 0.72 ? 1 : 1 - smooth((u - 0.72) / 0.28);
    out.openMulL = 1 - 0.93 * close;
    out.tilt = -3.4 * close;
    out.sparkle = 0.9 * close;
    out.pupil = 1.12;
    return out;
  }
  if (kind === 'curious') {
    const e = Math.sin(Math.PI * Math.min(1, u / 0.86));
    out.openMulL = 1 + 0.14 * e;
    out.openMulR = 1 - 0.34 * e;
    out.tilt = -4.6 * e;
    out.mote = e;
    out.dy = -0.3 * e;
    out.pupil = 1 + 0.08 * e;
    return out;
  }
  if (kind === 'giggle') {
    const arc = smooth(Math.min(1, u * 3)) * (u > 0.9 ? Math.max(0, 1 - (u - 0.9) / 0.1) : 1);
    out.arc = arc;
    out.bounce = Math.abs(Math.sin(u * Math.PI * 3)) * 2.2 * arc;
    out.sparkle = arc * (0.5 + 0.5 * Math.abs(Math.sin(u * Math.PI * 3)));
    out.pupil = 0.92;
    return out;
  }
  // starry joy
  const e = Math.sin(Math.PI * Math.min(1, u / 0.9));
  out.openMulL = 1 + 0.2 * e;
  out.openMulR = 1 + 0.2 * e;
  out.sparkle = e;
  out.pupil = 1 + 0.18 * e;
  out.dy = -0.16 * e;
  out.bounce = -1.4 * e;
  return out;
}

function frameFrom(
  st: Runtime,
  state: IdleEyesState,
  variant: 'badge' | 'stage',
  dt: number,
): Frame {
  const target = FACES[state];
  const cur = st.cur;
  const k = dt > 0 ? 1 - Math.exp(-dt / 110) : 1;
  const lerp = (a: number, b: number): number => a + (b - a) * k;
  cur.open = lerp(cur.open, target.open);
  cur.dx = lerp(cur.dx, target.dx);
  cur.dy = lerp(cur.dy, target.dy);
  cur.arc = lerp(cur.arc, target.arc);
  cur.cross = lerp(cur.cross, target.cross);
  cur.eyeDy = lerp(cur.eyeDy, target.eyeDy);
  cur.brow = lerp(cur.brow, target.brow);
  cur.browAsym = lerp(cur.browAsym, target.browAsym);
  cur.pupil = lerp(cur.pupil, target.pupil);
  cur.sparkle = lerp(cur.sparkle, target.sparkle);
  cur.zzz = lerp(cur.zzz, target.zzz);
  cur.syncMix = lerp(cur.syncMix, target.syncMix);

  // ---- continuous behaviour layers ----
  let blinkL = 0;
  let blinkR = 0;
  let lookDx = 0;
  let sacDxL = 0;
  let sacDxR = 0;
  let sacDy = 0;
  let breath = 1;
  let skit: SkitFrame | null = null;

  if (dt > 0) {
    updateSaccade(st);
    // blinking would look wrong inside arcs / X eyes, so it yields to them
    const suppress = cur.arc > 0.45 || cur.cross > 0.25;
    [blinkL, blinkR] = updateBlink(st, suppress);
    lookDx = updateLook(st);
    sacDxL = saccadeOffset(st, st.t);
    sacDxR = saccadeOffset(st, st.t - 70);
    const sacAge = st.t - st.sac.start;
    sacDy =
      sacAge < 0 || sacAge > st.sac.dur
        ? 0
        : st.sac.ay * Math.sin((sacAge / st.sac.dur) * Math.PI);
    st.breathPhase = (st.breathPhase + dt / st.breathPeriod) % 1;
    breath = 1 + 0.03 * Math.sin(st.breathPhase * Math.PI * 2);
    // pointer follow eased at ~140 ms
    const kf = 1 - Math.exp(-dt / 140);
    st.followX += ((st.followOn ? st.followTX : 0) - st.followX) * kf;
    st.followY += ((st.followOn ? st.followTY : 0) - st.followY) * kf;
    if (variant === 'stage') {
      updateSkit(st, variant);
      const active = st.poke ?? st.skit;
      if (active.kind) {
        const u = (st.t - active.start) / active.dur;
        if (u >= 0 && u <= 1) skit = skitFrame(active.kind, u);
      }
    }
  }

  const arc = clamp(cur.arc + (skit?.arc ?? 0), 0, 1);
  const s = skit;
  const syncX = Math.cos((st.t / 1800) * Math.PI * 2) * 0.78 * cur.syncMix;
  const syncY = Math.sin((st.t / 1800) * Math.PI * 2) * 0.78 * cur.syncMix;

  const dxBase = clamp(cur.dx, -1, 1) + lookDx + st.followX * 0.55 + syncX;
  const dyBase = clamp(cur.dy, -1, 1) + sacDy + st.followY * 0.5 + syncY + (s?.dy ?? 0);

  const breathDy = Math.sin(st.breathPhase * Math.PI * 2) * 0.09;
  const cross = clamp(cur.cross, 0, 1);
  const shake = cross > 0.02 ? Math.sin(st.t / 420) * 1.7 * cross : 0;

  return {
    openL: clamp(cur.open * (1 - blinkL) * breath * (s?.openMulL ?? 1), 0.02, 1.3),
    openR: clamp(cur.open * (1 - blinkR) * breath * (s?.openMulR ?? 1), 0.02, 1.3),
    dxL: dxBase + sacDxL,
    dxR: dxBase + sacDxR,
    dy: dyBase,
    arc,
    cross,
    eyeDy: cur.eyeDy + breathDy + (s ? s.bounce / 9.5 : 0),
    browL: clamp(cur.brow + cur.browAsym / 2, -1, 1),
    browR: clamp(cur.brow - cur.browAsym / 2, -1, 1),
    tilt:
      (s?.tilt ?? 0) +
      (cross > 0.02 ? Math.sin(st.t / 520) * 2.6 * cross : 0) +
      (variant === 'stage' ? Math.sin(st.t / 7300) * 0.35 : 0),
    shake,
    drift:
      variant === 'stage'
        ? Math.sin(st.t / 6100) * 0.9 + Math.sin(st.t / 3700) * 0.5
        : Math.sin(st.t / 5200) * 0.15,
    sparkle: clamp(cur.sparkle + (s?.sparkle ?? 0), 0, 1),
    zzz: clamp(cur.zzz, 0, 1),
    mote: clamp(s?.mote ?? 0, 0, 1),
    pupil: clamp(cur.pupil * (s?.pupil ?? 1), 0.6, 1.4),
  };
}

interface Nodes {
  head: SVGGElement | null;
  eye: [SVGGElement | null, SVGGElement | null];
  outline: [SVGEllipseElement | null, SVGEllipseElement | null];
  arc: [SVGPathElement | null, SVGPathElement | null];
  pupil: [SVGCircleElement | null, SVGCircleElement | null];
  cross: [
    [SVGLineElement | null, SVGLineElement | null],
    [SVGLineElement | null, SVGLineElement | null],
  ];
  brow: [SVGPathElement | null, SVGPathElement | null];
  sparkle: [SVGPathElement | null, SVGPathElement | null, SVGPathElement | null];
  mote: [SVGCircleElement | null, SVGCircleElement | null, SVGCircleElement | null];
  zzz: SVGGElement | null;
  zzzGlyph: [SVGPathElement | null, SVGPathElement | null];
}

const STAR_PATH =
  'M0 -1 C0.09 -0.32 0.32 -0.09 1 0 C0.32 0.09 0.09 0.32 0 1 ' +
  'C-0.09 0.32 -0.32 0.09 -1 0 C-0.32 -0.09 -0.09 -0.32 0 -1 Z';

const Z_PATH = 'M0 0 H5.4 L0 5.4 H5.4';

const SPARKS: [number, number, number][] = [
  [16, 9, 4.3],
  [84, 11, 3.7],
  [50, 4.5, 3.1],
];

function useReducedMotion(): boolean {
  const [reduced, setReduced] = useState<boolean>(() =>
    typeof window !== 'undefined' && typeof window.matchMedia === 'function'
      ? window.matchMedia('(prefers-reduced-motion: reduce)').matches
      : false,
  );
  useEffect(() => {
    if (typeof window === 'undefined' || typeof window.matchMedia !== 'function') return;
    const mq = window.matchMedia('(prefers-reduced-motion: reduce)');
    const onChange = () => setReduced(mq.matches);
    mq.addEventListener('change', onChange);
    return () => mq.removeEventListener('change', onChange);
  }, []);
  return reduced;
}

export const IdleEyes: React.FC<IdleEyesProps> = ({
  state = 'normal',
  variant = 'badge',
  className = '',
  onTap,
}) => {
  const geo = GEO[variant];
  const reduced = useReducedMotion();
  const stateRef = useRef<IdleEyesState>(state);
  const stRef = useRef<Runtime | null>(null);
  if (!stRef.current) stRef.current = createRuntime();
  const visible = useRef(true);
  const svgEl = useRef<SVGSVGElement | null>(null);
  const staticPaintRef = useRef<(() => void) | null>(null);

  const nodes = useRef<Nodes>({
    head: null,
    eye: [null, null],
    outline: [null, null],
    arc: [null, null],
    pupil: [null, null],
    cross: [
      [null, null],
      [null, null],
    ],
    brow: [null, null],
    sparkle: [null, null, null],
    mote: [null, null, null],
    zzz: null,
    zzzGlyph: [null, null],
  });

  stateRef.current = state;

  // Pause the loop while the face is scrolled out of view (battery, not looks).
  useEffect(() => {
    const el = svgEl.current;
    if (!el || typeof IntersectionObserver === 'undefined') return;
    const io = new IntersectionObserver(
      (entries) => {
        visible.current = entries[0]?.isIntersecting ?? true;
      },
      { threshold: 0.02 },
    );
    io.observe(el);
    return () => io.disconnect();
  }, []);

  useEffect(() => {
    const st = stRef.current;
    if (!st) return;

    const paint = (f: Frame): void => {
      const n = nodes.current;
      const t = st.t;
      n.head?.setAttribute(
        'transform',
        `translate(${f.shake.toFixed(2)} ${f.drift.toFixed(2)}) rotate(${f.tilt.toFixed(
          2,
        )} ${geo.w / 2} ${geo.h / 2})`,
      );

      for (let i = 0; i < 2; i++) {
        const open = i === 0 ? f.openL : f.openR;
        const dx = i === 0 ? f.dxL : f.dxR;
        const ry = Math.max(0.9, geo.ry * open);
        const rx = geo.rx * (1 + 0.085 * clamp(1 - open, 0, 1));
        const eye = n.eye[i];
        eye?.setAttribute(
          'transform',
          `translate(${geo.cx[i]} ${(geo.cy + f.eyeDy * geo.ry * 0.62).toFixed(2)})`,
        );

        const outline = n.outline[i];
        if (outline) {
          outline.setAttribute('rx', rx.toFixed(2));
          outline.setAttribute('ry', ry.toFixed(2));
          outline.setAttribute('opacity', ((1 - f.arc) * (1 - f.cross)).toFixed(3));
        }

        const arcEl = n.arc[i];
        if (arcEl) {
          const w = rx * 0.94;
          arcEl.setAttribute(
            'd',
            `M ${(-w).toFixed(2)} ${(geo.ry * 0.18).toFixed(2)} Q 0 ${(
              -geo.ry * 0.95
            ).toFixed(2)} ${w.toFixed(2)} ${(geo.ry * 0.18).toFixed(2)}`,
          );
          arcEl.setAttribute('opacity', (f.arc * (1 - f.cross)).toFixed(3));
        }

        const [x1, x2] = n.cross[i];
        const xr = Math.min(rx * 0.86, geo.rx * 0.86);
        const xry = ry * 0.8;
        if (x1 && x2) {
          x1.setAttribute('x1', (-xr).toFixed(2));
          x1.setAttribute('y1', (-xry).toFixed(2));
          x1.setAttribute('x2', xr.toFixed(2));
          x1.setAttribute('y2', xry.toFixed(2));
          x2.setAttribute('x1', (-xr).toFixed(2));
          x2.setAttribute('y1', xry.toFixed(2));
          x2.setAttribute('x2', xr.toFixed(2));
          x2.setAttribute('y2', (-xry).toFixed(2));
          x1.setAttribute('opacity', f.cross.toFixed(3));
          x2.setAttribute('opacity', f.cross.toFixed(3));
        }

        const pupil = n.pupil[i];
        if (pupil) {
          const travel = clamp(open, 0.12, 1.25);
          pupil.setAttribute('cx', (clamp(dx, -1, 1) * geo.travelX * travel).toFixed(2));
          pupil.setAttribute('cy', (clamp(f.dy, -1, 1) * geo.travelY * travel).toFixed(2));
          pupil.setAttribute(
            'r',
            (geo.pupil * f.pupil * (0.86 + 0.14 * clamp(open, 0, 1))).toFixed(2),
          );
          pupil.setAttribute(
            'opacity',
            (
              Math.pow(clamp(open, 0, 1), 0.55) *
              (1 - f.cross) *
              (1 - f.arc) *
              0.98
            ).toFixed(3),
          );
        }

        if (geo.props) {
          const brow = n.brow[i];
          if (brow) {
            const b = i === 0 ? f.browL : f.browR;
            const bh = 1.1 + b * geo.ry * 0.2;
            brow.setAttribute(
              'd',
              `M ${-geo.browWidth} 0 Q 0 ${(-bh).toFixed(2)} ${geo.browWidth} 0`,
            );
            brow.setAttribute(
              'transform',
              `translate(${geo.cx[i]} ${(geo.cy - ry - geo.browGap).toFixed(2)}) rotate(${(
                b * -4
              ).toFixed(2)})`,
            );
            // brows dissolve into the happy arcs — two lines crossing read as a bug
            const browFade = 1 - clamp(f.arc * 1.8, 0, 1);
            brow.setAttribute(
              'opacity',
              (Math.min(0.85, 0.18 + Math.abs(b) * 1.1) * browFade).toFixed(3),
            );
          }
        }
      }

      if (geo.props) {
        for (let i = 0; i < 3; i++) {
          const el = n.sparkle[i];
          if (!el) continue;
          const tw = 0.55 + 0.45 * Math.sin(t / (620 + i * 180) + i * 1.7);
          const scale = SPARKS[i][2] * (0.55 + 0.6 * f.sparkle) * (0.7 + 0.3 * tw);
          el.setAttribute(
            'transform',
            `translate(${SPARKS[i][0]} ${SPARKS[i][1]}) scale(${scale.toFixed(2)})`,
          );
          el.setAttribute('opacity', (f.sparkle * tw).toFixed(3));
        }

        for (let i = 0; i < 3; i++) {
          const el = n.mote[i];
          if (!el) continue;
          const phase = (t / 1500 + i * 0.33) % 1;
          el.setAttribute(
            'transform',
            `translate(${(54 + i * 10 + Math.sin(phase * Math.PI * 2) * 3).toFixed(2)} ${(
              12 - phase * 8
            ).toFixed(2)})`,
          );
          el.setAttribute(
            'opacity',
            (f.mote * Math.sin(phase * Math.PI) * (1 - i * 0.25)).toFixed(3),
          );
        }

        const zzz = n.zzz;
        if (zzz) {
          zzz.setAttribute('opacity', f.zzz.toFixed(3));
          const p = (t / 2100) % 1;
          const g0 = n.zzzGlyph[0];
          const g1 = n.zzzGlyph[1];
          if (g0) {
            g0.setAttribute(
              'transform',
              `translate(${78 + p * 3} ${10 - p * 7}) scale(${0.85 + p * 0.25}) rotate(-6)`,
            );
            g0.setAttribute('opacity', (1 - p).toFixed(3));
          }
          if (g1) {
            const q = (p + 0.52) % 1;
            g1.setAttribute(
              'transform',
              `translate(${72 + q * 2} ${3 - q * 6}) scale(${0.6 + q * 0.2}) rotate(-6)`,
            );
            g1.setAttribute('opacity', ((1 - q) * 0.8).toFixed(3));
          }
        }
      }
    };

    const drawStatic = () => paint(frameFrom(st, stateRef.current, variant, 0));
    staticPaintRef.current = drawStatic;

    if (reduced) {
      drawStatic();
      return;
    }

    let raf = 0;
    st.last = performance.now();
    const loop = (now: number) => {
      const dt = clamp(now - st.last, 0, 56);
      st.last = now;
      if (visible.current && !document.hidden) {
        st.t += dt;
        paint(frameFrom(st, stateRef.current, variant, dt));
      }
      raf = window.requestAnimationFrame(loop);
    };
    raf = window.requestAnimationFrame(loop);

    const onVisibility = () => {
      // avoid a huge dt jump after the tab was backgrounded
      st.last = performance.now();
    };
    document.addEventListener('visibilitychange', onVisibility);

    return () => {
      window.cancelAnimationFrame(raf);
      document.removeEventListener('visibilitychange', onVisibility);
      staticPaintRef.current = null;
    };
  }, [geo, variant, reduced]);

  useEffect(() => {
    if (reduced) staticPaintRef.current?.();
  }, [state, reduced]);

  const onPointerMove = (e: React.PointerEvent<SVGSVGElement>): void => {
    if (variant !== 'stage') return;
    const st = stRef.current;
    if (!st) return;
    const rect = e.currentTarget.getBoundingClientRect();
    if (rect.width === 0 || rect.height === 0) return;
    st.followOn = true;
    st.followTX = clamp(((e.clientX - rect.left) / rect.width) * 2 - 1, -1, 1);
    st.followTY = clamp(((e.clientY - rect.top) / rect.height) * 2 - 1, -1, 1);
  };

  const onPointerLeave = (): void => {
    const st = stRef.current;
    if (!st) return;
    st.followOn = false;
  };

  const onPointerDown = (e: React.PointerEvent<SVGSVGElement>): void => {
    if (variant !== 'stage') return;
    const st = stRef.current;
    if (!st) return;
    onPointerMove(e);
    const kind: SkitKind = Math.random() < 0.55 ? 'wink' : 'starry';
    st.poke = { kind, start: st.t, dur: SKIT_DUR[kind] };
    st.skit.next = st.t + rand(6000, 12000);
    onTap?.();
  };

  return (
    <svg
      ref={svgEl}
      className={`idle-eyes idle-eyes--${variant} ${className}`.trim()}
      viewBox={`0 0 ${geo.w} ${geo.h}`}
      preserveAspectRatio="xMidYMid meet"
      role="img"
      aria-hidden="true"
      onPointerMove={variant === 'stage' ? onPointerMove : undefined}
      onPointerLeave={variant === 'stage' ? onPointerLeave : undefined}
      onPointerDown={variant === 'stage' ? onPointerDown : undefined}
    >
      <g
        ref={(el) => {
          nodes.current.head = el;
        }}
        transform={`translate(0 0) rotate(0 ${geo.w / 2} ${geo.h / 2})`}
      >
        {[0, 1].map((i) => (
          <g
            key={i}
            ref={(el) => {
              nodes.current.eye[i] = el;
            }}
            transform={`translate(${geo.cx[i]} ${geo.cy})`}
          >
            <ellipse
              ref={(el) => {
                nodes.current.outline[i] = el;
              }}
              rx={geo.rx}
              ry={geo.ry}
              fill="none"
              stroke="currentColor"
              strokeWidth={geo.stroke}
            />
            <path
              ref={(el) => {
                nodes.current.arc[i] = el;
              }}
              fill="none"
              stroke="currentColor"
              strokeWidth={geo.stroke}
              strokeLinecap="round"
              opacity={0}
            />
            <line
              ref={(el) => {
                nodes.current.cross[i][0] = el;
              }}
              stroke="currentColor"
              strokeWidth={geo.stroke}
              strokeLinecap="round"
              opacity={0}
            />
            <line
              ref={(el) => {
                nodes.current.cross[i][1] = el;
              }}
              stroke="currentColor"
              strokeWidth={geo.stroke}
              strokeLinecap="round"
              opacity={0}
            />
            <circle
              ref={(el) => {
                nodes.current.pupil[i] = el;
              }}
              r={geo.pupil}
              fill="currentColor"
            />
          </g>
        ))}

        {geo.props &&
          [0, 1].map((i) => (
            <path
              key={`brow-${i}`}
              ref={(el) => {
                nodes.current.brow[i] = el;
              }}
              fill="none"
              stroke="currentColor"
              strokeWidth={1.3}
              strokeLinecap="round"
              opacity={0}
            />
          ))}
      </g>

      {geo.props && (
        <>
          {[0, 1, 2].map((i) => (
            <path
              key={`spark-${i}`}
              ref={(el) => {
                nodes.current.sparkle[i] = el;
              }}
              d={STAR_PATH}
              fill="currentColor"
              opacity={0}
            />
          ))}
          {[0, 1, 2].map((i) => (
            <circle
              key={`mote-${i}`}
              ref={(el) => {
                nodes.current.mote[i] = el;
              }}
              r={i === 0 ? 1.15 : 0.85}
              fill="currentColor"
              opacity={0}
            />
          ))}
          <g
            ref={(el) => {
              nodes.current.zzz = el;
            }}
            fill="none"
            stroke="currentColor"
            strokeWidth={1.35}
            strokeLinecap="round"
            strokeLinejoin="round"
            opacity={0}
          >
            <path
              ref={(el) => {
                nodes.current.zzzGlyph[0] = el;
              }}
              d={Z_PATH}
              transform="translate(78 10) scale(0.85) rotate(-6)"
            />
            <path
              ref={(el) => {
                nodes.current.zzzGlyph[1] = el;
              }}
              d={Z_PATH}
              transform="translate(72 3) scale(0.62) rotate(-6)"
            />
          </g>
        </>
      )}
    </svg>
  );
};
