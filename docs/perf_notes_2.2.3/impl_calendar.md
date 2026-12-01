# Implementation note — page_calendar.c smoothness pass

Worktree: `.agents/worktrees/perf/ui-smoothness` · 2026-12-01
File changed: **`components/ui_pages/src/page_calendar.c` only** (~550 lines touched).
No build, no flash (per the brief; the lead builds). Rules referenced: AGENT.md §9.0.1.1.

## What changed

### 1. Dirty-cell grid (`cal_cell_t`, `s_grid_paint`, `render_grid`)
* Per cell the last painted **fill state** (`cal_fill_t`: plain / today / selected /
  today+selected) and **dot state** (`cal_dot_t`: none / open / done) are cached;
  a style property is written only when the state differs. LVGL's
  `lv_obj_set_local_style_prop()` calls `lv_obj_refresh_style()` unconditionally, so
  re-writing an identical value is a real cost, not a no-op.
* `lv_obj_set_grid_cell()` + `lv_label_set_text_fmt("%d")` + the un-hide of a cell now
  happen only when the **month on screen changed** (`s_grid_paint` holds year/month).
  A plain day tap touches none of the 31 cells' geometry or day numbers.
* `lv_obj_set_grid_dsc_array()` (row template) is inside the same guard, as is the
  month title.
* The old hide-all-31-cells prologue is gone: the **tail cells** (`count..30`) are
  hidden once, in the month-change branch. Visible cells are un-hidden there too.
* Fill priority is still selected > today > plain, and the **4-state enum preserves the
  quirk** that today sets `outline_width = 2` while the selected branch never clears it
  ⇒ a cell that is both keeps the ring it had while it was only today. `CAL_FILL_SELECTED`
  explicitly clears the ring, `CAL_FILL_TODAY_SELECTED` intentionally does not.
* First paint per rebuild writes every state (`CAL_PAINT_UNSET`), so the cache never
  depends on the creation defaults matching state 0.

### 2. One todo snapshot per user action (`cal_snap_t`, `refresh_page`, `repaint_page`)
* `todo_list()` (heap copy of up to 256 × ~408 B + qsort, under the manager's mutex) used
  to run **twice** per tap/event: once from `render_grid → collect_marks()` and once from
  `render_detail()`. Now one `cal_snap_t` is taken by `repaint_page()` and passed to both.
* `day_clicked_cb`, `shift_month`, `today_clicked_cb`, `calendar_on_event`, and also
  `calendar_create` / `on_show` use it. The clock paths use `repaint_grid()` (grid only,
  own snapshot) — the panel is still not repainted there, exactly as before.
* Mark computation (`collect_marks`) is **skipped when the cache key is unchanged**:
  `todo_version()`, month on screen, clock-valid, real current month. `todo_version()` is
  read *before* the copy (a racing change then looks newer, the harmless direction), and
  a failed copy leaves the cache cold (`snap.ok == false`) so dots cannot stay missing.
* `CALENDAR_EVENT_TIMEZONE_CHANGED` clears the mark cache explicitly (a TZ change moves
  the local date of every due stamp without moving the key).

### 3. One date conversion per item (`due_date()`)
* `due_on_day()` (one `localtime_r` per call) is replaced by `due_date()`, which returns
  y/m/d so all questions about one item share one conversion. `render_detail()` now makes
  **one pass** over the list (counting + remembering the first three matches) instead of
  two passes with a `localtime_r` per item each. `collect_marks()` takes the clock reading
  from `render_grid()` (`cal_now_t`) instead of reading it again.
* TZ semantics unchanged: still `localtime_r`/`mktime`, no hand-rolled epoch→date maths.

### 4. Reusable detail rows (`s_detail_rows`, `detail_row_paint`)
* The ≤ 3 panel lines are created once in `content_create()` and reused. `render_detail()`
  no longer calls `lv_obj_clean()` + `lv_label_create()` per tap; it writes a row only when
  the text differs (`strcmp` against `lv_label_get_text()`) and hides the unused rows.
  `lv_label_set_text()` frees/reallocs and invalidates even for identical text.
* Max-line rule preserved: `total > 3` ⇒ 2 todo lines + `还有 N 条`; `total == 0` ⇒
  `这一天没有到期待办`; otherwise up to 3 todo lines.

### 5. Event gate (`page_paint_stale`, `s_paint`)
* `calendar_on_event()` used to run `refresh_clock()` + full repaint for all three bindings
  (and `refresh_clock()` may itself repaint the grid). Now `refresh_clock()` still runs (it
  is already compare-before-write) but the repaint only happens when one of the last-painted
  inputs moved: `todo_version`, month on screen, selected day, today's highlight, clock-valid.
  Cost of an irrelevant event: 5 integer compares + 1 atomic load (the `localtime_r` for
  `today` is only reached when everything else already matches), no snapshot, no allocation.
* This also makes the **deferred-repaint replay** after `on_show()` a no-op, which is where
  a burst of hidden-page todo edits used to cause a repaint per event.
* Month change / midnight still repaints; `refresh_clock()` keeps handling time sync.

## Expected gain

Per plain day tap (31-day month, N todos, most days marked):

| | before | after |
|---|---|---|
| `todo_list()` copies+sorts | 2 | 1 |
| `localtime_r` calls | ~3N (1N marks + 2N detail) | ~N (detail only; marks cached) |
| grid placements | 31 | 0 |
| day-number label writes | 31 (`set_text_fmt` ⇒ free+alloc each) | 0 |
| cell style-property writes | ~31 × 5 = ~155 | only the cells that changed (2–4 ⇒ ~10–20) |
| cell hidden-flag writes | 31 hide + 31 un-hide | 0 |
| detail label create/delete | up to 3 + `lv_obj_clean` | 0 |
| detail label text writes | up to 3 (all) | 0–2 (only changed) |
| `lv_obj_set_grid_dsc_array` | 1 per repaint | 1 per month change |

Per irrelevant event (list unchanged while on the page, or a replay after `on_show`):
31-cell repaint + 2 list snapshots → ~5 compares. Biggest single win is the second
`todo_list()` (~100 KB PSRAM copy + qsort + mutex) disappearing from every tap.

## Residual risk / not verified

* **Not built, not run, not measured** (brief: lead builds). The TU was type-checked with the
  project's exact flags (`-Wall -Wextra -Werror -std=gnu23`, real include chain) via
  `-fsyntax-only`; that is compile-clean, but nothing below was observed on hardware.
* `lv_label_get_text()` can return the **dotted** form for a title wider than the label
  (`LV_LABEL_LONG_MODE_DOTS` overwrites `label->text` from `dot_begin`, lv_label.c:1368).
  For such a row the text compare never matches, so it is rewritten on every repaint — same
  behaviour and same allocation as before, just no saving, and no visual change.
* Snapshot failure (`ESP_ERR_NO_MEM` in `todo_list`) now renders an honest "0 items" panel
  instead of the old "stale title + empty list", and leaves both caches cold so the next
  event retries. Only reachable under memory pressure.
* Pre-existing quirk kept on purpose: `render_detail()` un-hides `s_detail_hint`
  ("点日期看当天待办") even when a day is selected, so the hint sits under the todo lines.
  It is unchanged from the previous build; flagging it, not fixing it (out of scope).
* The event gate keys on the numeric `event_id` only (ui_core's `on_event` carries no event
  base). `CALENDAR_EVENT_TIMEZONE_CHANGED == 2 == TODO_EVENT_DONE_CHANGED`, but only
  `TODO_EVENT_LIST_CHANGED (5)` is bound here, so it is unambiguous today. A future binding
  that reuses id 2 would only cost one extra repaint.
* Layout not checked on the panel: the reused rows rely on LVGL flex skipping hidden
  children (`LV_OBJ_FLAG_HIDDEN`), which is why the detail panel's `LV_SIZE_CONTENT`
  height should match the old "clean + create N" behaviour. Worth one look on the device
  (select 0 / 1 / 3 / >3 todos and compare the panel height and the grid height).
* Timing: unchanged number of clock reads per repaint (2: grid + bookkeeping), which is
  what the old grid+marks path already did.
