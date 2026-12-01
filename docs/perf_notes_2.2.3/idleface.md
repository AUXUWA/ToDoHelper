# idle_face.c — read-only smoothness audit (perf/ui-smoothness worktree)

Scope: `components/idle_face/src/idle_face.c` (1988 lines), grep + ranged sed only.
Guideline source: `AGENT.md:1211` §9.0.1.1 rules 1–5.
Method: grep for `face_timer_cb|IDLE_FACE_TICK_MS|lv_anim_|lv_obj_create|lv_obj_set_|lv_obj_invalidate|snprintf`,
then read 240–400, 615–755, 752–960, 1300–1420, 1500–1545, 1624–1700, 1735–1800.

## API census (whole file, grep -c)
| symbol | lines | note |
|---|---|---|
| `lv_anim_` | **0** | no LVGL animation objects at all |
| `snprintf` | **0** | no text formatting |
| `lv_label_set_text` / `lv_label_create` | **0** | no label, no FreeType glyph, no "Zzz" |
| `lv_obj_invalidate` | **0** | relies on LVGL implicit invalidation |
| `lv_obj_create` | 5 call sites (1 canvas, 2 eyes in loop, 2 pupils in loop) | plus 2 `lv_line_create` in loop |
| `lv_obj_set_style_*` | 31 lines | mostly one-shot at construction |
| `lv_obj_set_shadow/bg_grad/transform/opa` | **0** | no shadow, no gradient, no area-wide opa |

## 1) Per-tick (33 ms) work
Chain: `lv_timer_create(face_timer_cb, IDLE_FACE_TICK_MS=33)` (idle_face.c:1892, `#define` at :43)
→ `face_timer_cb` (:1322) → `idle_face_tick` (:1326) → `tick_behaviour` + `update_xfade`
+ float layers → `apply_params(now)` once per tick (:1526).

Writes per tick, all funnelled through 4 gated helpers:
- `eye_size_apply` (:670) `lv_obj_set_size(eye,w,h)`
- `eye_outline_apply` (:687) border_width/opa/side + radius
- `pupil_style_apply` (:706) size / radius / bg_opa
- `line_style_apply` (:728) line_opa / line_width
- `lv_obj_align` for eye (:857), pupil (:912), line (:929)

Caching already exists and is thorough: `eye_style_cache_t` (:294–322) holds eye_w/eye_h,
border_*, radius, line_opa/width[2], pupil_size/radius/bg_opa, and integer align offsets
eye_ax/ay, pupil_ax/ay, line_ax/ay[2]; `valid=false` forces one full write after attach
(:344, :1865 memset, :937 `cache->valid = true`).

⇒ No *unconditional* redundant write survives. Residual writes are genuine **value changes**:
- eye size / pupil size change almost every tick because breathing (`sinf`, :766) and pupil
  dilation (`s_pupil_scale` eased with gain 0.001/frame, :1504) are continuous, and
  `eye_h`/`pupil_size` are truncated ints (:797, :900). Every such change invalidates the
  whole eye box (comment at :283–293 states this is "the whole 150x150 eye").
- align offsets change whenever `face_x/face_y` move (drift + breath lift :815–819), so
  eye align writes land every few ticks.

**Real redundancy found (VERIFIED):** the 4 `lv_line` X-strokes are aligned every tick even
when they are invisible. `line_style_apply` correctly gates opacity to `LV_OPA_TRANSP`
outside ERROR/cross mode (:925), but the align gate below it (:926–934) is *not* guarded by
`cross_mode`, so 4 `lv_obj_align()` calls fire on transparent lines whenever the face moves
→ 4 pointless invalidations + layout-dirty marks per frame, also invisible.

## 2) Object count / invalidation areas
Tree: caller page parent (:1804, made opaque black 100% = full-screen bg) → `canvas`
(:1808, LV_PCT(100), opaque black) → 2 `eye` (:1821) → 2 `pupil` (:1837, child of eye)
and 4 `lv_line` (:1763 `lv_line_create`, built via `build_cross_lines` at :1759 and attached to
**canvas**, not to the eye — :1849). **Total 9 created objects (+1 host parent = 10).**
Eye box size = `CONFIG_TODOHELPER_IDLE_EYE_WIDTH/HEIGHT` (:415–416), used as ~150×150 in the
code comment at :283–293.
Eyeball moves are `lv_obj_align(...CENTER, ax, ay)` with integer offsets (:857); eye
`bg_opa = LV_OPA_TRANSP` (:1827) so the eye paints only its border arc + children —
there is no opaque-bg container being moved. Invalidated area per moving eye is its
own w×h box (≈150×150 per the code comment) and the pupil's ≈34%-of-eye box inside it.
Pupil `bg_opa` can be < COVER (fade with `sqrtf(open)`, :797 + :906) → small alpha blend,
not full-screen.

## 3) Per-frame heap / snprintf / FreeType
None. 0 `snprintf`, 0 labels, 0 `lv_label_set_text*`, 0 FreeType paths, no "Zzz" glyph
animation exists in this file. Cross-fade is pure arithmetic (`face_transition_t` :329–336:
`from`, `target`, `elapsed_ms`, `duration_ms`; `update_xfade` :625–648), explicitly
"nothing is allocated and no LVGL animation object is involved". `lv_line_set_points` is
called once at build (:1778) with file-scope point storage (:1788) — no per-frame realloc.

## 4) Expensive style features
No shadow / no `bg_grad` / no `transform` / no large-area `opa` (rule 5's failure mode is
absent). Large opaque areas (host parent, canvas) are static black, so they are only
repainted where an eye invalidates. Cost centres are (a) elliptical border drawn with
`LV_RADIUS_CIRCLE` + side TOP for the HAPPY arc (:691, :889) — arc/rasterisation of a
150×150 ellipse per eye per frame, (b) 4 anti-aliased rounded `lv_line` strokes, only
when ERROR (`line_opa = COVER`, :925).

## 5) Timer lifecycle — correct
Created once, in `idle_face_attach` (:1892); handle stored in `s_face.timer` (:277).
Paused/resumed via `face_animator_set_running()` (:1310–1321) which calls
`lv_timer_pause/resume`, driven from the hide/show entry points (:1921 resume,
:1945 pause). Not recreated per expression; there is no `lv_anim_t` to leak.
Complies with AGENT.md rule 4 ("timers need an owner").

## 6) Expression transitions
Style/threshold swap only, no object rebuild: `begin_xfade(want)` (:1357) snapshots
`s_current` into `s_xfade.from` and eases `open/dx/dy/pupil/arc/cross/eye_dy/width_scale`
per tick (:632–647). Cross/arc mode flips at a 0.5 threshold (:798–799), which changes
border side/opa + 4 line opas — a handful of style writes, gated by the cache.
Cost per transition ≈ a few style writes + one cross-fade duration of arithmetic per tick.
No create/delete, no re-layout beyond what the size/align writes already cause.

## Top 5 findings
1. eye/pupil size re-written nearly every tick (breath + dilation not quantised), each
   write repaints a whole ~150×150 eye twice. **VERIFIED** writes, **HYPOTHESIS** ms cost.
2. 4 invisible `lv_line` aligns per tick outside ERROR mode (:926–934 lacks `cross_mode`
   guard). **VERIFIED**. Cheap fix, removes 4 invalidations + layout dirt/frame.
3. Zero per-frame alloc / snprintf / FreeType / lv_anim / shadow / gradient / full-screen
   opa — the classic rule-2/rule-5 offenders are already fixed here. **VERIFIED** (grep 0).
4. Timer lifecycle and transition model are already correct (pause on hide, no rebuild).
   **VERIFIED**. No work needed.
5. Duplicated trig: `sinf(breath_phase*2π)` computed twice per tick (:766 and :817) plus
   `cosf/sinf/sqrtf` in the SYNCING/LISTENING paths — inside the LVGL lock, but small.
   **HYPOTHESIS** (<0.1 ms); hoist into one local for clarity only.

## Suggested fixes (not applied — read-only audit)
- Quantise `eye_h` (and the derived `pupil_size`) to 2 px before the cache compare, or gate
  on `abs(delta) >= 2`: halves/removes blink-free-frame repaints. Est. gain **30–60 % fewer
  eye-area repaints during NORMAL** (hypothesis, needs `lv_refr` instrumentation).
- Guard the line align with `if (!cross_mode && cache->line_opa[0]==LV_OPA_TRANSP) skip`,
  and re-align once when entering ERROR. Est. gain: 4 fewer align/invalidate/layout ops per
  moving frame (~0.1–0.3 ms hypothesis).
- Optional: skip pupil work entirely when `opacity == 0` (arc/cross modes) to avoid
  aligning a fully transparent pupil.
