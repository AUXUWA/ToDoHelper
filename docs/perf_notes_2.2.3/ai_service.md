# ai_service audit — streaming hot path (READ-ONLY, no edits/builds)

Worktree: `.agents/worktrees/perf/ui-smoothness` · docs/PERF_AUDIT_2.2.2.md §3.2 read first (UI 热路径 = 只做可量化、行为不变).

## 0. Where the code actually runs (task context, VERIFIED)
- `ai_service_chat_stream()` → `ai_perform()` → `esp_http_client_perform()` runs on **th_ai** worker
  (`ai_service.c:783` `xTaskCreate(ai_task,...,AI_TASK_PRIO=4)`, stack 8192 `ai_service.c:45-46`).
  So SSE parse + cJSON are **NOT on the LVGL thread**. UI cost is per-event work, not per-parse.
- Events: `sys_event_post_to` = `esp_event_post_to(loop, ..., 0 ticks)` (`sys_events.c:83-92`), loop task
  `th_events` (`sys_events.c:57-65`). Handler for `AI_EVENT_REPLY_CHUNK`: `page_ai_chat.c:903-906` → `stream_chunk()`.
  Whether ui_core marshals that into the LVGL thread (bindings vs `th_events`): **HYPOTHESIS** — binding_add/dispatch
  body not read within budget; `ui_core.c:436-454` only shows registration.

## 1. Per-delta end-to-end (VERIFIED unless noted)
1. `ai_http_event()` ON_DATA (`ai_service.c:477-508`): byte-by-byte scan into `ctx->line[2048]` (no alloc), line reassembly.
2. `handle_sse_line()` (`ai_service.c:443-476`): strips `data:`, `strcmp(payload,"[DONE]")`,
   then **`sys_json_parse(payload, 32)`** (depth-capped cJSON) — one full tree per delta.
3. `cJSON_GetObjectItemCaseSensitive(root,"choices")` → `[0]` → `delta` → `content` (`ai_service.c:464-467`).
4. `stream_append()` (`ai_service.c:423-441`): `memcpy` into `ctx->full` (12 KB PSRAM, allocated on 1st delta only) — O(1) amortized, **0 heap ops after first**.
5. `on_chunk` = `ai_stream_chunk_cb` (`ai_service.c:756-763`) → `sys_event_post_to(AI_EVENT, REPLY_CHUNK, text, strlen+1)`
   → `esp_event_post_to` **mallocs a copy of the data into the queue** (1 alloc) → `th_events` → `stream_chunk()`.
6. `page_ai_chat.c:350-402`: `memcpy` into `s_stream_text[2048]`, `lv_label_set_text_static` (no copy),
   `bubble_trim()`, `bubble_scroll_to(...,true)` — 120 ms throttle on the **scroll animation only** (`AI_CHAT_SCROLL_MS`, `page_ai_chat.c:110`).

**Heap ops per delta ≈ 16–41 alloc/free pairs, all internal RAM:** ~15–40 for the cJSON tree
(one calloc per node + `cJSON_strdup` per key/value; a DeepSeek chunk ≈ 12–20 nodes) + 1 for the event queue copy.
For a ~500-char answer (~60–150 deltas): **1k–6k internal-heap alloc/free pairs per answer**, plus 60–150 wakes of `th_events` and 60–150 label re-layouts.

## 2. §442-476 "per-delta cJSON_Parse" — VERIFIED still present
Exact loop: `ai_service.c:443` `handle_sse_line(ctx,line)` → `459` `sys_json_parse(payload,32)` → `464-475` three
`cJSON_GetObjectItemCaseSensitive` + `cJSON_Delete(root)`. It is per **data line**, i.e. per delta.
Saved by a manual scan: find `"choices"` → first `"delta"` → `"content":"` , then `\uXXXX`/`\n\"`-unescape.
Allocation cost ~**15–40 allocs/delta → 0**; ~40–70 µs/delta → ~4–10 µs/delta.
Rough: **3–7 ms of CPU per 100-delta answer** moved off th_ai, plus a large reduction in internal-heap fragmentation
(th_ai is prio 4 and competes with LVGL for internal RAM, so this partly lands on the UI as jitter).
Risk: MEDIUM — manual scan must handle `\"` escapes, `\uXXXX`, split keys, and `"content":null`; wrong → garbled text.
Keep the `[DONE]` check and depth guard semantics.

## 3. §ai_service_http.c:102-123 — VERIFIED, 3 copies + ~5 allocs per record
`stream_chunk_cb` (`ai_service_http.c:94-131`): `cJSON_CreateObject` → `cJSON_AddStringToObject(obj,"delta",text)`
(strdups text) → `cJSON_PrintUnformatted` (realloc-growing buffer) → `malloc(needed)` → `snprintf(record,"event: chunk\ndata: %s\n\n")`
→ `cJSON_free(json)` → `httpd_resp_send_chunk` → `free(record)`.
= **2 copies of the delta by cJSON + 1 by snprintf + 5-7 allocs per delta**, on the httpd worker.
Fix: hand-rolled escaper writing straight into a stack buffer + `httpd_resp_send_chunk(req,buf,HTTPD_RESP_USE_STRLEN)`;
one pass, zero allocs, one copy.
**Byte-identical framing is achievable**: cJSON's printer escapes exactly `"`→`\"`, `\`→`\\`, short forms
`\b \f \n \r \t`, other `<0x20` → `\u00XX`, and leaves UTF-8 bytes and `/` untouched; key order is insertion order (`{"delta":"..."}`).
So `event: chunk\ndata: {"delta":<escaped>}\n\n` reproduces it byte-for-byte. Risk: LOW-MEDIUM (must match the escape table exactly or the web client sees different bytes).
Same treatment applies to the `done` record (`ai_service_http.c:164-180`) and error record (`152-156`, already snprintf).

## 4. Repeated whole-answer copies / O(n²)
- **String append is NOT O(n²)**: `stream_append` (`ai_service.c:425-440`) and the non-stream body (`ai_service.c:508-524`) both track length and `memcpy` → O(1)/delta. VERIFIED.
- **The O(n²) is on the UI side**: `page_ai_chat.c:400-402` calls `lv_label_set_text_static` + `bubble_trim` + `bubble_scroll_to` for **every** delta, so LVGL re-measures/re-lays-out the whole growing string (~up to 2 KB) per chunk → O(deltas × text length) glyph work on the UI thread. The 120 ms throttle covers the scroll animation, **not** the layout. VERIFIED (by code path).
- End-of-stream `stream_finish()` does one `lv_label_set_text()` copy (`page_ai_chat.c:423`) — fine.
- Truncation inconsistencies: `s_last_reply[AI_MESSAGE_MAX=1024]` (`ai_service.c:73`, `740`, `726`), history `content[1024]`,
  UI buffer 2048, and `char copy[AI_MESSAGE_MAX]` in the done record (`ai_service_http.c:161`). Answers >1023 chars are silently cut for
  history/last-reply/done but shown up to 2047 by chunks. Behavioural bug worth flagging (not perf).

## 5. Event granularity — yes, exactly one UI event per delta
`ai_service.c:762` is the single choke point (called per delta from `handle_sse_line`).
Coalesce there: buffer into e.g. 256 chars / 25–40 ms, flush on threshold, on `REPLY_DONE`, on error, and on abort.
- **Final content unchanged**: `ctx->full` accumulates independently of the callback (`ai_service.c:425,470`) and is what feeds
  `history_append` / `s_last_reply` (`ai_service.c:730-736`). Only the chunked display is regrouped; concatenation is identical.
- **Abort semantics unchanged**: `s_abort` is checked at the top of `ai_http_event` (`ai_service.c:479-481`), i.e. before parse and
  independent of the callback. Coalescing only delays the tail flush → must flush on the error/abort exit path.
- Gain: ~10x fewer `th_events` wakes + label relayouts (60–150 → 6–20 per answer). This is the **largest UI-thread win**,
  est. **15–60 ms of UI-thread layout across an answer**, risk LOW. Flush interval 30 ms is below human perception and below the 120 ms scroll throttle.

## 6. Blocking work / history
- Caller/UI thread is clean: `ai_service_chat_async` only enqueues (`xQueueCreate(1)` + `xQueueSend`), all network/JSON on th_ai. VERIFIED.
- History: preallocated once, 24 × ~1030 B ≈ 24 KB PSRAM (`ai_service.c:226-247`), never grows. Trim path
  `ai_service.c:331-349` does `memmove` of up to 22 entries ≈ **~22 KB moved per round**, under `s_lock`, on th_ai — acceptable but
  avoidable with a ring index (saves ~0.3–0.6 ms/round, off the UI thread; low priority).
- `ai_service_save_history()` (`ai_service.c:906`) writes the whole JSON to SD from th_ai — blocking ms-scale I/O, off UI thread.
- `set_state()` posts STATE_CHANGED on every transition (`ai_service.c:164`) — 2–3 events/answer, fine.

## Priority (cheap → expensive)
1. **P2 — coalesce chunks in `ai_stream_chunk_cb` (30 ms / 64 chars)** — one function, biggest UI win, LOW risk. `ai_service.c:756`
2. **P2 — kill cJSON in `ai_service_http.c:94-131`** (per-record tree) → direct escaped write. No framing change. `ai_service_http.c:102-123`
3. **P3 — manual `content` scan in `handle_sse_line`** → removes 15–40 allocs/delta on th_ai (fragmentation). `ai_service.c:459-467`
4. **P3 — remove per-delta scroll/layout** in `stream_chunk`: only trim+scroll when the text grew past a visible line. `page_ai_chat.c:400-402`
5. **P4 — ring-buffer history** instead of the 22 KB memmove. `ai_service.c:336-346`
6. **P4 — unify the 1024/2048 truncation constants** (correctness, not perf).

All items are "behaviour-identical" candidates for a PATCH under AGENT.md §8.1, measurable with `tools/bench_glyphs.py`
and a serial log of `esp_get_free_internal_heap` deltas across one AI answer.
