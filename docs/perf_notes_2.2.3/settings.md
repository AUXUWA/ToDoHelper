# page_settings.c — read-only perf audit

Scope: `components/ui_pages/src/page_settings.c` (1751 lines). Read-only; no build/flash.
Status marks: **VERIFIED** = read in source; **HYPOTHESIS** = inferred (needs on-device measurement).

## 1) settings_tick — 250 ms timer (412-428)

- Created `1630`, immediately paused `1632`; resumed in `on_show` `1691`, paused in `on_hide` `1701`. **VERIFIED**
- Per tick: for each of ≤3 sliders, `lv_slider_get_value` (421) → compare against the label's `user_data` cache (422) → `continue` if equal (423) → store new value in `user_data` (425) → `lv_label_set_text_fmt` (426). So exactly **0 writes when idle, 1 write per slider whose value changed**. Dirty-checked against the value itself. **VERIFIED**
- It runs **while the slider is being dragged** — nothing resets/pauses it on drag (only `s_save_timer` is re-armed, 316). During a drag it is in fact the *only* label writer; `slider_changed_cb` (348-356) never touches the label, so the readout can lag up to 250 ms behind the knob. **VERIFIED**
- Cost when idle: a 4 Hz timer wakeup + 3 `lv_slider_get_value` calls. Small but pure overhead, because a per-event label write in the callback is cheaper and exact.

## 2) slider_save_tick — 600 ms debounce (284-310), VALUE_CHANGED handler (348-356, 320-346)

- Drag events do **not** write NVS. `slider_changed_cb` → `brightness_changed` (320) only: `th_bsp_set_brightness` (323), RAM `s_pending` (324-325), `lv_timer_reset(s_save_timer)` (316). A real debounce already exists: one flush per settle, in a one-shot 3072 B task (`slider_save_flush` 248-281 → `slider_save_task` 211-243), with failure→dirty retry via atomic mask (190-193, 293-307) and a forced flush on hide (1706). **VERIFIED**
- Per-event hardware cost is the real problem: `th_bsp_set_brightness` → `components/bsp/src/th_bsp.c:126-144` takes `th_bsp_lock`, then `apply_brightness_locked` sets `bg_opa` on the full-screen dim overlay (`th_bsp.c:122`), then `sys_events_post(SYS_EVENT_BRIGHTNESS)` (`th_bsp.c:141`). ⇒ **one full-screen overlay invalidation + one sys-event post per drag event** (100+ per drag). **VERIFIED**
- `idle_timeout_changed` additionally calls `th_bsp_report_activity()` per event (342) — RAM only, but per event. **VERIFIED**
- `idle_brightness_changed` (329) does no work per event — good. **VERIFIED**
- Proposed debounce for the *hardware* path (keep UX): store `s_pending.brightness` immediately, set `s_hw_brightness_dirty = true`; apply `th_bsp_set_brightness` from `settings_tick` (250 ms — or a dedicated 60 ms timer) only if the value changed by ≥1 and only once per tick. Result: same final value on the panel, ≤4 overlay invalidations/s instead of ~100/drag. Alternative/cheapest: keep immediate push but skip when `abs(new - last_pushed) < 2`. **HYPOTHESIS** on exact gain (expect 2-4× fewer full-screen repaints while dragging; needs a drag trace).

## 3) Blocking work reachable from LVGL callbacks

- **`reboot_cb` 901-909: `vTaskDelay(pdMS_TO_TICKS(600))` inside the click callback.** Blocks the whole LVGL task for 600 ms. Fix: `lv_timer_create` one-shot that calls `esp_restart()` (or `lv_timer_handler`-safe deferred restart), `lv_timer_set_repeat_count(t, 1)`. **VERIFIED**
- **`auth_enable_cb` 850-891: `sync_server_set_auth_token(token)` (862) → `sys_config_set_str` (`components/sync_server/src/sync_server.c:345`)** — synchronous NVS write (flash cache off ⇒ whole UI stalls) in the callback. Same one-shot-task pattern as `tz_apply_task` (445). **VERIFIED**
- **`word_count_up_cb` 518-524 / `word_count_down_cb` 526-533: `word_set_daily_count` (522/531) → `sys_config_set_i32` in `components/word_service/src/word_service.c:2096`** — synchronous NVS write in the callback. **VERIFIED**
- Correctly async already: timezone `tz_clicked_cb`→`tz_apply_task` (464-485); NTP `calendar_sync_ntp_async` (492) with result toast on the LVGL task (503-509); AI model/rounds one-shot tasks (602-646); `ai_clear_clicked_cb` RAM-only (652-654); `word_reset_progress` → `word_save_progress_async` (word_service.c:2119). **VERIFIED**
- Token generation itself (856-860, 32× `esp_random`) is negligible. **VERIFIED**

## 4) First-show / creation cost

- `settings_create` (1605-1649) builds **all six cards** (`settings_content_build` 1371-1596) and runs `refresh_info()` (1628) at page-container creation (i.e. at boot). **VERIFIED**
- Static counts in the file: `lv_obj_create` 3 sites, `lv_label_create` 20 sites, `lv_button_create` inside `add_button` (708) used from ~12 call sites + loops, `lv_slider_create` 1 (376); style writes `lv_obj_set_style_*` 53 sites; `ui_font(...)` 21 sites (font resolved per object, never cached in a local). The file's own comment puts the page at **182 controls / ~42 KB internal RAM** (1242, 1722). **VERIFIED** (counts are source-level, actual instantiated objects ≈182)
- Deferrable: build only the "display" card in `create`, build cards 1-5 in `on_show` on first visibility (or lazily per scroll offset). No NVS/flash reads on the rebuild path (1616-1618 read NVS only once, and NVS is RAM-cached), so deferral is safe. Also hoist `ui_font(UI_FONT_BODY/SMALL)` into a function-local `const lv_font_t *` per builder. **HYPOTHESIS**: ~30-60 ms off first paint of the settings page and less boot-time heap churn.

## 5) Timers / animations / shadows

- Both timers have handles (`s_slider_timer` 410/1630, `s_save_timer` 177/1636) and are paused on hide — **no leak on the normal path**. **VERIFIED**
- Residual leak path: `1630`/`1636` assign to the handle without `lv_timer_delete` of a previous instance; if `settings_create` ever runs twice (page container re-created by ui_core) the old timers leak and tick twice. **HYPOTHESIS** (create is documented as once-only, 1600-1604).
- Animations: slider set with `LV_ANIM_OFF` (380) — good; `on_hide` deletes inertial scroll anim on the container (1717). No page-owned animation left running. **VERIFIED**
- Shadows: every dialog/toast gets `shadow_width 24`, `shadow_opa LV_OPA_50` (`components/ui_core/src/ui_widgets.c:179-180`) over an 800×480 panel; this file raises ~20 `ui_toast` calls and dialogs (`ui_dialog_secret` 876, `ui_dialog_confirm` 967). Each toast costs a 24 px blurred-edge repaint. Fix: `shadow_width 0..8` for toasts (keep for dialogs). **HYPOTHESIS** on gain.

## 6) Repeated identical writes in event handlers

- Dirty-checking is already systematic: `label_set_cached` (742-755, `strcmp` guard), `set_button_text` (771-786), `set_button_color` (758-768), per-label caches (`s_info_cache`, `s_ai_*_text`, `s_word_*_text`, `s_url_text`, `s_auth_text`), cache cleared on destroy (1276-1319) so a rebuild cannot skip a needed write. `refresh_info` (1140-1235), `refresh_ai_card` (1035-1105), `refresh_word_card` (1108-1132) are all guarded. **VERIFIED**
- No repeated identical `lv_label_set_text` or style write found; the one unguarded style write is `set_button_color` inside the `strcmp`-guarded model block (1066-1073) — fine. **VERIFIED**
- `settings_on_tick` → `refresh_info` every 5000 ms (1737-1741) does no LVGL writes when nothing changed, but still calls `wifi_manager_get_ip/mac`, `storage_free_bytes`, `word_stats`, `weather_get_provider` — if any of those takes a lock or touches SD, that is 5 s periodic task-side cost even on an idle page. **HYPOTHESIS** (headers not read: out of this file's scope).

## Top 5 (ranked by expected gain / risk)

1. `reboot_cb` 907 — 600 ms LVGL stall (`vTaskDelay`); replace with one-shot `lv_timer`. Trivial, removable, no risk.
2. `th_bsp_set_brightness` per drag event (323 → bsp.c:122) — full-screen overlay invalidation per event; coalesce to ≤1 per tick, same final value.
3. Synchronous NVS in callbacks: `862` (auth token), `522`/`531` (word daily count) — flash write with cache off freezes the UI; move to one-shot task like `tz_apply_task`.
4. Build all 6 cards (≈182 objects) in `create` at boot (1623); defer cards 1-5 to first `on_show`/scroll.
5. Toast/dialog shadow 24 px @ 50 % (ui_widgets.c:179-180) × ~20 toast sites; drop shadow for toasts. Also: delete `settings_tick` entirely (see §1) — label write belongs in `slider_changed_cb`.
