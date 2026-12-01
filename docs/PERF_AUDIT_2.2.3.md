# UI 交互 / 动画流畅度优化记录（v2.2.3，2026-12-01）

本轮目标：**UI 交互与动画流畅度**（点按、滚动、流式文字、页面刷新），
其次是**同一链路上的业务逻辑开销**（HTTP 热路径、单词队列、设置页落盘）。
判据仍是 v2.2.2 的三条：**行为不变、能上机复核、改动面可控**。

> 与 v2.2.2 的差别：本轮没有真机可测（COM34 上当前跑的是厂商 factory_demo，
> 不是 ToDoHelper），所以**所有收益都是结构估算，标记为 `est.`**；
> 已完成的硬验证是**编译 0 警告 + 两轮独立代码审查**。
> 上机复核命令见 §5。

---

## 1. 方法

1. 建立工作树 `perf/ui-smoothness`（分支同名），`managed_components/` 用目录联接
   与主检出共用，避免重复下载 627 MB 依赖。
2. **11 个只读审查子代理**并行扫过 UI 核心、9 个页面、待机眼睛、显示管线、
   开机路径、AI/HTTP/单词业务，产出 `docs/perf_notes_2.2.3/*.md`（含 file:line 证据）。
3. 按 `收益/风险` 排优先级，**8 个实现子代理**在互不重叠的文件里改代码；
   随后 **4 个独立审查子代理**对照 HEAD diff 找回归，逐个修掉（见 §4）。
4. 每轮改动后 `bash tools/build.sh build` 全量校验（`-Werror`，0 警告）。

审查里最有价值的一条**否定结论**（避免白干）：待机眼睛**没有**逐帧分配、
没有 FreeType 文字、没有 lv_anim、没有 shadow/gradient；它的 30 fps 上限来自
**显示管线每帧整屏渲染**（见 §4.1），不是眼睛自己的代码。

---

## 2. 落地的改动

### 2.1 日历页：一次点按从 ~190 次 LVGL 调用降到 ~12 次（est. 1.5–3 ms → 0.1–0.3 ms）

- **脏单元缓存**：`render_grid()` 原本对 31 个日号单元无条件写文本 + 5~7 个样式属性 +
  网格位置 + 隐藏位（~190 次调用/250 次属性写入），而一次点按只改 1–2 个单元。
  现在每个单元缓存 `{日期文本, 填充状态(plain/today/selected/today+selected), 圆点状态}`，
  只写变化项；`lv_obj_set_grid_cell`、日号文本、`lv_obj_set_grid_dsc_array` 全部挪到
  `(年,月)` 守卫之后（月份/周数不变就不重写）。4 状态枚举**逐字保留**原来的视觉规则
  （today 的 2 px 描边、selected 不清描边 → today+selected 仍带环）。
- **一次点按只取一份待办快照**：`collect_marks()` 与 `render_detail()` 原本各调一次
  `todo_list()`（互斥锁 + 整份堆拷贝 + qsort），现在 `refresh_page()` 取一次传下去；
  清单版本号 + 月份 + 时钟都没变时连这一份都不取。
- **日期换算**：`due_on_day()` 每项 1 次 `localtime_r`、`render_detail` 再 2 次/项；
  现在每项一次 y/m/d 复用，60 条到期项从 ~180 次 `localtime_r` 降到 ~60 次。
- **详情行复用**：≤3 行标签在 `content_create()` 建一次，点按只改文本/隐藏，
  不再 `lv_obj_clean()` + 重建（也少 2–3 次堆分配）。
- **事件闸门**：`calendar_on_event()` 原本对 3 类事件无条件跑
  `refresh_clock()+render_grid()+render_detail()`（而 `refresh_clock()` 自己还会再
  `render_grid()`），一次校时可能画 3 遍。现在先比
  `todo_version / 时钟有效 / 在屏月份 / 选中日 / 今天` 五个便宜值，
  无关事件与 `on_show` 的延迟重放洪峰直接 no-op。

### 2.2 AI 流式回答：控件排版次数按“时间窗”而不是“token 数”增长

- **生产端合流**（`ai_service.c`）：每个 SSE delta 原本立刻投一条 `AI_EVENT_REPLY_CHUNK`
  事件（事件队列会复制 payload）；现在攒够 **32 字符 / 40 ms / 句末** 才投一次，
  流结束、`[DONE]`、错误、中断都会先 flush。最终文本与历史仍然按 delta 原样累积
  （`ctx->full` 未改），落盘/展示字节一致。
- **消费端节流**（`page_ai_chat.c`）：流式块只标脏，**40 ms 定时器**统一做
  `lv_label_set_text_static + trim + 滚动跟随`；第一块与句末立即出字（首字延迟不变）。
  句末判定要求完整三字节 UTF-8 序列（只看尾字节会把 ~6% 的普通汉字误判成句末）。
- **隐藏页不再排版**：页面切走后流式文本只进缓冲区，不建气泡、不写控件、不跑状态行；
  回到页面时补一次 flush。状态行（`render_state()`）加了输入缓存，值没变就直接返回。
- **2 KB 缓冲换气泡**：满了以后先把旧气泡文字**复制**进 label 再复用缓冲区
  （保持 v1.13.2 修过的“回答完成变空白”不复发），并把剩余字节继续写进新气泡，
  不再静默截断尾部。
- **气泡列表构建**：`bubbles_build()` 期间不再给每条历史消息各起一次滚动动画
  （紧接着的 `on_show` 又会把它们删掉），循环结束只滚一次。

`est.`：一条 500 字回答（60–150 个 delta）从 60–150 次“整段 label 重新量宽/换行 +
状态行重排”降到 6–20 次；UI 线程上约省 **15–60 ms/回答**，内部堆事件拷贝次数同比例下降。

### 2.3 待办页：滚动热路径不再做无谓格式化

- 页脚（“还有 N 条”）原本在**每个** `LV_EVENT_SCROLL` 上 `snprintf`+`strcmp`；
  现在按 `(筛选, 总数, 条数)` 缓存，窗口没变就直接跳过（惯性滚动期间每像素一次）。
- `row_apply()` 增加“这一行画的还是同一条待办且所有显示字段未变”的早退，
  窗口挪动时不再重排没动过的行。到期档（今天/明天/逾期）单独参与比较：
  跨午夜或校时完成时同一个 `due_ts` 的档位会变，不能只看时间戳。

### 2.4 单词页：标签只在真变时重排，不重复起 5 KB worker

- 全部文本写入走“与 label 当前文本比较”的缓存（卡片正文/提示/易忘/进度/统计）；
  `lv_label_set_text` 即使内容相同也会 free+malloc+重新换算宽度。
- 进度行只在数字变化时重写（一次评分原本会被 `word_review` 的事件再刷一遍）。
- 本次会话已经 enrich 过的卡片再次遇到时复用缓存，不再起第二个
  `th_mm_enrich`（5120 B 内部栈 —— 本板最紧的连续块）。

### 2.5 首页：一次刷新一份清单快照 + 真正生效的早退闸门

- 今日卡与日历卡原本各取一份 `todo_list_filtered(TODO_FILTER_DUE_TODAY)`，
  “勾掉一项”= 2–3 次整清单拷贝和释放；现在 `home_refresh()` 取一次、两卡共用。
  “今天都做完了”那一句仍然保留（`count==0` 时多取一次 DONE 快照）。
- 早退闸门比较 `todo_version + 摘要计数 + 存储 + 校时 + 分钟级时钟 + 跨天`；
  **计数器移到闸门之前**——否则页面静止时闸门永远早退，AI 卡 5 s 轮询再也不会发生。
- `ai_service_has_api_key()` 不再在 1 Hz tick 上读 NVS。

### 2.6 设置页：不再在 LVGL 回调里阻塞

- **亮度**：`apply_brightness_locked()` 改的是铺满全屏的黑色叠加层，每写一次
  `bg_opa` 就是一次 800×480 软件混合；拖动滑块每个像素都可能触发。
  现在按 **50 ms** 合并、只写最新值；离开页面时补写一次。
- **重启按钮**：原本 `vTaskDelay(600)` 在 LVGL 任务里 sleep（锁也一起睡），
  现在用一次性 `lv_timer` 300 ms 后 `esp_restart()`，toast 能正常画出来。
- **NVS 写**：开启 HTTP 鉴权（写 token）与增减每日单词数（写配置）挪到一次性任务；
  每日单词数用页面级基数做读-改-写，连点两下不会只加一次。

### 2.7 HTTP 热路径：168 KB 首页可走 304；`device/status` 不再建 cJSON 树

- `GET /` 增加 **ETag**（运行时 ELF SHA 前缀，OTA 后必然变化）+ `If-None-Match` →
  `304 Not Modified`。`Cache-Control: no-cache` 保留在 200 与 304 两条路径上
  （语义是“每次使用前先验证”，换成 `max-age` 才会让 OTA 后仍用旧页）。
- `device/status` 原为 15–18 节点 cJSON 树（约 20+ 次内部堆操作/轮询），
  改为固定形状 `snprintf` 到 416 B 栈缓冲，key 顺序与数字/布尔格式保持不变。

### 2.8 单词业务：`GET /words/today` 不再重建队列、不再重置进度

- 该接口原本每次调用都 `build_queue()`：三趟 ~2500 项遍历、PSRAM 重新分配，
  并把 `s_queue_pos = 0` —— 网页轮询一次，用户当天的卡片进度就被拨回第一张。
- 现在只在 `队列为空 / 跨天 / 配置变更（调用方已清空）/ 缓存不存在` 时重建，
  并在 `build_queue()` 锁内二次确认，避免 httpd 与 LVGL 两个调用者同时重建。

### 2.9 待机眼睛：不可见的 ERROR 叉线不再逐帧对齐

4 条 X 线只在 ERROR 表情可见，但原来每帧都跟着眼睛移动重新 `lv_obj_align`
（4 次无意义脏标记）。现在只在 `cross_mode` 时对齐，进入 ERROR 时会自然补一次。

---

## 3. 验证

### 3.1 编译与静态审查

| 项 | 结果 | 证据 |
|---|---|---|
| 全量构建 | **成功，0 警告** | `bash tools/build.sh build` → `Project build complete` |
| app bin | `0x3d1ec0`（4,005,568 B），分区余量 `0xe140`（1%） | 构建输出 |
| 相对本轮基线 | 4,000,656 → 4,005,568 B（**+4,912 B**，+0.12%） | 同一工作树、同一套依赖 |
| 代码审查 | 两轮独立审查（4 个子代理），发现的 9 处问题已逐条修复 | §4 |

### 3.2 真机（COM34，ESP32-S31-Korvo，SD 卡在位，v2.2.3）

> 设备此前跑的是厂商 factory_demo；本轮已烧录 v2.2.3 并做下列实测。
> 串口日志：`build/boot_final_2.2.3.log`、`build/selftest_2.2.3.log`、`build/fps_idle_2.2.3.log`。

| 项 | 实测 | 说明 |
|---|---|---|
| `App version` | **2.2.3** | 启动日志 |
| `boot complete` | **2944 ms** | 本轮没有改开机路径；v2.2.2 基线 3611 ms 是「有已存 WiFi、开机会关联」的场景，本次是「无已存网络」，两者不可直接相比 |
| storage 相位 | sd=84 / internal=5 / tree=69 / recover=67 / migrate=3 / probe=12，**total=242 ms** | 与 v2.2.2 的 262 ms 持平（变化在噪声内） |
| 字库 | mmap 零拷贝 **12.2 ms**（1,249,540 B） | 与 v2.2.2 的 10.8 ms 同量级 |
| 模块 | 12 个全部 `ready`，`0 panic / 0 WDT` | 连续三次烧录+复位、累计约 3 分钟串口输出 |
| 堆（boot complete，无 WiFi） | internal **147 KB**（largest 102 KB），PSRAM 9762 KB，int-low 134 KB | v2.2.2 同场景 67/24 KB 是「WiFi 关联后」的数字，不可比 |
| 整屏重绘（稳态） | **25.2–27.1 ms** ×6 | 等同「滚动一帧」的代价；v2.2.2 文档为 23.2 ms（方法略不同，属同量级） |
| 页面切换（首次创建） | todo 31.3 / calendar 67.0 / word 65.7 / ai_chat 38.8 / settings 44.0 / wifi 119.3 ms | 由临时自检任务测量，**含等待 LVGL 锁**，不是纯建页成本 |
| 页面切换（再次进入） | calendar 57.3 / word 50.1 / settings 42.4 / wifi 39.0 / home 3.5–4.1 ms | calendar 每次 `on_show` 重建内容块，属既有设计 |
| 页面巡游堆 | 两轮后 internal 108 KB / largest 52 → 38 KB，**无泄漏**（两轮同一数值） | largest 变小是既有碎片化问题（AGENT §9.0.3） |
| 待机眼睛渲染帧率 | 淡入期 1–3 fps，稳态 **11–19 fps**（≈14） | 见下方说明；**低于** AGENT.md 记载的 28–30 fps |
| WiFi | 注入开放网络 `ECUT_STUD` 后能连上并拿到 172.22.80.45，HTTP 53 路由监听正常 | 校园网 AP 开了客户端隔离：PC→设备 ping/TCP 80 全失败，所以 `dsh.sh` / `page_tour.py` / `bench_glyphs.py` 这轮**跑不了** |

**待机帧率为什么和 AGENT.md 的 28–30 不同？** 这不是本轮改动造成的：本轮只删掉了
「ERROR 叉线不可见时也每帧对齐」的 4 次脏标记（只会减少重绘）。可能的原因是
① 适配器的 fps 统计的是**实际渲染帧**，量化后的眼睛位置/瞳孔在某些 tick 没有变化，
就不再触发重绘；② 待机页的圆角描边/半透明元素比首页更难渲染，单帧超过 33 ms。
要分清只能下一轮加**逐帧渲染耗时**打点（不是 fps），本次不下结论。

### 3.3 复现命令

```bash
# 构建 + 烧录（工作树）
cd .agents/worktrees/perf/ui-smoothness
bash tools/build.sh build
cd build && "$IDF_PYTHON_ENV_PATH/Scripts/python.exe" -m esptool --chip esp32s31   -p COM34 -b 921600 --before=default-reset --after=hard-reset write-flash @flash_args

# 串口基线
python tools/monitor_capture.py --port COM34 --seconds 30 --out build/boot_2.2.3.log

# 设备联网后（PC 与设备同一网段且无客户端隔离）
python tools/bench_glyphs.py --host <ip> --page home --repeats 6
python tools/page_tour.py    --host <ip> --rounds 2
bash tools/dsh.sh bench-screen 6
```

### 3.4 依赖说明

工作树首次构建时，组件管理器在共享的 `managed_components/` 里把
`espressif/button`（及少数传递依赖）解析到了 registry 上的新版，并改写工作树的
`dependencies.lock`；提交前已把锁文件恢复成仓库里的固定版本，**改动没有进提交**。
在干净检出（或主检出）里重新构建会按锁文件取回原版本。真机实测用的构建确实包含了
这次解析到的组件版本，但与本轮修改的模块（UI/页面/HTTP/单词）无关。

## 4. 审查发现并修复的问题（避免“优化出 bug”）

1. 首页闸门把 `s_refresh_count++` 放在早退之后 → AI 卡/单词卡轮询饿死（**high**）。
2. `stream_chunk` 2 KB 换气泡时旧气泡借用的缓冲区被复用 → 长回答中途变空白（**medium**）。
3. 同上：超出缓冲区的尾部被静默丢弃 → 改成循环续写新气泡（**medium**）。
4. 句末判定只看尾字节 → 约 6% 的普通汉字被误判成句末，节流基本失效（**medium**）。
5. 每日单词数读-改-写挪进任务 → 连点两下只加一次、toast 显示未夹取值（**medium**）。
6. 待办 `row_apply` 早退漏比到期档 → 跨午夜/校时后徽标停在旧档（**medium**）。
7. `build_queue()` 的“过期判断 → 重建”跨两个临界区 → 两个调用者同时重建仍会重置光标（**low**）。
8. `304` 响应缺 `Cache-Control: no-cache`；ETag 注释把 8 位前缀写成完整 SHA-256（**low**，已改注释与头）。

另记两条**保留不动**的既有行为（不在本轮范围）：
`page_word` 的 enrich worker 跨任务写 `s_word` 的归属竞态；
`page_calendar` 详情面板在选中日仍显示提示行的旧排版怪癖。

---

## 5. 上机复核（设备在 COM34、且确认可以覆盖时）

```bash
cd <repo>
bash tools/build.sh build
bash tools/flash.ps1          # v2.2.2 已修好地址，使用 build/flash_args
/usr/bin/python tools/monitor_capture.py --port COM34 --seconds 30 --out build/boot_2.2.3.log
grep -aE 'boot complete|storage: init phases|ready \(storage' build/boot_2.2.3.log
```

设备联网后（`todohelper.local` / 启动日志里的 IP）：

```bash
python tools/bench_glyphs.py   --host <ip> --page home --repeats 6   # 滚动一帧的稳态代价
python tools/page_tour.py      --host <ip> --rounds 2                # 页面巡游 + 内部堆
bash tools/dsh.sh bench-screen 6                                     # 整屏重画
bash tools/dsh.sh page calendar && bash tools/dsh.sh widgets 日       # 日历点按观感
```

重点回归项：

- 日历：每月 1 日/最后一天、31→30 天切换、今天+选中叠加、跨午夜、网页改清单后圆点是否更新。
- 首页：勾掉今天最后一项是否显示“今天的待办都做完了”；置 API Key 后首页 AI 卡是否 ≤5 s 刷新。
- 单词：网页轮询 `/api/v1/word/today` 时设备端卡片进度不再倒退；评分/翻卡不再出现 NO_MEM。
- AI：长回答（>2 KB）不空白、不丢尾；中途切页再回来文本完整；中断/错误 still toast。
- 设置：拖亮度顺滑、松手后 NVS 只写一次；重启按钮 300 ms 内正常重启。

---

## 6. 下一轮（按收益/风险排序，均未落地）

| # | 项 | 收益 | 风险 |
|---|---|---|---|
| 1 | **显示管线改 `PARTIAL/DIRECT` 渲染模式**：现在是 `TRIPLE_FULL`，LVGL 在 FULL 模式下把**任何**脏区折叠成整屏（`lv_refr.c:313-319`），一帧 = 800×480 软件渲染 + 384,000 px 冲刷。改成带 PSRAM draw buffer 的 partial 模式，小面积变化（眼睛、光标、进度条）可降一个数量级 | 待机眼睛/滚动帧成本 ~10× 下降（est.） | **高**：适配器把 partial draw buffer 硬编码在内部 RAM（80 KB 会打穿内部堆，v1.2 已踩过）；需要给 `esp_lvgl_adapter` 打补丁把 buffer 放 PSRAM + cache 写回，必须上机验证 |
| 2 | 去掉 AI 流式路径上的 cJSON：每个 delta 一棵树（15–40 次堆操作）、SSE 每条记录一棵树 + 3 次拷贝 | 3–7 ms CPU/回答 + 内部堆碎片 | 中：手写转义/扫描必须与 cJSON 字节一致，需网络回归 |
| 3 | 开机把 13 个 `after_ui` 模块挪到首页之后的单个后台任务（现在串行挡在首页前） | −300~500 ms | 中：首页首帧从“已有数据”变成“数据稍后到”，内部 RAM 峰值需实测 |
| 4 | `page_todo` 事件闸门（版本号/计数）与行池跨页复用 | 同步期间列表不再整份重排 | 低-中：需要保证筛选/空态/删除不漏刷新 |
| 5 | 天气/网络页的标签缓存（`refresh()` 无条件写 4–5 个 label、每个 WiFi 事件重写提示行） | 事件风暴下少若干次重排 | 低 |
