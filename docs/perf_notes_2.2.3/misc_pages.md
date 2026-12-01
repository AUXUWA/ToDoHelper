# READ-ONLY audit — misc pages (wifi / weather / splash / common)

Worktree: .agents/worktrees/perf/ui-smoothness · 2026-12-01
Rules referenced: AGENT.md §9.0.1.1 五条铁律 (L1211-1268)
No code edited, no build, no flash.

## Verdict per file
| file | state |
|---|---|
| page_wifi.c | 大部分已按铁律二/四改过（窗口化行复用、refresh_status 比较后写）。**残留 2 处**（F3、F4） |
| page_weather.c | **未过铁律二**：refresh() 无条件重写 5 个 label（F1）+ 图标无条件 set_src（F2） |
| page_splash.c | 干净：timer 有句柄+on_hide 删除，日志走 *_static + 比较，进度是文字省略号不是绘图 |
| page_common.c | 干净：shadow_width=0（:93,:149），无 timer，无每次调用堆分配（除 LVGL 对象本身） |

## F1 — page_weather.c:117-119,138-141 (VERIFIED)
`refresh()` 对 city/temp/cond/detail 四个 label 直接 set_text/set_text_fmt，无"先比较再写"。
调用源：`weather_on_event():397`（两个事件都调用）、`weather_on_show():368`、`weather_create():354`。
症状：每次 WEATHER_EVENT 触发 4~5 个 label invalidate → 整张天气卡片重排；IP 自动定位期
（s_detect_pending 期间连续的 UPDATED）会出现一串连续重排。
修：缓存上次 weather_data_t（或渲染后字符串），逐字段相同则跳过；detail 的"更新 mm-dd hh:mm"
本来每分钟才变，但每次事件都算一次 localtime_r + snprintf（见 F1b）。
F1b：`localtime_r` + `snprintf` 每次 refresh 都跑（:126-137），可只在新读数或分钟变化时算。
收益（估）：稳定态 ~0（事件 900 s 一次）；定位/连点刷新风暴下每次省 4 次 invalidate + 1 次格式化。
风险：低（纯比较缓存；注意 time 分界跨分钟时 detail 必须仍能更新 —— 用 update_ts 做 key 就不用管）。

## F2 — page_weather.c:146 `lv_image_set_src(s_icon, src)` 无条件 (HYPOTHESIS)
src 来自 `ui_assets_weather_src(data.icon)`（ui_assets.c:192），同一 icon 返回同一字符串。
LVGL 9 的 set_src 即使同值也会 invalidate 图片区域并重新走 decoder/cache 查询；
若 src 是文件路径还有 cache miss 风险。
修：与缓存的 icon 指针/字符串比较，相同则跳过 set_src（隐藏/显示标志也要一起比较）。
收益（估）：每次刷新省 1 次图片区 invalidate；频繁刷新时省重复解码查询。
风险：低。**需确认** ui_assets 返回的是稳定指针还是内部静态缓冲（若是每次覆写的缓冲，
字符串比较会永远不等 —— 那就改比 `data.icon`）。

## F3 — page_wifi.c:873 `refresh_scan_hint()` CONNECTED 分支无条件 set_text_fmt (VERIFIED)
`lv_label_set_text_fmt(s_scan_status, "已连接 %s…", ssid)` 没有先比较；同函数其它三个分支
（:875,:877,:879）同样是裸写，但那些是常量串，LVGL 仍会 invalidate。
调用源：`wifi_on_event():933`（`ui_event_bind_all(WIFI_MGR_EVENT, …)` :910 = **每个** WiFi 事件）、
`wifi_on_show():917`、`wifi_create():906`。
症状：扫描/重连期间事件密集 → 每事件一次 label invalidate + 重新排版；LVGL 锁内执行。
修：缓存上次 hint 文本（或 state+ssid 组合），相同则 return。铁律二正文点名 page_wifi 已改，
这一处是漏网的。
收益（估）：每 WiFi 事件省 1 次 invalidate；扫描风暴（多 AP、每条 SCAN_DONE）时线性收益。
风险：极低。

## F4 — page_wifi.c:623 `wifi_manager_connect()` 在 click 回调内同步调用 (HYPOTHESIS)
`connect_clicked_cb` 直接调 `wifi_manager_connect(s_pending_ssid, password)`，回调在 LVGL 锁内
（铁律一）。wifi_manager 大概率要落盘凭据（NVS）并 `esp_wifi_connect()`。
若内部真是同步 NVS commit / esp_wifi_*，就是"持锁 flash 写"，判据直接命中铁律一。
同页面 `wifi_on_show():920` 也在锁内直接 `wifi_manager_start_scan()`。
需查 components/wifi_manager 确认它是投递到 worker 还是就地执行。
修（若确认阻塞）：改成 async 提交（事件回报 WIFI_MGR_EVENT_*），或先切 view 再排队。
收益（估）：消除最坏几百 ms 的整 UI 冻结（NVS commit 典型 20-200 ms + 擦除）。
风险：中（改连接启动时序，需保证 UI 状态机与新的事件回报对齐）。

## F5 — 全页共性（VERIFIED / 无问题项，作为"已达标"证据）
- timer 有主：page_splash.c:90 `s_timer` 句柄、:397 create、:412-413 on_hide `lv_timer_delete`。✔
- page_wifi / page_weather **不创建自己的 lv_timer**，只用 ui_core 的 `on_tick`（wifi 3 s，
  `tick_period_ms=3000` :951），ui_core 会自动暂停 —— 符合铁律四。✔
- **四个文件里没有一处 `lv_anim`**（grep 全空）：WiFi 扫描/连接**没有 spinner 动画**
  （没有 arc 旋转、没有 opa 呼吸），只有文字状态。所以"spinner 成本"为 0；
  反过来说连接中的反馈只有文字，产品上可考虑但性能上无需优化。
- 无 `lv_obj_invalidate` 直调、无 `lv_refr_now`（grep 空）→ 没有强制同步重绘。✔
- 无 `lv_obj_clean`（grep 空）：page_wifi 用 `rows_clear()` + 窗口复用，**不是每次扫描重建 N 行**；
  只有 slot 数变化时才 `lv_obj_delete`/`row_create`（page_wifi.c:338,348,367,464+）。
  SCAN_DONE → `render_scan_list()`，`start == s_win_start` 时直接 return（:497-500）。✔
  RSSI/label 写：`window_paint()` 已用 strcmp 比较 name 与 meta 后再写（:301,:309）。✔
- page_splash 不延迟首帧：app_main.c:346 在慢启动服务**之前**就 `ui_page_switch(UI_PAGE_SPLASH)`；
  停留时长由 app_main.c:179-230 的"最新一行日志已停留 ≥300 ms"驱动，不是固定延时。
  进度是 250 ms tick 的文字省略号（:370-388），无 lv_bar / 无自定义 draw。
- page_common.c：shadow_width 全为 0（:93 back button、:149 tile），无阴影渲染成本；
  `page_header_create` 每次建 2 个对象（row+label，SIZE_CONTENT flex）—— 每页一次，不在热路径。
  唯一的 set_text_fmt 在 :190（placeholder 页，一次性）。**无需优化。**

## 建议优先级
1. F4（若确认为同步阻塞）— 唯一可能造成可见卡顿的项。
2. F2 + F1（weather 一次改完，同一函数）。
3. F3（一行比较，零风险）。
