# Boot path audit — main/app_main.c + components/voice_service

READ-ONLY audit. Worktree `.agents/worktrees/perf/ui-smoothness`. Baseline `docs/PERF_AUDIT_2.2.2.md` §3.1 #3
(`voice_service_init()` 585 ms on the boot critical path, −400~580 ms, MEDIUM risk "internal RAM peak /
wake-word availability moves later").

## 1. Exact boot sequence (VERIFIED, app_main.c)

`app_main()` `app_main.c:240`

| # | step | line | UI gate? |
|---|---|---|---|
| 1 | `sys_log_init()` | 243 | yes (splash log ring) |
| 2 | `sys_config_init()` | 253 | yes |
| 3 | `sys_events_init()` | 254 | yes (READY bus) |
| 4 | `th_bsp_init()` display+LVGL | 278 | **hard** |
| 5 | `storage_manager_init()` | 283 | **blocks** (mount+recover) |
| 6 | `ui_assets_init()` | 288 | **hard** |
| 7 | `ui_core_init()` | 323 | **hard** |
| 8 | `ui_pages_init()` | 326 | **hard** |
| 9 | `ui_page_switch(UI_PAGE_SPLASH)` | 345 | splash visible |
| 10 | `run_modules(false)` | 351 | **no-op** — no row has `after_ui=false` |
| 11 | `run_modules(true)` | 353 | **the slow serial band, all modules** |
| 12 | `wait_for_boot_log(BOOT_HANDOVER_MAX_MS)` | 357 | bounded ≤1000 ms |
| 13 | `ui_page_switch(UI_PAGE_HOME)` | 359 | **home = UI ready** |
| 14 | `sys_status_publish()` / `SYS_EVENT_READY` | 370-371 | post-UI |
| 15 | `SYS_LOGI("ready (storage=%s)")` | 377 | text "ready" |
| 16 | `sys_heap_log("boot complete")` | 378 | **logged AFTER home is up** |

Module table `app_main.c:83-100`; runner `:102-137`, strictly serial `m->init()`, `"module '%s' ready"`
`:118`, `sys_heap_log(m->name)` `:123`. **Every row is `.optional=true, .after_ui=true`** — not one module is
declared pre-UI-critical, yet all run before step 13. Structural issue: `after_ui` orders modules against the
splash, it does not stop the home page from waiting for them.

### Splash hold `app_main.c:178-238`
`BOOT_LOG_ON_SCREEN_MS 300` `:58`, `BOOT_HANDOVER_MAX_MS 1000` `:68`, `BOOT_HANDOVER_POLL_MS 20` `:71`.
`newest_log_uptime_ms()` `:190-198` → `sys_log_recent_get(0,…)->uptime_ms`. `wait_for_boot_log()` `:221-238`
samples the newest line **once** at `:223`, then polls every 20 ms until `now-newest_ms >= 300` `:228` or the
1000 ms deadline `:231`.

**It does NOT wait 300 ms per log line.** Single 300 ms budget from whatever line was newest at call time:
- newest line already ≥300 ms old (normal: `run_modules(true)` takes seconds) → exits first iteration ≈ 0 ms;
- `newest_ms == 0` (empty ring) → `while` never runs ≈ 0 ms;
- worst case 300 ms + ≤20 ms poll `:236`; the 1000 ms cap only trips on a timestamp pathology.
The documented 3530/3807 ms boot-to-home (`:216-217`) lives in `run_modules(true)`, not here.

## 2. `voice_service_init()` — voice_service.c:1359-1419 (VERIFIED)

1. `:1365` `s_codec_lock` mutex — internal, tens of bytes.
2. `:1370-1372` 3 NVS reads (ASR URL, TTS URL, `SYS_KEY_VOICE_WAKE`, default `VOICE_WAKE_BUTTON`).
3. `:1374-1379` **only real allocation**: `s_pcm = heap_caps_malloc(VOICE_MAX_SAMPLES*2, MALLOC_CAP_SPIRAM)`
   → **PSRAM**, `VOICE_MAX_SAMPLES` `:48` = 10 s @16 kHz mono = **320 KB**. `:1376` fallback is plain
   `malloc()` = **320 KB internal RAM** → the audit's MEDIUM risk; also a hard-boot killer on an "optional" module.
4. `:1383` `s_initialized = true`.
5. **No codec open** — deliberate, `:1386-1399` (~20 KB internal permanently; PHY re-init
   `phy_track_pll_init → esp_timer_create` aborted). Audio lazy via `ensure_audio()` /
   `voice_service_ensure_audio_async()` `:147-191`, task `th_audio` `:184`.
6. `:1402` `voice_service_register_http()` → 3 routes `/api/v1/voice/{status,config,speak}` `:1335-1353` via
   `http_router_register()` — **router table, not httpd**, so order-independent vs `sync_server`.
7. `:1408-1414` **only if `s_wake_mode == VOICE_WAKE_KEYWORD`** → `voice_wake_start()`.

**Where the 585 ms lives:** `voice_wake.c:255` → `esp_srmodel_init("model")` `:269` +
`esp_srmodel_filter(ESP_WN_PREFIX)` `:271` + `afe_config_init("M",…,AFE_TYPE_SR,LOW_COST)` `:280` +
`esp_afe_handle_from_config` `:295` + **`create_from_config` `:301`** + `get_feed_chunksize` `:306` +
`xTaskCreate(wake_task,"th_voice_wake")` `:311`. **Conditional**: 585 ms only in KEYWORD mode; 0 in the
default BUTTON mode. Any claim must name the measured mode. AFE: `memory_alloc_mode =
AFE_MEMORY_ALLOC_MORE_PSRAM` `:291`, `afe_perferred_core = 1` `:292`, scratch via
`heap_caps_malloc_prefer(…,2,MALLOC_CAP_SPIRAM,MALLOC_CAP_DEFAULT)` `:141-145`.

Tasks/timers at boot: **only** `th_voice_wake` (`:311`, keyword). No `esp_timer`. `th_audio`/`th_record`/
`th_asr`/`th_tts` (`voice_service.c:184,605,1061,1143`) are on demand. Wake-loop delays
(`voice_wake.c:162,170,177,184,197,213,245`) are inside the task → already overlap UI.

Dependencies on ready-at-boot:
- wake word: **yes** (deferral moves keyword-wake availability to ~t(home)+585 ms);
- mic/speaker: **no** (lazy);
- HTTP routes: **no** (router table; only a short 404 window on a deferred worker);
- events/`sys_status`: **none posted at init**; only UI consumer is `page_ai_chat.c:627,665`
  (`voice_service_audio_ready()`), not the home page → **no first-frame dependency**.

**Can it move to a one-shot task after home? Yes** — `th_audio` is exactly that pattern
(`voice_service.c:170-190`: lock + `xTaskCreate` + one-shot). Reorder: keep `s_pcm` alloc +
`s_initialized=true` + `voice_service_register_http()` synchronous (cheap, keeps route + predicate
validity); move **only** the `voice_wake_start()` call `:1408-1414` into the deferred task under
`s_init_lock` so a concurrent wake-mode toggle cannot double-start. Nothing else reorders.

## 3. First-frame-critical vs deferrable (VERIFIED unless noted)

| module | evidence | verdict |
|---|---|---|
| `wifi_manager` | `wifi_manager.c:655` guard+start; assoc/DHCP async | deferrable |
| `todo_manager` | `todo_manager.c:910-928`, `storage_available()` → sync JSON read+parse; audit #1 (read twice, parse 2-3×) | data for home — moving it empties frame 1; fix audit #1/#2 instead (−30~50 ms) |
| `weather_service` | `weather_service.c:1294` mutex/sem/queue/NVS, then **`weather_refresh_async()` or `weather_detect_location_async()`** (worker `th_weather`, `xTaskCreate`) | **async → deferrable** (VERIFIED) |
| `calendar_service` | `:462-495` NVS+`apply_tz`+`sys_event_subscribe(CONNECTIVITY)`; `sntp_start()` `:492` only if `have_ip()`; SNTP `esp_netif_sntp_init` `:214` async + `th_ntp` `:99` | **cheap+async → must stay** (clock) |
| `maimemo_client` | `:2956` guard; request triggered by connectivity event, not init (`app_main.c:363-372`) | deferrable |
| `word_service` | `:2545` guard; `/words/today` work per-request (audit #4) | routes only → deferrable |
| `sync_server` | `:1079-1094` → `sync_server_start()` starts **httpd** synchronously; failure only `SYS_LOGW` | deferrable (cost unmeasured → HYPOTHESIS) |
| `idle_face`/`ai_service`/`ota_service`/`debug_shell` | guards (`ai_service.c:1052` …) | deferrable |
| `voice_service` | §2 | **deferrable, biggest win** |

First-frame-critical = steps 1-9 of §1 + calendar/SNTP *start*.

## 4. Does deferring reduce "boot complete"? (VERIFIED reasoning)

`boot complete` is `:378`, after home. The felt number is `:359`. So −585 ms (keyword) / ~0 (button) to
home, and it is **not just shifting**: the 585 ms is serial model-load on the boot task; on a worker it
overlaps `wait_for_boot_log` (≤300 ms) and the first home frames, while still competing for CPU → expect
**−300~500 ms** wall clock, not 585; the audit's −400~580 ms is optimistic. The hold may also shrink to 0
(no fresh "voice ready" line as newest) — it never grows.

## 5. `vTaskDelay` in init that could overlap (VERIFIED)

`app_main.c:236` only (deliberate 20 ms polls). `voice_wake.c:162-245` inside `wake_task`.
`weather_service.c:991,1076,1116` worker retries. `word_service.c:223,239,1160` debounce/poll workers.
`calendar_service.c:99` `th_ntp` create. **No init body sleeps**, so nothing absorbs the 585 ms — only
moving it off the boot task overlaps it.

## Top 5

1. `app_main.c:353` serial `run_modules(true)` blocks home though all rows are `.optional` — run
   `after_ui` modules on one worker after `:359`. −300~500 ms. Risk LOW (ordering) / MEDIUM (concurrent
   RAM peak). VERIFIED code.
2. `voice_service.c:1408-1414`→`voice_wake.c:269-311` = the 585 ms, **keyword mode only**. Move that one
   call to a one-shot task (pattern `voice_service.c:170-190`). −400~580 ms keyword / 0 button. VERIFIED.
3. `voice_service.c:1374-1379` 320 KB `malloc()` internal fallback = MEDIUM risk + potential abort; log and
   fail instead (`ESP_ERR_NO_MEM`) or shrink `VOICE_MAX_RECORD_MS`. 0 ms, risk removed. VERIFIED.
4. `app_main.c:221-238` single-sample 300 ms hold is already the fixed version — do not re-touch; real
   cost 0-300 ms, can only shrink. VERIFIED.
5. Next-heaviest deferrables: `sync_server.c:1079-1094` (httpd) and `todo_manager.c:927` (JSON);
   `calendar_service.c:492` must stay. Whole-band move ≈ −400~800 ms total. HYPOTHESIS on those two costs.

## Verification plan
1. `idf.py monitor`, log level DEBUG: delta between `sys_heap_log` `"ui_pages"` `:327` and `"ready"` `:377`
   = the band to shrink; `module '%s' ready` `:118` gives per-module attribution.
2. Re-baseline boot-to-home against `app_main.c:216-217` (3530/3807 ms).
3. Internal-RAM peak: `heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)` in `sys_heap_log` before/after;
   watch for the PHY abort signature documented at `voice_service.c:1392`.
4. Wake-word regression: `AFE ready: wakenet …` (`voice_wake.c:307`) must still appear; "hi ESP" must wake
   within ~1 s of home.
