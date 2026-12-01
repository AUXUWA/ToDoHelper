# READ-ONLY smoothness audit — page_todo.c / page_word.c

Worktree: `.agents/worktrees/perf/ui-smoothness`. No build, no flash, no product edits.
Reading basis: AGENT.md §9.0.1.1 (five laws) and §9.0.8 ⑥ (word page 5 KB/card worker).

## 1. page_todo — scroll path

- `page_todo.c:1105` `list_scroll_cb` → `render_window(false)` on **every** `LV_EVENT_SCROLL`
  (registered `:1152`), i.e. once per pixel during inertia. VERIFIED.
- `render_window` (`:722`) re-runs the footer `snprintf` + `strcmp` on every scroll event
  (`:736-746`) — pure waste while inertia runs. VERIFIED.
- Cheap early-out `if (start == s_win_start) return;` (`:824-828`) means no repaint unless the
  row window actually shifts. Good. VERIFIED.
- When the window does shift, `window_paint` (`:703`) loops **all** window slots and calls
  `row_apply` (`:337`) for each, even for rows whose snapshot item is unchanged. `row_apply`
  builds `char want[192]` with `snprintf` per row (`:355-357`) and `due_badge_text()`
  `snprintf` per row (`:288`, called `:394`), then `strcmp`s the label text. ~7 rows × (192 B
  format + date format) per shift. VERIFIED code path; cost is small but avoidable.
- Identical-text writes: `row_apply` guards title (`:359`), due (`:397`), badge (`:413`), color /
  checked state by cached `done_state`/`prio_state`/`sync_state` (`:341-352`, `:369-390`).
  VERIFIED — law #2 is respected here. The only unguarded writes are set-style on transition.
- Rebuild of the whole list on every todo event: **no**. `lv_obj_clean` no longer used. Rebuild
  only when `slots != s_row_count` in the `measure` path (`:798-816`). VERIFIED.
- Rows are destroyed on **every page hide** (`rows_clear()` at `:1257`) and rebuilt in
  `on_show` → `refresh()` → `render_window(true)`. Each row = **8 objects**
  (row, prio bar, checkbox, title, due label, sync badge, delete button, delete label —
  `:460-545`), so a page switch allocates ~8 × window rows (`TODO_WINDOW_MAX_ROWS`).
  VERIFIED. This is a deliberate fragmentation trade (comment `:1236-1249`), not a leak.
- Per-row allocation: one `lv_obj_create` per row plus children (8 total); the row table is one
  PSRAM block (`rows_reserve`), not per-row malloc. VERIFIED (comment `:128-146`).

## 2. page_todo — on_show / on_event / tick

- On show: `refresh()` (`:1081`) → `todo_list_filtered()` (`:1085`, RAM copy of the manager's
  cache, filtering + sort order owned by `todo_manager`) → `render_stats()` (`:849` →
  `todo_stats()`) → `render_window(true)` + `scroll_restore()`. VERIFIED.
- On event: `todo_on_event` → `refresh()` — the *same* full path on every
  `TODO_EVENT_LIST_CHANGED` (i.e. every HTTP-side mutation / sync tick). `render_window(true)`
  runs `lv_obj_update_layout(s_list)` (`:784`) once per event. HYPOTHESIS: measurable per-tick
  cost when items == rows (rebuild avoided, but layout + snapshot copy + stats still run).
- No page-created `lv_timer` and no `on_tick` in the page struct (`:1279-1287`): nothing to
  pause on hide. VERIFIED (grep: zero `lv_timer` matches in either file).
- Sorting is not in the page (`todo_list_filtered` comment `:1074`); due-date formatting is per
  row per paint (`:288`, `:1399` for detail). Both are cheap individually.

## 3. page_word — card, flip, worker

- Card is created in `content_create` (`:765`) from `word_on_show` (`:931`) and destroyed in
  `word_on_hide` (`:978`, `content_destroy`): full object-subtree alloc/free on every page
  switch. VERIFIED (intentional, ROADMAP v1.8.3 §1).
- `render_card` (`:390`) has **no strcmp guard**: it always calls `lv_label_set_text*` for the
  card label (`:408/434/446/449`), the hint label (`:412/437/451`) and then `render_enrich()`
  (`:217`, `:249`). These are event-driven (reveal / next word / on_show), not periodic, so the
  per-frame cost is low — but on_show + next_word + grade = up to 3 full card re-layouts in a
  row. VERIFIED calls; impact HYPOTHESIS (one-shot, not per frame).
- Flip: **no animation at all** — no `lv_anim_*` except `lv_anim_delete(s_parent)` in
  `on_hide` (`:986`). Reveal is an instant text swap (`card_clicked_cb` `:549`). So flip cost = 0
  frames of animation; the cost is the label relayout above. VERIFIED.
- Per-card worker: `enrich_start` (`:347`) → `xTaskCreate(enrich_worker, "th_mm_enrich", 5120, …)`
  (`:383`) — **5 KB stack, internal RAM, one per card shown**. Only started when meaning or
  example is missing (`:360-366`), i.e. cloud-only cards. `s_enrich_pending` guards duplicates
  (`:356`, `:376`). The task frees itself (`vTaskDelete`) and its `strdup` (`:326`), so no leak —
  but the 5 KB contiguous block is transient pressure exactly as AGENT.md §9.0.8 ⑥ says, and it
  competes with the flash writer and with `uplink_flush`'s 5 KB (`:173`). VERIFIED.
- Data race (HYPOTHESIS, needs the LVGL lock story checked): `enrich_worker` writes
  `s_enrich`, `s_enrich_valid` and `s_word.meaning/example` (`:289-320`) from the worker task,
  while `render_card`/`render_enrich` read the same fields in the LVGL task. Only the final
  `lv_async_call(enrich_ready_async)` (`:326`) is marshalled.

## 4. Sync I/O in callbacks

- `grade_clicked_cb` (`:564`) calls `maimemo_push_unknown_async` (`:585`), `uplink_add`
  (`:592`, queue only) and `word_review` (`:589`). `word_service.c:2030/2097/2127/2256` route to
  `word_save_progress_async()`, so no flash write should happen inline — HYPOTHESIS pending a
  read of `word_review`'s exact body; the *async* save is in use, not the sync form.
  `word_save_progress()` (sync) has no call site in these two files. VERIFIED negative.
- `uplink_flush` (`:146`) spawns a 5 KB task, no network in the callback. VERIFIED.
- `word_cloud_weak()` / `word_queue_position` / `word_stats` called from render/heal paths are
  documented as locked-PSRAM, no I/O (`:462-467`). VERIFIED by comment.
- `todo_list_filtered` is RAM-only (`:1226`). VERIFIED.

## 5. Timers / repeated writes

- Neither file creates an `lv_timer`; nothing needs pausing on hide. VERIFIED.
- Repeated identical writes: todo is guarded (see §1); word is not (`render_card`,
  `render_enrich`, `render_progress` `:470-525` uses `lv_label_set_text_fmt` unconditionally).
  Only an issue if `word_on_event` ever calls them (it calls `render_progress` only, `:963`).

## Top 5 (ranked)

1. todo: destroy-all-rows on hide / rebuild on show (page_todo.c:1257, :441) — page-switch latency
   + fragmentation; fix = keep window rows, only reset on id-set change. Gain: ~full row build
   per switch (est 30-60 ms of LVGL lock), risk: internal RAM retains ~8×N objects.
2. word: per-card 5 KB `th_mm_enrich` (page_word.c:383) + 5 KB `th_word_up` (page_word.c:173) can
   coexist → 10 KB contiguous ask. Fix: one persistent enrich worker with a 1-slot queue. Gain:
   removes the most common NO_MEM source; risk: extra retained 5 KB.
3. todo: `refresh()` on every list event does snapshot copy + `lv_obj_update_layout` (page_todo.c:1081,
   :784). Fix: compare a cheap `(count, hash)` of ids first. Gain: per-tick lock time; risk: stale UI.
4. word: unguarded `render_card` label writes (page_word.c:390-451, :217) — 3 relayouts per
   grade tap. Fix: cache last rendered text like `detail_set_text`. Gain: small, low risk.
5. todo: footer `snprintf` + per-row 192 B `snprintf` in the scroll path (page_todo.c:736, :355,
   :703). Fix: cache footer string by `s_item_count`; skip `row_apply` when id unchanged. Gain:
   scroll jitter reduction; risk: minimal.
