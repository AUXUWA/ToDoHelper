# page_todo.c smoothness — implementation notes (2 changes only, no build)

1. Footer (`:775`): `s_more` 文案改成 key 缓存 `s_more_key{label, filter_index, total, item_count}`；key 不变就整块跳过 snprintf + strcmp + 两趟 flag 检查（滚动路径每像素一次）。
2. `row_apply` (`:365`): 开头新增提前返回 —— 同一 `paint_id`、同一标题原文、同 `due_ts`、done/prio/sync 派生值与已写状态一致时直接 return，连 `char want[192]` 格式化与 `due_badge_text()` 都不跑。
3. 行结构新增 `paint_valid / paint_id / paint_due / paint_title[TODO_TITLE_MAX]`（PSRAM 行表 +~145 B/行，窗口 ≤ 9 行 ≈ 1.3 KB）；`rows_clear()` 已 memset，缓存自动失效。
4. 视觉：两者都只是跳过"本来就会被现有 strcmp/状态守卫判定为不变"的写；无布局、无控件结构、无文案改动，`row_apply` 的写路径一行未改。
5. 风险：标题缓存是原文精确比对（非 hash，无碰撞）；`due_ts` 精度比旧的待办分档更严，只会少跳过、不会错跳过；未编译验证（按要求不 build）。
