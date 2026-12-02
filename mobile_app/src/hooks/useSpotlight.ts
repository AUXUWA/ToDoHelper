import { useCallback, useEffect, useRef } from 'react';
import type { PointerEvent as ReactPointerEvent } from 'react';

/** Pointer handlers that drive a local --mx / --my / --spot spotlight.
 *  Everything is written straight to the element's inline style, so moving the
 *  pointer never triggers a React re-render. */
export interface SpotlightHandlers<T extends HTMLElement = HTMLElement> {
  onPointerMove: (e: ReactPointerEvent<T>) => void;
  onPointerEnter: (e: ReactPointerEvent<T>) => void;
  onPointerLeave: (e: ReactPointerEvent<T>) => void;
  onPointerDown: (e: ReactPointerEvent<T>) => void;
}

interface Pending {
  el: HTMLElement;
  x: number;
  y: number;
  spot: number;
}

export function useSpotlight<T extends HTMLElement = HTMLElement>(): SpotlightHandlers<T> {
  const frame = useRef(0);
  const pending = useRef<Pending | null>(null);

  const flush = useCallback(() => {
    frame.current = 0;
    const p = pending.current;
    if (!p) return;
    pending.current = null;
    p.el.style.setProperty('--mx', `${p.x.toFixed(1)}%`);
    p.el.style.setProperty('--my', `${p.y.toFixed(1)}%`);
    p.el.style.setProperty('--spot', p.spot.toFixed(2));
  }, []);

  const schedule = useCallback(
    (el: HTMLElement, e: ReactPointerEvent<T>, spot: number) => {
      const rect = el.getBoundingClientRect();
      const w = rect.width || 1;
      const h = rect.height || 1;
      const x = Math.min(100, Math.max(0, ((e.clientX - rect.left) / w) * 100));
      const y = Math.min(100, Math.max(0, ((e.clientY - rect.top) / h) * 100));
      pending.current = { el, x, y, spot };
      if (!frame.current) frame.current = window.requestAnimationFrame(flush);
    },
    [flush],
  );

  useEffect(
    () => () => {
      if (frame.current) window.cancelAnimationFrame(frame.current);
    },
    [],
  );

  return {
    onPointerMove: (e) => schedule(e.currentTarget, e, 1),
    onPointerEnter: (e) => schedule(e.currentTarget, e, 1),
    onPointerDown: (e) => schedule(e.currentTarget, e, 1),
    onPointerLeave: (e) => {
      e.currentTarget.style.setProperty('--spot', '0');
    },
  };
}
