# READ-ONLY audit — sync_server / http_router / word_service (perf/ui-smoothness)

Worktree: `.agents/worktrees/perf/ui-smoothness` · ESP-IDF v6.1 · audit only, nothing edited/built/flashed.
Inputs read: `docs/PERF_AUDIT_2.2.2.md` §3.1 #4, §3.2 #3/#4; `components/sync_server/src/sync_server.c` (all 1095 lines);
`components/http_router/src/http_router.c` (602); `components/word_service/src/word_service.c:1655-1804`;
`components/sync_server/web/index.html:1280-1389`; `components/word_service/src/word_service_http.c:500-619`.

## 1) 168 KB embedded page — response path, headers, no ETag

Path: route table `sync_server.c:826-827` (`/` and `/index.html` → same handler) → `root_get_handler` `sync_server.c:399-405`.

```c
const size_t len = (size_t)(index_html_end - index_html_start);   // 401
httpd_resp_set_type(req, "text/html; charset=utf-8");             // 402
httpd_resp_set_hdr(req, "Cache-Control", "no-cache");             // 403
return httpd_resp_send(req, (const char *)index_html_start, len); // 404
```

VERIFIED: no `ETag`, no `Last-Modified`, no `If-None-Match` handling anywhere in the file (grep of `ETag` → 0 hits).
VERIFIED: `no-cache` alone forces a full 200 + 168 KB body on every load; with one httpd task
(`sync_server.c:1022-1032`, single uri handler, `max_open_sockets=5`) the send occupies the task ~0.7 s
(§3.2 #3). Every page refresh re-sends the identical byte range from flash-mapped rodata.

Proposal (shape-preserving):

```c
#include "esp_app_format.h"                     /* esp_app_get_elf_sha256_str() */
static const char *page_etag(void)              /* "…64 hex…", computed once */
{
    static char etag[72];
    if (etag[0] == '\0') snprintf(etag, sizeof(etag), "\"%s\"", esp_app_get_elf_sha256_str());
    return etag;
}
/* in root_get_handler, before set_type: */
char inm[80];
if (httpd_req_get_hdr_value_str(req, "If-None-Match", inm, sizeof(inm)) == ESP_OK &&
    strcmp(inm, page_etag()) == 0) {
    httpd_resp_set_hdr(req, "ETag", page_etag());
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    httpd_resp_set_status(req, "304 Not Modified");
    return httpd_resp_send(req, NULL, 0);       /* no body, Content-Length: 0 */
}
httpd_resp_set_hdr(req, "ETag", page_etag());
```

Why behavior is preserved:
- Keep `Cache-Control: no-cache` (must keep). It means "revalidate every time", not "don't store"; with the ETag the client sends `If-None-Match` and gets 304. If we switched to `max-age` a client could show the *old* page after OTA.
- The page is `EMBED_FILES` in the app image, so the app SHA-256 covers it: after OTA the ETag changes → 200 with new page → WebView/browser reloads. No manual cache-busting needed, and no stale-page window.
- 304 keeps the envelope's other headers (`Cache-Control`) so proxies/clients keep revalidating.
- Response shape (status/body) changes only for revalidating clients, which is exactly what HTTP 304 is for; a client that does not send `If-None-Match` sees the old 200 + headers + ETag.

Est. gain: ~0.6-0.7 s of httpd-task occupancy removed per page load after the first (VERIFIED that the body is the cost per §3.2 #3 measurement; the 304 saving itself is HYPOTHESIS ≈ full body time).
Risk: LOW. Watch: some WebViews cache 304s aggressively across app restart - irrelevant here since `no-cache` still revalidates; ETag string must be quoted per RFC 7232 (done above).

## 2) `device/status` — cJSON node count and fixed-shape replacement

`sync_server.c:455-503`. Fields in emission order (this IS the byte order of the current body, because
`cJSON_PrintUnformatted` prints object children in insertion order - VERIFIED, no `cJSON_SortObject` call):

| # | key | source | cJSON type |
|---|---|---|---|
| 1 | `uptime_s` | `sys_time_ms()/1000` | number (int-valued) |
| 2 | `free_heap` | `heap_caps_get_free_size(MALLOC_CAP_8BIT)` | number |
| 3 | `min_free_heap` | `esp_get_minimum_free_heap_size()` | number |
| 4 | `free_psram` | `heap_caps_get_free_size(MALLOC_CAP_SPIRAM)` | number |
| 5 | `routes` | `http_router_count()` | number |
| 6 | `sse_clients` | `sync_server_sse_clients()` | number |
| 7 | `wifi_rssi` | `st.wifi_rssi` | number |
| 8 | `wifi_connected` | `st.wifi_connected` | bool `true`/`false` |
| 9 | `time_synced` | `sys_time_synced()` | bool |
| 10 | `server_ts` | `sys_time_ts()` | number |
| 11 | `url` | `sync_server_url()` | string |
| 12 | `url_ip` | `sync_server_ip_url()` | string |
| 13 | `ip` | `wifi_manager_get_ip()` | string |
| 14 | `static_ip` | `wifi_manager_get_static_ip()` | string |

VERIFIED count: 15 cJSON nodes (1 object + 14 items), of which 4 string items each allocate a
`valuestring` copy → ~19-20 heap allocations, plus `cJSON_PrintUnformatted` (`sync_server.c:497`)
allocating + growing an output buffer (≈200-260 B) → ~21-24 heap ops per request (the "~40" in §3.2 #4 is
in the right order; exact count depends on cJSON internals).

Replacement sketch (identical bytes, no cJSON):

```c
char body[384];
const int n = snprintf(body, sizeof(body),
    "{\"uptime_s\":%lld,\"free_heap\":%u,\"min_free_heap\":%u,\"free_psram\":%u,"
    "\"routes\":%u,\"sse_clients\":%u,\"wifi_rssi\":%d,\"wifi_connected\":%s,"
    "\"time_synced\":%s,\"server_ts\":%lld,\"url\":\"%s\",\"url_ip\":\"%s\","
    "\"ip\":\"%s\",\"static_ip\":\"%s\"}",
    (long long)(sys_time_ms()/1000), (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT), ...);
return http_reply_ok(req, body);
```

Byte-compat notes (all VERIFIED from code, no client depends on order, but keep it anyway):
- Key order above must be preserved verbatim; cJSON emits exactly this order with no spaces.
- `wifi_connected`/`time_synced`: cJSON emits bare `true`/`false` → `%s` with `?"true":"false"`.
- Numbers: cJSON prints an integral double as `%d` when it fits in `int`; `server_ts` (≈1.79e9) still fits, but after 2038-01-19 it exceeds `INT_MAX` and cJSON falls back to `%1.17g` (`"2.147483648e+09"`). Forced `%lld` is therefore *not* byte-identical in the far future - acceptable, and arguably more correct; if strict identity matters, mirror the `INT_MAX` branch.
- Strings must be JSON-escaped: `url`/`ip`/`static_ip`/`url_ip` come from config/DHCP/hostname and can contain `"` or `\` if the hostname was set oddly. Reuse `json_escape()` (`http_router.c:299`) or reuse `http_reply_json` and only fix the node building.
- Envelope unchanged: `http_reply_ok` → `{"code":0,"msg":"ok","data":<body>}` (`http_router.c:350`); the body is ≤512 B so it still goes through the stack buffer (`http_router.c:344-346`), i.e. one copy, no heap at all.
- Client dependency check: the embedded JS reads fields **by name**, never by index/position -
  `index.html:1342` (`status.wifi_connected`, `status.wifi_rssi`), `1357` (`status.free_heap`,
  `status.free_psram`), `1358` (`status.uptime_s`), `1359` (`status.time_synced`),
  `1361` (`status.sse_clients`), `1380-1381` (`status.url_ip`, `status.url`). So order is free, but
  nothing in-tree parses positionally. The only consumers are `tools/*.py` (read `json["routes"]` etc.)
  - also key-based.

Extra win in the same handler (VERIFIED, `sync_server.c:476` + `488-492`): `sync_server_url()` calls
`refresh_url()` (snprintf + `wifi_manager_get_ip()`), then `sync_server_ip_url()` calls
`wifi_manager_get_ip()` **again** → two netif queries + two format calls per request, and both on the
httpd task. Hoist one `wifi_manager_get_ip()` and derive both strings from it.

Est. gain: ~21-24 heap ops → 0, ~150-250 µs CPU per poll (HYPOTHESIS, cJSON print is the bulk),
plus removal of variable-size allocations that fragment the internal heap (§3.2 #2 rationale).
Risk: LOW-MEDIUM (only the escaping and the number formatting nuances above).

## 3) Token/auth cost per request; SSE broadcast allocations

Auth path: `router_dispatch` (`http_router.c:197-254`) → `http_get_path` into a 256 B stack buffer →
linear scan of all 64 route slots (`http_router.c:215-235`) with `pattern_match` doing
`strchr` + `strlen(path)` + `strcmp` per candidate (`http_router.c:127-167`) →
`need_auth = auth_required || is_write_method()` (`:248`) → `http_router_check_auth` →
`sync_server_check_auth` (`sync_server.c:302-320`) which calls `http_get_path` **again** into a second
128 B stack buffer (`:304-305`).

- VERIFIED: on the happy path there is **no NVS read and no lock**: `token_matches` (`sync_server.c:269-289`)
  compares the cached `s_auth_token` (`:277`); NVS + config lock only on the failure path (`:287`, called once).
  So per-request auth cost ≈ one header walk (`httpd_req_get_hdr_value_str`, ~5-8 headers) + one 80 B
  stack buffer + `strcmp` → single-digit µs. Not a hot-path problem.
- VERIFIED waste: the path string is copied twice per authenticated request (256 B + 128 B of stack) purely
  for the log line. Fix: pass `req->uri` (or the already-extracted `path`) into the auth hook, or log
  `req->uri` - removes a 128 B frame and one strlen walk. Est. ~10-20 µs/request (HYPOTHESIS).
- VERIFIED: `is_write_method()` means **every** POST/PUT/PATCH/DELETE runs the token compare even when no
  token is configured? No - `sync_server_check_auth` returns `true` immediately when `!s_auth_enabled`
  (`:309-312`). So the LAN-default path is just the 256 B path copy. Cost ~1-2 µs.

SSE broadcast: `sync_server_broadcast_event` (`sync_server.c:669-713`).

```c
const size_t needed = strlen(event_name) + strlen(payload) + 32;   // 676
char *chunk = malloc(needed);                                      // 678
snprintf(chunk, needed, "event: %s\ndata: %s\n\n", ...);           // 682
sse_lock();                                                        // 689
for (each subscriber) { char *copy = strdup(chunk); ... xQueueSend(q, &copy, 0); }  // 697-705
```

VERIFIED allocations per message: **1 malloc + 1 snprintf + N × strdup** (N = attached subscribers, ≤3,
`SYNC_SSE_MAX_CLIENTS` `:87`), all under the SSE mutex, plus `free(chunk)` at `:709` and one
`sys_event_post_to` (`:711`). `notify_handler` (`:859-876`) first takes the mutex to count
(`sync_server_sse_clients` `:588-594`) - so 2 mutex round-trips per notification.

Fix options (keep wire bytes identical):
- (a) refcounted single chunk: `atomic_int refs = N`; queue the same pointer to all N, each SSE task
  `atomic_fetch_sub` and frees at 0 → 1 malloc instead of 1+N; wire bytes unchanged.
- (b) keep strdup but pre-size: `malloc(needed)` once and `memcpy` per copy instead of `strdup` (avoids
  strlen re-walk) - marginal.
- (c) avoid the count mutex in `notify_handler`: `sse_clients_locked` is used only to skip formatting; a
  cheap `__atomic` counter updated in register/unregister removes one mutex per notification.
Est. gain: ~3-9 µs + 1-3 fewer free-list ops per event (HYPOTHESIS); fragmentation benefit is the real win
(§3.2 #2: variable-size allocs on the internal heap).
Risk: MEDIUM for (a) - refcount bug = double free; LOW for (c).

## 4) `GET /words/today` rebuilds the queue and resets progress - CONFIRMED

Route: `word_service_http.c:613` → `today_get_handler` → `word_get_today()` (`word_service.c:1751`).
VERIFIED, `word_service.c:1794`: **unconditional** rebuild on every request (local path only):

```c
esp_err_t err = build_queue();          // 1794  <-- every GET, no day check, no emptiness check
...
xSemaphoreTake(s_lock, portMAX_DELAY);
const size_t total = s_queue_len;       // 1800
```

and inside `build_queue` (`word_service.c:1670-1749`):

```c
heap_caps_calloc_prefer((size_t)s_daily_count * 2 + 1, sizeof(uint16_t), 2, ...);  // 1682 (PSRAM)
for (i < s_count && len < capacity) due reviews ...      // 1696-1705 pass 1
insertion sort by next_review_ts                          // 1708-1716  O(due^2)
for (i < s_count && len < capacity) unseen ...            // 1719-1723 pass 2
for (i < s_count && len < capacity) { already? scan len } // 1726-1740 pass 3  O(s_count*len)
heap_caps_free(s_queue); s_queue = queue;                 // 1742-1743
s_queue_len = len;
s_queue_pos = 0;                                          // 1745  <-- progress reset
```

Progress loss mechanism (VERIFIED, not a hypothesis): `s_queue_pos` is the shared cursor for
`/words/next` (`:1869-1872`: `index = s_queue[s_queue_pos++]`), for the cloud branch (`:1843-1846`), and
for `word_get_position()` (`:1937`, `study progress: pos/len`). `word_get_today` itself copies from
`s_queue[0..]` (`:1799-1804`) and **does not use** `s_queue_pos`, so the page payload is stable - but any
today-poll while the user is mid-session rewinds the `/next` cursor to card 0. Symptom in the tree:
`README.md:371` "`sync` returns `started:true`、串口 `study progress: 0/55`, 而 `/words/today`..." - the same
class of bug. The page polls today on entry/focus and after each review save, so the cursor resets
repeatedly during one session.

Also VERIFIED: `build_queue` uses `now_stamp()` only as a due filter (`:1689`, `:1701`) - it never keys the
queue to a calendar day, so "the same queue" must be reconstructed from "same day + same progress".

Proposal - idempotent rebuild, identical payload:

```c
static int64_t s_queue_day = INT64_MIN;   /* local day stamp the queue was built for */
static uint32_t s_queue_gen;              /* bumped by set_daily_count / book reload / sync */

static bool queue_is_fresh(void)
{
    return s_queue != NULL && s_queue_len > 0 &&
           s_queue_day == today_stamp() &&          /* now_stamp()/86400 in local tz */
           s_queue_gen == s_progress_gen;           /* bumped in review_post / word_set_daily_count / word_cloud_* */
}
/* in word_get_today, replace line 1794: */
if (!queue_is_fresh()) { esp_err_t err = build_queue(); if (err != ESP_OK) return err; }
```

- Do **not** reset `s_queue_pos` in `build_queue` for the idempotent path; keep the reset in the explicit
  rebuild sites (`:370`, `:895`, `:938`, `:1023-1026`, `:1533`, `:1916`, `:2092-2093`, `:2123`) which are
  real invalidation points (book reload, sync, daily-count change, history clear).
- Payload identical because `s_queue_len` and the array contents are the same byte array that the previous
  call would have rebuilt; `count` (`:1800`) and the `book`/`stats`/`server_ts` wrapper are untouched.
- Day rollover: compare a day stamp computed from `now_stamp()` (already local-time based); at midnight the
  stamp changes → one rebuild → the "today" set changes exactly as it does today.
- Progress: since `/next` advances `s_queue_pos`, a due word whose `next_review_ts` passes later the same
  day won't join the queue until the next rollover - that is *already* the semantics of a day queue, and it
  is the behavior the page relies on (`count` stable while studying).
- If you want to pick up newly-due cards without a rebuild, gate on `s_queue_pos >= s_queue_len` (wrap,
  `:1869-1870`) - the queue is empty-by-advance and a rebuild there is progress-neutral.

Est. gain: removes 3 × `s_count` traversal + one PSRAM calloc/free + the O(len²) insertion sort + the
O(`s_count`×len) pass 3 per request. `s_count` ≈ 2500 (CET-6 book) and `len` ≤ `daily_count` (~55), so the
worst case is ~2500 + 2500 + 137k compares ≈ 1-3 ms of httpd task time and 1 PSRAM alloc per today poll
(HYPOTHESIS on the ms figure, VERIFIED on the work performed). Plus it fixes the real user-visible bug
(progress reset).
Risk: MEDIUM - invalidation set is the whole risk. Missing a bump (`s_progress_gen`) means stale cards
until midnight; missing a `s_queue_pos` reset at a genuine invalidation means `/next` runs off the end of
the old array. Cover with: bump the gen in every site that today assigns `s_queue_pos = 0`.

## 5) O(n)/O(n²) per request on the httpd task; stack buffers

Confirmed hot spots (all on the single httpd task, `sync_server.c:1022-1032`):
1. `http_router.c:215-235` - linear scan of `HTTP_ROUTER_MAX_ROUTES` (64, `http_router.h:?`) per request;
   `pattern_match` recomputes `strlen(path)` (`:130`) and `strlen(suffix)`/`strcmp` (`:149-153`) **for every
   candidate** → ~64 × (strlen + strcmp) ≈ 200-400 B of scanning per request. O(R×L), not O(n²), but it is
   per-request and pure waste; cache `path_len` once outside the loop (one-line fix, ~10-15 µs).
2. `word_service.c:1726-1740` pass 3 - O(`s_count` × `len`) linear "already present" scan (worst ~137k
   uint16 compares). Replace with a `uint8_t seen[s_count]` bitmap (or a single pass using `s_progress`
   due order) → O(`s_count`). Only reachable when the day is short of cards.
3. `word_service.c:1708-1716` - insertion sort O(due²) on up to `daily_count` (≈55) items: negligible
   (≤3k compares) unless `daily_count` is raised.
4. `sync_server.c:676-682` - `strlen(event_name) + strlen(payload)` then `snprintf` then N × `strdup`
   (each `strdup` re-walks the string) → 1+N mallocs and 2+N strlen passes per SSE message.
5. `sync_server.c:476+488-492` - `wifi_manager_get_ip()` twice per `device/status` (see §2).
6. `http_reply_json` `http_router.c:343` - `strlen(data)` + `strlen(safe_msg)` + `snprintf`, and the caller
   already built `data` with its own snprintf: 2 copies of every JSON body. For the fixed-shape status body
   this disappears entirely (§2).

Stack buffers on the httpd task (stack = 6144 B, `sync_server.c:1029`): **no buffer >2 KB - VERIFIED**.
Largest are `char small_body[512]` (`http_router.c:344`, plus `safe_msg[128]`), `char path[256]`
(`http_router.c:199` and `:554`), `char safe[192]`/`data[256]` (`:408-412`), `char path[128]`
(`sync_server.c:304`), `char provided[80]` (`:271`). Nested worst case: `router_dispatch` 256 B frame held
across the handler + 128 B auth path + 640 B reply buffer ≈ 1.1 KB, leaving ~5 KB for cJSON print recursion
and lwIP/pbuf work - comfortable but the duplicated path buffers (256+128) and the 512 B body are the
cheap wins listed above. `http_read_body` (`http_router.c:444-483`) mallocs `content_len+1` up to 16 KB
**in internal RAM** for every POST body - a 16 KB request body can fail on a tight internal heap; consider
a PSRAM-preferred allocation for bodies >2 KB.

## Summary table

| # | file:line | symptom | root cause | fix | gain | risk |
|---|---|---|---|---|---|---|
| 1 | `sync_server.c:399-405` | 168 KB resent every load, httpd blocked ~0.7 s | no ETag/If-None-Match | SHA-256 ETag + 304, keep `no-cache` | ~0.7 s/load | LOW |
| 2 | `sync_server.c:455-503` | ~21-24 heap ops per poll | cJSON tree + PrintUnformatted for a fixed 14-field shape | snprintf in same key order | ~150-250 µs, 0 allocs | LOW-MED |
| 3 | `sync_server.c:676-705` | 1+N mallocs + 2 mutex per SSE msg | per-subscriber strdup | refcounted single chunk / atomic counter | 3-9 µs/msg | MED |
| 4 | `word_service.c:1794,1745` | queue rebuilt + `s_queue_pos=0` every today poll → study progress rewinds | unconditional `build_queue()` | day stamp + gen + emptiness gate | ~1-3 ms + fixes bug | MED |
| 5 | `http_router.c:130,149` | 64-route scan recomputes strlen each candidate | strlen inside loop | hoist `path_len` | ~10-15 µs/req | LOW |
| 6 | `word_service.c:1726-1740` | O(2500×55) scan in pass 3 | linear "already queued" check | bitmap | up to ~1 ms (cold) | LOW |

VERIFIED: everything read from the files above. HYPOTHESIS: all µs/ms figures (no build/flash allowed;
numbers are derived from operation counts, not measurement).
