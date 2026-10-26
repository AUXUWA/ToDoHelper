# 性能审查与优化记录（v2.2.2，2026-10-26）

本轮目标：**开机、内部 RAM、UI 热路径**三件事，只做「能上机量化 + 行为不变」的改动；
版本号按 `AGENT.md §8.1` 取 **PATCH**（没有新功能/新页面，没有路由、存储格式、NVS 语义变化）。

## 1. 结果（真机 COM34，同一张 SD 卡）

| 指标 | v2.2.1（改动前） | v2.2.2（改动后） | 证据来源 |
|---|---|---|---|
| `boot complete`（串口时间戳） | 4218 ms | **3611 ms**（−14.4%） | `build/boot_baseline.log` vs `build/boot_2.2.2.log` |
| 字库就绪（读 1.25 MB TTF） | 429 ms（SD → PSRAM） | **10.8 ms**（mmap，零拷贝） | `TH:ui_fonts: font: ... zero copy` |
| storage init 总耗时 | 401 ms | **262 ms** | `TH:storage: init phases:` |
| └ 掉电恢复扫描 | 220 ms | **85 ms** | 同上 |
| PSRAM 空闲（开机后） | 7106 KB | **8257 KB** | `TH:heap: after boot complete` |
| 单个新字光栅（`bench_font_ram.py`） | 614 µs | 614 µs（不变） | 真机跑 `tools/bench_font_ram.py` |
| 整屏重绘（`bench_glyphs.py`，含 22 ms 刷屏） | — | 23.2 ms | 真机跑 `tools/bench_glyphs.py` |
| 页面进出 2 轮后内部堆 | — | 82.9 → 82.8 KB（无泄漏） | `tools/page_tour.py --rounds 2` |
| app bin | 0x3c8ea0 | 0x3c9030（+0x190，余量 2%） | 构建输出 |

复现命令（设备在线时）：

```bash
python tools/bench_font_ram.py --host <ip>
python tools/bench_glyphs.py   --host <ip> --page home --repeats 6
python tools/page_tour.py      --host <ip> --rounds 2
python tools/monitor_capture.py --port COM34 --seconds 20 --out build/boot.log
```

## 2. 本轮落地的改动（逐条含根因）

1. **字库改由 assets 分区 mmap 提供（−419 ms，−1.25 MB PSRAM）**
   - 根因：`ft_publish_to_ram()` 每次开机把 `fonts/ui_cjk.ttf` 从 SD 读进 PSRAM（429 ms）。
   - 做法：构建期 staging 进 assets（不重复入库）→ `ui_assets_blob()` 返回 mmap 指针 →
     `ui_fonts_set_builtin_blob()` 登记进 `/ramfont`，FreeType 直接读 flash 映射。
   - 兼容：用户换的字体仍优先（大小不同即视为替换）；OTA 不更新 assets，缺文件时自动回落。
2. **掉电恢复扫描用 `d_type` 过滤（−135 ms）**
   - 根因：`storage_recover_tree()` 给每个普通文件一次 PSRAM 分配 + 一次 FAT `stat()`，
     而它只需要子目录与 `.new/.bak`。
3. **交棒等待不再被异步日志推迟（−195 ~ −700 ms）**
   - 根因：`wait_for_boot_log()` 每次轮询重读最新日志行，WiFi/天气的异步日志会重新计时 300 ms。
4. **`tools/flash.ps1` 改用 `build/flash_args`（P0 修复）**
   - 根因：脚本硬编码 `0x10000`（单 factory 分区时代的偏移）与旧 assets 产物目录，
     在当前两槽分区上会把 app 写进 otadata/phy_init，**刷完起不来**。
5. **UI / HTTP 小改**：`idle_face` 的 `lv_obj_align` 位置脏检查（30 Hz 路径）；
   `http_reply_json()` ≤512 B 走栈；`voice_service` 请求体日志降 DEBUG、
   固定响应体不再建 cJSON；`storage_free_bytes()` 30 s TTL（避免 `f_getfree()` 在
   LVGL 锁内跑）。

## 3. 下一轮待办（三个并行审查的结论，按 收益/风险 排序）

> 这些都没在本轮落地（要么需要网络/视觉验证，要么改动面更大）。file:line 是 2.2.2 的位置。

### 3.1 开机 / I/O

| # | 位置 | 问题 | 预期 | 风险 |
|---|---|---|---|---|
| 1 | `todo_manager.c:946-958` | `todos.json` 在无 SD 时被读两次、解析 2~3 次（"two copies … internal 4 / card 4" 就是同一个文件） | 单副本时 1 读 1 解析 | LOW |
| 2 | `storage_manager.c:855-862` | `recover` 仍有 85 ms：LittleFS 那棵树也扫了一遍（可以只对 SD 树做，片内是原子 rename） | −30~50 ms | LOW |
| 3 | `app_main.c` 模块表 | `voice_service_init()` 585 ms 全在开机关键路径（AFE/WakeNet 模型加载），可挪到 home 显示后的后台任务 | −400~580 ms | MEDIUM（内部 RAM 峰值 / 唤醒可用时刻后移） |
| 4 | `word_service.c:1670-1705` | `GET /words/today` 每次重建队列并 `s_queue_pos = 0`（会重置用户进度） | 每次请求省 2500 次遍历 | MEDIUM（跨午夜的队列语义） |

### 3.2 AI / HTTP 热路径（需联网 + 逐字节对比才能验）

| # | 位置 | 问题 | 预期 |
|---|---|---|---|
| 1 | `ai_service.c:442-476` | 每个流式 delta 都跑一次 `cJSON_Parse`（~10 次堆操作 + 两遍扫描） | 每个回答省 10~20 ms CPU |
| 2 | `ai_service_http.c:102-123` | 每条 SSE 记录都建 cJSON 树再打印（每 delta 6 次堆操作，让内部堆产生变长碎片） | 6 → 0 次堆操作 |
| 3 | `sync_server.c:399-405` | 168 KB 首页每次整份重发（`no-cache` 但无 ETag），httpd 单任务被占住 ~0.7 s | 用 `esp_app_get_elf_sha256_str()` 做 ETag → 304 |
| 4 | `sync_server.c:455-503` | `device/status` 用 cJSON 建 15~18 个节点（固定形状，`snprintf` 就够） | 每次轮询省 ~40 次堆操作 |

### 3.3 UI

| # | 位置 | 问题 | 预期 |
|---|---|---|---|
| 1 | `page_calendar.c:409-451` | `render_grid()` 每次渲染无条件写 31 个日号 + ~280 个样式属性（实际只变 4~6 个） | 每次点日期 1.5~3 ms → ~0.1 ms |
| 2 | `page_todo.c:730-752` | 每个 `LV_EVENT_SCROLL` 都 `vsnprintf` 一条只随清单长度变的页脚 | 每次滚动省 15~25 µs |
| 3 | `page_word.c:459-526` | 每张卡片无条件重排 3 个标签（2 个几乎不变） | 每张卡省 0.1~0.3 ms |
| 4 | `page_ai_chat.c:450` | 每个流式块都重排状态行 | 每个回答少 20~30 次重排 |

### 3.4 已知但未修的隐患（不是本轮回退）

- **WiFi 连上后 `internal largest` 只有 16 KB**（`int-low` 23 KB），而 `AGENT.md §9.0.3`
  记载 WiFi PHY 重新使能需要 ~30 KB 连续块 —— 掉线重连在高负载下仍有失败风险。
  根因是 lwIP/mDNS 连接后拿走约 46 KB 连续块；要修得从「连接后连续块预算」入手
  （如把 mDNS 任务/缓冲显式放 PSRAM，或推迟 mDNS 到联网稳定之后）。
- **单字光栅 614 µs**（目标曾写 0.2 ms）：flash 映射与 PSRAM 副本同速，说明瓶颈不在
  数据来源，而在 FreeType 的随机读 + 光栅本身。要再降只能换更小的字库或预烘字形。
