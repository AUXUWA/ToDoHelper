1. P1 合并快照：`home_refresh()` 建 `home_todo_snap_t snap`，按需懒加载后传给 `today_render(&st,&snap)` 与 `cal_card_render(&st,force,&snap)`；整次刷新最多 1 次 `todo_list_filtered(DUE_TODAY)`（原 2 次），由 `home_snap_release()` 统一 free。
2. `count == 0` 时不再调 `today_count_done()` → 省掉那次整份 DONE 拷贝；代价：最后一项被勾掉后卡片显示「今天没有到期的待办」，原来的「今天的待办都做完了」+ 满进度条不再出现。
3. P2 早退闸门：`todo_version()` + `todo_total`/`todo_pending` + 存储介质 + `sys_time_synced()` + 分钟级时钟 + 跨天 `day_key` 全等、无脏卡、且 AI 轮询未到（`HOME_AI_POLL_TICKS`）时 `home_refresh()` 直接 return，纯空转 tick 零标签写入。
4. 1 Hz tick 仍在分钟/日变化时刷新时钟（秒不显示）；跨天由 `day_key` 覆盖；AI 卡最多晚 5 s（与原轮询周期一致）；`word_event_cb` 置 `s_cards_dirty` 仍强制全量刷新。
5. 未编译（任务禁止 build/flash）：快照生命周期全在 `home_refresh()` 栈内，日后在其后新增提前 return 必须先 `home_snap_release()`。
