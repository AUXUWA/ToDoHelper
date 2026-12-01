# page_home.c 流畅度审计（只读，2026-12-01）

文件：`components/ui_pages/src/page_home.c`（1067 行）
侧证：`components/ui_core/src/ui_core.c`、`components/todo_manager/src/todo_manager.c`、
`components/ai_service/src/ai_service.c`、`components/ui_core/include/ui_theme.h`

## 0. 结论先行

**首页没有"每次事件重建控件"的问题**：整个文件里 `lv_obj_clean` 出现 0 次，
`lv_obj_create` 只出现在 6 个 `*_create()` 里（373/451/855/936/957/998）。
渲染路径（today_render / ai_card_render / word_card_render / cal_card_render）
只调 `lv_label_set_text*` / `lv_bar_set_*` / 显隐标志。
也就是说 **TODO 列表变化时的对象创建/释放数 = 0**；也没有"天气块"——天气只是
一个磁贴（719 行 `{ "天气", … UI_PAGE_WEATHER }`），weather 内容在独立页面。

真正的成本在**取数**（清单快照 + 堆分配）和**每 tick 的无条件前置工作**，不在控件。

## 1. 每事件代价 / 版本闸门

- `home_on_event()`（1045-1051）**完全忽略 event_id**，任何投递到首页的事件都跑
  一整条 `home_refresh()`。`ui_core` 只在首页可见时立即派发（ui_core.c:264-288），
  隐藏时只记 id、回显时重放（202-206）——所以事件率直接等于刷新次数。
- `today_render()` 的闸门在 200-205：`version == s_today_version && day && synced && storage`
  才返回。**`todo_version()` 闸门存在且正确**（原子读，todo_manager.c:1351）。
- 闸门通过后（=清单真变了），一次 `home_refresh()` 里的快照分配：
  1. `todo_count_due_today()`（228）——纯计数；
  2. `todo_list_filtered(TODO_FILTER_DUE_TODAY)`（233）——**整份匹配数组拷贝**；
  3. `today_count_done()`（240 → 156 `todo_list_filtered(TODO_FILTER_DONE)`）——
     **再一次整份已完成数组拷贝**，外加 O(done) 循环；
  4. `cal_card_render()`（681）——**第三次** `TODO_FILTER_DUE_TODAY` 快照。
  即：**清单变一次 = 3 次 `heap_caps_malloc_prefer` + 3 次全量拷贝 + 3 次 free**
  （snapshot 在 LVGL 锁内先 `xSemaphoreTake(s_lock)`，todo_manager.c:1285/1302，
  PSRAM 优先、失败回落内部堆）。256 条约 100 KB（1273-1303 注释）。

## 2. 每秒 tick 写了什么

- `page_home.tick_period_ms = 1000`（1066），由 ui_core 建 timer（652）并在隐藏时
  `lv_timer_pause`（635/655）、回显 `resume`（671）——**铁律四满足，页面不自建 timer**。
- 每秒实际写入的标签：摘要（756-765，按 total/pending/storage 脏检）、时钟
  （817，仅当 分/时/日/月/年 变化时写，809-813）、今日卡（202-205 闸门）、
  AI/单词/日历卡（各自指纹）。
- **时钟不是 48 px，也不显示秒**：`ui_font(UI_FONT_BODY)`（972），格式
  `"%04d-%02d-%02d 星期%s  %02d:%02d"`（817）。字体层级只有
  SMALL/BODY/TITLE（ui_theme.h:26-28）；`UI_BUTTON_HEIGHT 48` 是高度不是字号。
  → "48 px 大字每秒跑秒 → 字形抖动"在**本文件不成立**（HYPOTHESIS 被否定）。
  每秒仍有的残余成本：`localtime_r` 3 次（191/640/800）、`snprintf` 在闸门前
  先排版再丢弃（645）、以及 `word_card_render` 在指纹比较**之前**就调了 4 个
  service（551-563：word_get_book/count/cloud_count/daily）。

## 3. 列表重建成本

- 没有"行"控件：`HOME_TODAY_MAX_ITEMS = 2`（39），2 个 label 在
  `today_card_create()` 里一次建好（897-908），此后只 `label_set_text_cached`
  + `obj_set_visible_cached`。**每行 0 次样式调用、无 shadow**（bar 另设
  `shadow_width 0`，887）。
- 所以"就地更新"**已经是现状**；常见场景（勾掉一项）之所以贵，是因为版本号一变
  就重取上面那 3 份快照 + 扫一遍已完成列表，而不是因为重建控件。

## 4. 首帧 / 可延后项

- `home_create()` 一次性建约 40 个对象（抬头 4 + 今日卡 ~11 + 状态行 13 +
  磁贴网格 5），不在 create 里取数（1029 注释）。
- 首次 `on_show()`（1040）`s_cards_dirty = true` → 三卡全量取数：
  `ai_service_has_api_key()`（495）在服务未初始化时**直接读 NVS**
  （ai_service.c:200-207）、`word_stats()`、3 份清单快照。
  可延后/可省：NVS 读可缓存或放初始化；今日卡与日历卡重复的快照可共用。

## 5. 定时器与回调内同步 I/O

- 页面自有 `lv_timer`：**0 个**；没有 on_hide 需求。
- 回调内同步 I/O：**有**
  - `ai_card_render()`（495 → ai_service.c:206）在 LVGL 锁内读 NVS（每 5 tick ≈ 5 s，
    且 on_show 强制时也读）——铁律一"回调里出现 flash 就是 bug"的候选点；
  - `snapshot()` 在 LVGL 锁内取互斥量并大块分配/拷贝（1285/1302），分配失败或
    大量 PSRAM 回落内部堆时会拉长持锁时间。

## 6. 优先级建议（未实施，只读审计）

P1 合并快照：home_refresh 取一次 DUE_TODAY，传给 today_render + cal_card_render；
   count==0 时跳过 done 快照。理论上省 2/3 的清单分配。
P2 on_event 加事件白名单/版本闸门（1045）。
P3 word_card_render 把 4 个 service 调用移进指纹分支之后；cal/today 的
   localtime_r + snprintf 移到闸门之后。
P4 AI 卡的 NVS 读改缓存/异步（495）。
P5 时钟/摘要的 `lv_label_set_text_fmt` 可换 `label_set_text_cached` + 栈缓冲，
   避免每次变动重新 malloc 文本（频率低，收益小）。

风险：P1 需要保持"今日卡与日历卡口径一致"（都走 todo_due_bucket 同一套边界）；
P2 若事件语义里有必须立即反映的（如 TODO 变更），需按 event_id 而非粗暴丢弃。
