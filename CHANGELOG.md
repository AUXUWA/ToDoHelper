# 变更历史（CHANGELOG）

版本号规则见 `AGENT.md §8.1`：**MAJOR** = 一轮需求全部完成或有破坏性变更（存储格式 / HTTP API /
NVS 键语义）；**MINOR** = 新增功能或页面；**PATCH** = 修 bug、调参、文档。
固件版本来自工程根目录 `version.txt`，并由 git tag `vX.Y.Z` 标记。

> **取号判据（`AGENT.md §8.1` 有完整版）**：先问「存储格式 / HTTP API / NVS 键语义变了吗」
> → 变了 = MAJOR；再问「有新的功能或页面吗」→ 有 = MINOR；都不是 = **PATCH**。
> 一次会话里发多个版本时**在同一个序列里往下加**（1.6.1 → 1.6.2 → 1.6.3），
> 不要每轮跳一个 MINOR —— 版本号是**对外契约**，不是进度计数器。
> （v1.7.0 / v1.8.0 两轮性能优化按判据其实都是 PATCH，这里记一笔以免下次再跳。）

---

## [2.7.1] — 2026-12-30

**修复与稳定性：重构 ESP32-S31 Wi-Fi 断线重连与链路自愈机制，彻底解决路由器/热点断开后无法自动恢复连接的问题。**
（PATCH：无破坏性存储/API 变更，聚焦断网重连可靠性、驱动自愈与公网中转快速恢复）

### Wi-Fi 断线重连与链路自愈（`components/wifi_manager/`）

- **两阶段永不放弃退避重连**：修复此前仅尝试 5 次 × 3 s 后永久放弃的缺陷；快速阶段（1 s → 2 s → 3 s → 5 s → 8 s）后保留 `WIFI_MGR_EVENT_FAILED` / `wifi_failed` 反馈，后台继续按 15 s → 30 s → 60 s（带随机抖动）持续重连，路由器或热点断网数分钟至数小时后恢复均可自动连回。
- **消除同步失败断链与扫描冲突**：统一由按需创建、空闲 15 s 自删的 `th_wifi_wrk` 工作线程（4 KB 内部栈）串行执行扫描、重连、驱动软复位与僵死恢复，避免在 `esp_timer` 回调中阻塞调用 Wi-Fi/LED API；`esp_wifi_connect()` 返回非 `ESP_OK` 时必定重调度重试；扫描与重连互斥协商并在 `SCAN_DONE` 后自动续接被推迟的重连。
- **定期 Wi-Fi 驱动软复位**：连续重连失败每满 6 次自动执行 `disconnect → stop → start → set_ps(WIFI_PS_NONE) → set_config → connect`，清除僵死的 PHY/信道/PMKSA 缓存状态。
- **全链路状态与看门狗**：新增 `IP_EVENT_STA_LOST_IP` 监听、20 s 连接/DHCP 超时看门狗（L2 已关联但未拿到 IP 时先自动重启 DHCP 客户端，仍失败则断开重连）及 30 s 周期巡检隐性掉线兜底；仅在拿到有效 IPv4（`GOT_IP`）后才将状态置为 `WIFI_MGR_CONNECTED / online`。
- **驱动参数与可观测性**：启用 `WIFI_ALL_CHANNEL_SCAN`、`WIFI_CONNECT_AP_BY_SIGNAL` 与 `failure_retry_cnt = 3`；在 `sdkconfig.defaults` 关闭 `CONFIG_ESP_WIFI_STA_DISCONNECTED_PM_ENABLE=n` 防止断线期反复启停 PHY；断线日志输出可读原因名；新增 `wifi_manager_reconnect()` 及 `POST /api/v1/wifi/reconnect`。

### 联动体验增强

- **公网中转快速恢复（`components/cloud_relay/`）**：初始化时同步已有 `sys_status.online` 状态，并在 Wi-Fi 重新上线时立即唤醒退避睡眠，缩短断网恢复耗时。
- **Wi-Fi 设置页一键重连（`components/ui_pages/src/page_wifi.c`）**：断线或重连失败时左侧底部按钮切换为可点击的「立即重连」，后台异步发起重连且无需重新输入密码。

---

## [2.7.0] — 2026-12-29

**功能与质量：三端（ESP32 固件 / Flutter 手机 App / 内嵌网页上位机）全维度审计整改，补齐协议与功能对齐、消除跨端性能瓶颈并加固鉴权安全。**
（MINOR：三端新增多项用户功能——网页端多轮流式 AI 对话台/天气卡/待机眼睛配置/公网中继/Wi-Fi 扫描配网/课表周网格，App 端待办编辑/课表增删改/AI 流式对话与配置/待机眼睛与公网中继配置，ESP 端状态栏点击直达/状态栏遥测与秒针开关/语音新增待办/词书选择浮层等）

### 跨端协议对齐与安全加固

- **Flutter App 协议与实时推送修复**：修正 `POST /api/v1/ai/chat` 请求体字段为 `text`、`POST /api/v1/voice/speak` 参数为 `text_lang` / `split_method`；SSE 事件监听全面对齐固件 `sys_notify()` 事件名（`todo_*` / `focus_*` / `schedule_changed` / `word_*` / `weather_changed` / `site_changed` / `control_changed`），并接入 `/api/v1/todos/ack` 防抖回执；固件侧补齐 `site_changed` 与 `control_changed` 广播。
- **全量 API 鉴权与密钥脱敏**：开启 Auth Token 后除公开白名单（静态页、`/api/v1/device/info`、`/api/v1/device/status`）外所有 `/api/v1/*` 读写路由强制校验；移除设置页串口明文打印 Token 的日志；TTS `extra` 参数改用 `cJSON` 构造防注入。
- **显性缺陷修复**：修复设置页 `ai_prompt_summary()` 中文 UTF-8 截断乱码并给重启设备加二次确认；将软件调光遮罩迁至 `lv_layer_sys()` 彻底解决夜间低亮度下 Toast/弹窗/软键盘满亮穿透；修复网页端刷新按钮误调 `loadMaimemo()`、批量确认文案抖动、OTA 进度条及内联语音网关配置超时。

### ESP32 固件性能、交互与功能升级

- **渲染与内存优化**：状态栏默认隐藏系统遥测与秒针（新增 NVS 开关 `show_telemetry` / `clock_seconds`），消除 `TRIPLE_FULL` 下 1 Hz 静止整屏重绘；按键调亮度与专注预设落盘脱离 LVGL 同步写 NVS；词书上传与记忆导入改异步 `httpd_req_async_handler_begin()` + 墙钟超时；待办导入改 PSRAM 缓冲放宽至 128 KB；`th_ai` / `th_ai_http` 改 45 s 空闲自删释放 16 KB 内部 RAM；`cloud_relay` TLS 栈提至 8 KB、空配置自动退出并透传 `Content-Encoding`；`/api/v1/device/status` 新增 `internal_free_heap` 与 `internal_largest_block`。
- **触控体验增强**：首页扩大待办复选框热区并为时钟卡增加番茄专注提示；待办页切 `LV_EVENT_SHORT_CLICKED` 防滑屏误触并新增「语音新增」入口；AI 对话页修复用户气泡右对齐并支持音频就绪自动续接录音/朗读；单词页改词书选择浮层并新增「上一词」回看；状态栏胶囊支持点击直达对应页面；设置页新增夜间护眼起止时段调整与公网中继状态展示。

### Flutter 手机 App 性能与功能对齐（`mobile_app/`）

- **性能与功耗优化**：番茄倒计时拆分独立 `ValueNotifier` 终结 1 Hz 全局 5 Tab 重建风暴；`IdleEyes` / `PulsingDot` 改 `CustomPainter(repaint:)` + `RepaintBoundary` 避免穿透液态玻璃；`DeviceClient` 复用长连接 `HttpClient` 并为 SSE 增加 35 s 看门狗；`HomeShell` 接入 `WidgetsBindingObserver` 切后台暂停 SSE/轮询；`SiteCard` 改单 `CustomPaint` 支持 26 周/52 周切换。
- **功能补齐**：待办支持搜索、今日到期筛选、完整新建/编辑弹窗（备注/精确时间/重复周期）；课表支持手动增删改课程与学期参数管理；设备档案支持编辑；AI 聊天改固定底栏、接入流式接口与停止生成及代码块排版；词库支持左右滑评分、进度条与完成态、删书、加生词、复习历史及断网恢复自动同步；设备页新增待机小眼睛 7 项配置、AI/语音配置、公网中继与 Auth Token 管理。

### 内嵌网页上位机升级（`components/sync_server/web/index.html`）

- 热力图点选改为增量切换 `.sel` 零重建 DOM，遥测优先展示真实内部堆与最大连续块，清理过期旧文案；
- 新增 AI 多轮流式对话台、天气 Bento 卡片、待机小眼睛与夜间护眼高级配置、公网中继配置、Wi-Fi 扫描配网、待办今日到期筛选与课表周网格预览。

---

## [2.6.0] — 2026-12-15

**功能：手机端全面重构为 Flutter + `prism_ui` 真实 GPU 光学液态玻璃架构，清理旧 React/Capacitor 框架，并同步固件版本至 `2.6.0`。**
（MINOR：手机端底层渲染引擎与全量交互重构，新增真实 GLSL 光学斜边折射/色散、帧率护栏、非对称 Bento 布局与动态微交互）

### 手机 App 光学液态玻璃全面重构（`mobile_app/`）

- **底层引擎切换（Flutter 3.50+ / Impeller + `prism_ui`）**：
  - 彻底移除旧版 React + Vite + Capacitor 框架，基于 `prism_ui`（`concord-net/FlClash` 与 `Nyzeep/Orchestella-Studio` 同款光学液态玻璃 GLSL 着色器）重构全量 5 大页面（遥控 / 日程课表 / 词库 / AI 语音 / 设备）；
  - 单 Pass 共享背板图集（`LiquidGlassHost`）、底部悬浮胶囊导航栏（`NavigationDock` 凸透镜弹起与果冻弹簧形变）、顶栏水滴融合按钮组（`GooSurface` + `TonalButtonGroup`）、滑动分段控制器与堆叠缩放底部抽屉（`showSheet`）；
  - 集成 `OpticalGlassFrameGate` 帧率护栏，实时监测帧耗时并在持续掉帧时自动由「极光折射 (Ultra)」降档至「标准折射 (Standard)」。
- **界面排版、动态微交互与玻璃质感打磨**：
  - 精简全部冗余解释文案，采用非对称双栏 Bento 卡片、等宽数字（`tabularFigures`）、环境径向微光与 Inset-Grouped 分组面板；
  - 新增 `ElasticPress` 弹性按压 + 触觉反馈（`HapticFeedback`）、`PulsingDot` 实时状态脉动、`LiquidBrightnessBar` Control Center 液态亮度条、`PomodoroRing` 丝滑过渡圆环与高光弧端、`GlassPreviewStrip` 可拖拽实时折射透镜预览；
  - 日程页支持周/月折叠日历与底部弹窗导入 WakeUp / `.ics` / JSON 课表；词库闪卡支持流畅揭晓动效与离线缓存回传；遥控页新增 Apple Weather 风格温度区间预报条与程序化矢量待机小眼睛（`IdleEyes`）。
- **开源合规**：保留独立移动端 GPL-3.0 声明文件 `mobile_app/NOTICE-prism-ui.md`，与 ESP32 固件侧代码严格隔离。

---

## [2.5.0] — 2026-12-14

**功能：日历双页课程表（兼容 WakeUp `.wakeup_schedule` / `.ics` / JSON）、手机端液态玻璃 + Material 3 Expressive 重构、Wi-Fi OTA 缓冲防碎片化加固。**
（MINOR：新增 L3 `schedule_service` 组件与 `/api/v1/schedule` API、`page_calendar` 左右滑双页课表、设备设置周末显示开关、AI `query_schedule` 工具与手机端液态玻璃主题引擎）

### 课程表全链路联动（ESP32 / 网页上位机 / 手机 App）

- **L3 数据服务 `components/schedule_service/`**：
  - 数据结构体驻留 PSRAM（`EXT_RAM_BSS_ATTR`，最多 14 节作息 / 96 条课程，0 常驻后台任务、内部 DIRAM 静态仅占 9 B），持久化于片内 LittleFS Pinned 缓存 `schedule.json`；
  - 自动按开学日期计算当前周与单双周过滤，提供 `GET / PUT / DELETE /api/v1/schedule`、`SCHEDULE_EVENT_CHANGED` 与 `schedule_changed` SSE 广播，并暴露 `schedule_get_show_weekend()` / `schedule_set_show_weekend()` 接口。
- **ESP32 端 UI 与 AI 联动**：
  - `page_calendar.c` 重构为 `lv_tileview` 左右滑双页（`[月历 | 课表]`），课表页支持 **`[周览 | 今日]` 双视图**、`< 第 X 周 >` 步进、单控件自定义绘制周网格、当前/下节课高亮与点击详情弹窗（全量使用 `LV_EVENT_SHORT_CLICKED` 防滑屏误触）；
  - `page_settings.c` 在「显示与待机」新增 **课表周末：显示 (7天) / 隐藏 (5天)** 异步持久化开关；
  - `page_home.c` 日历卡联动显示今日上课中/下一节课程；`ai_tools.c` 注入今日课表上下文并新增 `query_schedule` Function Calling 工具。
- **WakeUp 兼容与双端导入**：
  - 内嵌网页上位机（`index.html`）与手机 App（`wakeupParser.ts` + `ScheduleSection.tsx`）同步支持 **WakeUp 5 行 `.wakeup_schedule`**（兼容 `#AARRGGBB` 8 位色值与 `00:00` 占位节次）、**WakeUp `.ics`（iCalendar）** 及原生 JSON 导入/导出/增删改。

### 手机 App 液态玻璃与 Material 3 Expressive 重构（`mobile_app/`）

- 借鉴 FlClash（`prism_ui`）与 RikkaHub 设计语言，新增动态主题引擎（`src/lib/theme.ts` + `src/styles/liquid-glass.css`）：
  - 动态极光环境光场 + 3 套玻璃材质（深色玻璃 / 浅色玻璃 / 纯黑 OLED）+ 6 套动态主题色 + 折射强度（标准/轻量）切换；
  - 悬浮液态玻璃胶囊 Dock、透光透镜滑块与弹性微交互，顶栏支持深/浅玻璃一键切换；
  - `AiVoiceView.tsx` 重构为 `[AI 对话 | 远程语音播报]` 双模式工作台，支持全屏 M3 对话流、代码块展示、一键复制与悬浮胶囊输入栏。

### OTA 稳定性修复

- `ota_service.c` 接收缓冲由强制 32 KB 内部 RAM 改为 **8 KB 内部 RAM → 4 KB 内部 RAM → 8 KB PSRAM** 分级降级分配，并补齐 `HTTPD_SOCK_ERR_TIMEOUT` 重试；`ota_service_http.c` 工作线程改为 15 s 空闲自删，彻底解决 Wi-Fi + 公网隧道运行期间内部堆碎片化导致的 OTA 失败。

---

## [2.4.0] — 2026-12-14

**功能：个人站点与 GitHub 热力图多端联动、待机小眼睛全面升级、内嵌网页上位机 V2 单屏高密度 Bento 重构。**
（MINOR：新增 L3 `site_service` 服务与 `/api/v1/site/*` 路由、新增 `UI_PAGE_SITE` 左右滑双页、新增待机皮肤/信息层/触控/原位语音交互配置）

### 个人站点 & GitHub 热力图联动（ESP32 / 网页上位机 / 手机 App）

- **L3 数据服务 `components/site_service/`**：
  - 支持配置站点基址（NVS `site_url`，默认留空未配置，通过 `PUT /api/v1/site/config` 设置）；
  - 串行拉取 `<site_url>/data/github-contributions.json` 与 `<site_url>/data/blog-feed.json`（404 自动回退解析 `/rss.xml`），自动统计全年提交、当前/最长连更、今日提交与活跃天数；
  - 复用固件内置 `espressif/esp_new_jpeg` 与 `espressif/libpng`，按文件头魔数自动解码 JPEG/PNG 头像并双线性缩放到 `60×60 RGB565` 存 PSRAM 与 `cache/site_avatar.rgb565` 离线缓存；
  - 按需创建 12 KB 内部栈一次性 worker 任务（完成后自删，闲时内部 RAM 常驻增量为 0），HTTP 缓冲与 JSON 树全走 PSRAM；新增 `/api/v1/site/summary`、`POST /api/v1/site/refresh`、`PUT /api/v1/site/config` 路由。
- **ESP32 端双页触控界面 `page_site.c` + 首页 4 卡联动**：
  - 首页 Row 2 调整为对称 4×152 px 功能卡（AI 助手 / 单词复习 / 日历日程 / 站点动态）+ 116 px 工具列（零外层滚动）；
  - `UI_PAGE_SITE` 基于 `lv_tileview` 拆分为左右滑双页，顶栏 `[热力图 | 博客]` 与手势双向同步：
    - **左页**：`60×60` 圆形真实头像（无头像降级首字母圆徽）+ 单对象自绘超大热力图（默认「近 6 月」26×7、`22×22 px` 大格，支持一键切「全年」52×7、`12×22 px`，含月份刻度与点选查日，`LV_EVENT_SHORT_CLICKED` 防滑页误触）；
    - **右页**：纵向滚动博客大卡列表（含栏目徽标、置顶标、日期与摘要预览，点击弹出全文详情遮罩，水平手势链回热力图）；
  - 同步接入 `debug_shell`、`sync_server` 远程切页与 AI `control_device` 页面切换。
- **配套手机 App `mobile_app/`**：
  - `device.ts` 新增 `SiteSummary` 类型及 `/api/v1/site/*` 客户端方法（兼容局域网与公网 WSS 中继）；
  - `RemoteView.tsx` 新增「站点动态」遥控切页与 `SiteCard.tsx` 交互卡片（可横向滚动 52×7 热力图、文章列表展开/外链打开与站点地址配置），并产出 Android APK。

### 待机程序化小眼睛（`idle_face`）全面升级

- 拆分为模块化实现（`idle_face_ambient.c` / `idle_face_touch.c` / `idle_face_voice.c` / `idle_face_priv.h`），全量预创建 LVGL 对象零运行期动态分配；
- 支持 4 种眼型风格（经典线框 / 胶囊眼 / 像素风 / 猫眼）、5 种配色方案（纯白 / 冰蓝 / 暖琥珀 / 薄荷绿 / 智能随动）、3 种信息层（纯净眼睛 / 时钟专注 / 极简仪表）、触控逗弄与唤醒互动、3 种活跃性格、原位语音浮层及待机隐藏时间开关；
- 全部配置同步接入 `page_settings.c` 与 `sync_server` 控制接口（`SYS_KEY_IDLE_*`）。

### 内嵌网页上位机 V2 单屏高密度 Bento 重构

- 桌面端改为 **左固定控制轨（352 px，跨两行）+ 右主舞台（上双栏待办/配置 + 下全宽 `#site-card`）**，消灭中/右列下方空洞，1080p 单屏免滚动呈现完整 52×7 热力图与博客列表；
- 遥控 9 页按钮改为对称 3×3 网格；`renderDevice()` 原 15 个折行状态方块重构为 6 条单行不折字紧凑遥测行；裁撤大量静态与 JS 动态教学说明文，`index.html.gz` 压缩体积降至 ~49.2 KB。

---

## [2.2.3] — 2026-12-01

**性能：UI 交互与动画流畅度专项（日历点按 ~190→~12 次 LVGL 调用；AI 流式排版按时间窗而不是逐 token；
首页一次刷新只取一份清单；HTTP 首页可 304）。**
（PATCH：没有新功能/新页面，没有路由、存储格式、NVS 语义变化；`/words/today` 的
「轮询会重置当天进度」是行为修复，不是契约变化）

> 已上真机（COM34，ESP32-S31-Korvo，SD 卡在位）：v2.2.3 烧录后 `boot complete`
> **2944 ms**、12 个模块全部 `ready`、0 panic/WDT；整屏重绘稳态 **25.2–27.1 ms**；
> 页面巡游两轮内部堆不增长（无泄漏）。逐条收益仍为**结构估算**（校园网开客户端隔离，
> `dsh.sh`/`page_tour.py` 这轮无法从 PC 连到设备）。完整记录与实测表见
> `docs/PERF_AUDIT_2.2.3.md`，审计原文在 `docs/perf_notes_2.2.3/`。

### 日历页：点按只写变化的单元（est. 1.5–3 ms → 0.1–0.3 ms）

- `render_grid()` 原本每次点按重写 31 个日号 + ~250 个样式属性 + 网格位置/隐藏位
  （~190 次 LVGL 调用）。新增每单元 `{日号, 填充状态, 圆点状态}` 脏缓存，
  几何与日号挪进 `(年,月)` 守卫；4 状态枚举逐字保留 today/selected 的描边叠加规则。
- 一次点按只取**一份**待办快照（原来 `collect_marks()` + `render_detail()` 各一份，
  各含互斥锁 + 整份堆拷贝 + qsort）；清单版本/月份/时钟都没变时连这一份都不取。
- `localtime_r` 从 3N 次/点按降到 ~N 次；详情行标签建一次、只改文本；
  `calendar_on_event()` 增加 5 个便宜值的事件闸门（原来一次校时可画 3 遍）。

### AI 流式回答：排版次数与 token 率解耦

- 生产端（`ai_service.c`）按 **32 字符 / 40 ms / 句末** 合并 `REPLY_CHUNK` 事件，
  结束/`[DONE]`/错误/中断前必 flush；`ctx->full` 与历史仍按 delta 累积，字节不变。
- 消费端（`page_ai_chat.c`）流式块只标脏，**40 ms 定时器**统一
  `set_text_static + trim + 滚动跟随`；首块与句末立即出字，首字延迟不变。
- 隐藏页不再建气泡/写控件/跑状态行；状态行加输入缓存；2 KB 换气泡时先复制旧文本
  （防 v1.13.2 的“回答完成变空白”复发），尾部不再截断；历史气泡构建只滚一次。
- `est.` 500 字回答（60–150 delta）从 60–150 次整段 label 重排降到 6–20 次，
  UI 线程省 **15–60 ms/回答**。

### 首页 / 待办 / 单词 / 设置

- 首页：今日卡与日历卡共用**一份** `TODO_FILTER_DUE_TODAY` 快照（原 2–3 份）；
  早退闸门比较 `todo_version + 摘要 + 存储 + 校时 + 分钟时钟 + 跨天`，
  计数器移到闸门之前（否则 AI 卡 5 s 轮询会被饿死）；API key 不再在 1 Hz tick 读 NVS。
- 待办：滚动页脚按 `(筛选, 总数, 条数)` 缓存，惯性滚动不再每像素 `snprintf`；
  `row_apply` 早退增加“到期档”比较（跨午夜/校时后徽标仍会更新）。
- 单词：所有文本写入走 label 当前文本比较（`lv_label_set_text` 相同内容也会
  free+malloc+重排）；进度行只在数字变化时重写；已 enrich 的卡片不再起第二个 5 KB worker。
- 设置：亮度叠加层改为 **50 ms 合并写**（原来滑块每个事件一次整屏混合）；
  重启按钮的 `vTaskDelay(600)` 换成一次性 lv_timer（LVGL 任务不再 sleep）；
  鉴权 token / 每日单词数的 NVS 写挪到一次性任务，单词数用页面级基数做读-改-写。

### HTTP / 单词业务

- `GET /` 增加 ETag（ELF SHA 前缀）+ `If-None-Match` → `304`，168 KB 正文不再每次重发；
  `Cache-Control: no-cache` 在 200/304 两条路径都保留。
- `device/status` 从 15–18 节点 cJSON 树改为 416 B 栈上 `snprintf`，key 顺序/格式不变。
- `GET /words/today` 不再每次重建队列（三趟 ~2500 项遍历 + PSRAM 重新分配），
  也不再 `s_queue_pos = 0`（网页轮询一次就把当天卡片进度拨回第一张）；
  `build_queue()` 锁内二次确认，避免两个调用者同时重建。

### 验证 / 体积

- `bash tools/build.sh build`：**0 警告**，`todohelper.bin` `0x3d1ec0`
  （相对本轮基线 +4,912 B，+0.12%），分区余量 1%。
- 两轮独立审查共发现 9 个问题（首页轮询饿死、长回答中途空白/丢尾、句末误判、
  单词数连点只加一次/与网页端不同步、待办到期档漏刷、队列双重建、304 缺
  Cache-Control 等），全部已修复，记录见 `docs/PERF_AUDIT_2.2.3.md §4`。
- 真机（COM34）：`App version 2.2.3`；`boot complete` **2944 ms**（本轮未改开机路径，
  且本次无已存 WiFi，不能与 v2.2.2 的 3611 ms 直接比较）；storage 242 ms；
  字库 mmap 12.2 ms；boot 后 internal 147 KB / largest 102 KB / int-low 134 KB；
  整屏重绘 25.2–27.1 ms；页面自检（todo/calendar/word/ai/settings/wifi）全部成功、
  两轮巡游堆不增长。待机眼睛实测渲染 **11–19 fps**（淡入期 1–3），低于 AGENT.md
  记载的 28–30 fps，原因待逐帧耗时打点确认（本轮未改动眼睛绘制路径）。

### 下一轮（未落地）

显示管线从 `TRIPLE_FULL` 改 partial/direct（现在 FULL 模式把任何脏区折叠成整屏，
`lv_refr.c:313-319`；需要给适配器打“draw buffer 放 PSRAM”的补丁，必须上机验证）；
去掉 AI 流式路径的 cJSON；开机把 `after_ui` 模块挪到首页之后（−300~500 ms）。

---

## [2.2.2] — 2026-10-26

**性能：开机 4.22 s → 3.61 s（−14.4%）；字库不再每次开机读一遍 SD 卡；顺带修掉烧录脚本写错地址的 P0。**
（PATCH：没有新功能/新页面，没有路由、存储格式、NVS 语义变化）

### 开机：字库改由 assets 分区零拷贝提供（−419 ms，−1.25 MB PSRAM）

- **证据**：每次开机都打一行 `font in RAM: 1249540 bytes, read in 429 ms` —— 1.25 MB 的
  TTF 从 SD 卡读进 PSRAM，占整个 `app_main` 的 17%。而这份文件跟固件是同一份，
  内容从没变过。
- **做法**：把 `components/ui_core/fonts/ui_cjk.ttf` 在**构建期**staging 进 assets 分区
  （`components/ui_assets/CMakeLists.txt`，仓库里不重复存一份 1.25 MB 的 TTF），
  新增 `ui_assets_blob()` 直接返回 mmap 后的 flash 指针；`main` 在 `ui_core_init()` 前
  调 `ui_fonts_set_builtin_blob()`，`ui_fonts` 把它登记进既有的 `/ramfont` VFS ——
  **不拷贝、不分配、不读卡**。
- **兼容**：卡片上用户自己换的字体仍然优先（大小与内置副本不同即视为「用户替换」）；
  OTA 只写 app 槽位、不会更新 assets，所以老分区上没有这份 TTF 时自动回落到原来的
  「SD → PSRAM」路径，功能不变。
- **实测**：429 ms → **10.8 ms**；`bench_font_ram.py` 的单字光栅成本仍是 **614 µs**
  （v1.12.0 引入字库进内存时的基线），即「从 flash 映射读」和「从 PSRAM 读」在这个
  访问模式下等价 —— 省掉的是拷贝，不是光栅速度。

### 开机：掉电恢复扫描不再逐项 `stat()`（−139 ms）

- **证据**：新增的相位计时把 storage 的 401 ms 拆开：
  `sd=84 internal=5 tree=65 recover=220 migrate=10 probe=12`。`recover` 只要「子目录」
  和 `.new/.bak`，却给每个普通文件都做了一次 PSRAM 分配 + 一次 FAT `stat()`
  （卡上 `ai/rec_*.pcm` 这类文件几十个）。
- **做法**：用 `readdir()` 的 `d_type`（FATFS 与 LittleFS 都填）先过滤，
  只保留目录与协议临时件；`DT_UNKNOWN` 仍保守递归。`recover` 220 → **85 ms**，
  storage 401 → **262 ms**。同一窗口里还把 migrate 的「目标已存在」判断提到 src 的
  `stat()` 之前（稳态少一次卡访问）。
- 相位计时保留为一行 INFO（`storage: init phases: ...`），下次再查开机账单不用重新插桩。

### 开机：交棒不再被无关的异步日志推迟（最坏 −700 ms，本次 −195 ms）

- **证据**：`wait_for_boot_log()` 每次轮询都重读「最新一行」，于是等待窗口里任何异步日志
  （WiFi `state -> disconnected`、天气刷新失败）都会重新计时；上限是 1000 ms，
  也就是**纯等**。两次实测同一份固件：带一条 WiFi 日志 3807 ms，不带 3530 ms。
- **做法**：进入等待时采样一次「当前最新一行」的时间戳，等它够 300 ms 即可
  （splash 每 250 ms 重绘一次，足够画出来）。异步日志不再影响交棒时刻。

### 修：`tools/flash.ps1` 烧的是 v1.10 时代的地址（P0，刷完起不来）

- 脚本里硬编码 `0x10000 build\todohelper.bin` 和 `build/mmap_build/ui/assets/assets.bin`
  —— 前者是**单 factory 分区时代**的 app 偏移，在现在两槽分区上落在 otadata/phy_init 区；
  后者是旧的产物目录。而且它只烧 4 个镜像（没有 model/assets 的新路径，也没有 otadata）。
  按它烧完，设备不可启动，且 assets/model 全是旧的。
- **做法**：改成读构建系统自己生成的 **`build/flash_args`**（偏移、文件清单、flash 参数
  都在里面），烧录前再校验清单里的镜像都存在、app 仍装得进 OTA 槽位。921600 + stub 的
  提速保留：6.1 MB 全量 **80.6 s**，`Hash of data verified`，重启后 `App version 2.2.2`。

### 其它（都已上机验证）

- `idle_face`：眼睛 / 瞳孔 / X 线的 `lv_obj_align()` 加位置脏检查。原来 30 Hz 每帧写
  24 个样式属性（align+x+y），每个属性都 invalidate 两次并把整棵控件树标成 layout 脏
  —— `lv_refr` 每帧因此重排全树；位置（整数像素）没变的帧现在一个字节都不写。
- `http_reply_json()`：≤512 B 的响应改走栈缓冲，不再为每个响应 malloc 一份正文再 free。
- `voice_service`：两处把整份 TTS 请求体（**含用户说的话**）打进串口的取证日志降为
  DEBUG（那个 bug 2.2.1 已修）；`/api/v1/voice/speak` 的固定响应体不再建 cJSON 树。
- `storage_free_bytes()`：空闲空间探测加 30 s TTL。`f_getfree()` 在脏挂载/无 FSInfo 时
  会退化成整张 FAT 遍历，而它被设置页的 5 s 定时器在 **LVGL 锁内**调用
  （AGENT.md 9.0.1.1 第 1 条）；pinned 分区那行每 5 秒重复的 INFO 降为 DEBUG。

### Verified（真机 COM34，2026-10-26，WiFi 已连 192.168.1.50）

| 项 | 2.2.1 | 2.2.2 |
|---|---|---|
| `boot complete`（串口时间戳） | 4218 ms | **3611 ms** |
| 字库就绪（读 TTF） | 429 ms（SD→PSRAM 1.25 MB） | **10.8 ms**（mmap，零拷贝） |
| storage init | 401 ms（recover 220 ms） | **262 ms**（recover 85 ms） |
| PSRAM 空闲（开机后） | 7106 KB | **8257 KB** |
| 单个新字光栅（`bench_font_ram.py`） | 614 µs | 614 µs（不变） |
| 整屏重绘（`bench_glyphs.py`，含 22 ms 刷屏） | — | 23.2 ms |
| 页面进出 2 轮后的内部堆 | — | 82.9 → 82.8 KB（无泄漏） |
| app bin | 0x3c8ea0 | 0x3c9030（分区余量 0x16fd0，2%） |

- `storage: init phases: sd=84 ms internal=5 ms tree=65 ms recover=85 ms migrate=8 ms probe=12 ms total=262 ms`
- `font: 1249540 bytes served from the memory-mapped assets partition (10805 us, zero copy)`
- 68 条路由在线（`/api/v1/device/status` 的 `routes`）；HTTP 全动词冒烟：
  `GET/POST/PUT/DELETE /api/v1/todos` 与 404/405 全部返回正确 JSON（**这直接验证了
  `http_reply_json()` 的栈缓冲改动**：404/405 走栈，列表/详情走堆，两条路径都对），
  `version` 已是 `2.2.2`；0 panic / 0 wdt。
- 内部 RAM（WiFi 已连、页面进出两轮后）`internal 74 KB / largest 16 KB / int-low 23 KB`。
  **`largest` 只有 16 KB 是既有问题**：WiFi 连上后 lwIP/mDNS 拿走约 46 KB 连续块，
  而 AGENT.md 9.0.3 说 WiFi PHY 重新使能要 ~30 KB —— 掉线重连在高负载下仍有风险，
  本轮没动它（属于「连接后的连续块预算」，不是这次优化的回退）。

## [2.2.1] — 2026-10-25

**新功能：上位机语音重构（子块化布局）+ 本地语音服务可关闭 + 语气/语言/断句。**
（MINOR；用户实拍反馈「UI 不利于看信息，彻底重构」+「要能关闭」）

### 上位机布局重构

- AI 面板拆成**四个可折叠子块**（新 `.sub` 样式：AI 设置 / 语音端点 /
  本地语音服务 / 文本转语音），默认只展开常用的两块；大段说明文字全部
  收进「展开才看」的折叠层（AI Key 说明、协议说明、部署说明、墨墨的
  令牌/校验/回传说明、连接设置的鉴权说明）；
- 顶栏背景改纯不透明 —— 之前 97% 半透明会让滚动内容**透出残影**（用户
  截图实锤）。

### 关闭本地语音服务

- 网关新增 `POST /stop`：让 api_v2 退出（`/control?command=exit`，实测
  只收 GET）+ 网关自停 —— **一发双杀**（真机实测两进程都退）；
- 上位机「关闭本地语音服务」按钮（两段式确认，不依赖原生对话框）：
  停电脑服务 + 清空设备端点，一步到位。

### 语气 / 语言 / 断句（文本转语音）

- 语气 = **选参考音频**（GPT-SoVITS 的情绪由参考音频决定）：refs/ 里 8 条
  情绪 preset（平稳/傲娇/生气/惊讶/得意/嘲讽/命令/吐槽）做成网关 tone 表；
- 语言（zh/ja/en/auto）与断句（cut0~cut5）直透 GPT-SoVITS 的
  `text_lang` / `text_split_method`；
- 透传链：上位机三 select → `voice/speak`（可选字段）→
  `voice_service_speak_async_ex(text, extra_json)`（新增，extra 字段并进
  TTS 请求体；text/sample_rate 后置防覆盖）→ 网关 `/tts`。

### Verified（真机 COM34 + 网关，2026-10-25）

- `/stop` 实测：一个请求两服务全退；修正后的 bat（纯 ASCII，中文注释在
  GBK cmd 下会撕碎行结构）一键重启双服务；
- 带参数合成：`tone=angry + text_lang=ja + split_method=cut3` → 200，
  8.6 s 合成 2.6 s 音频；设备 `voice/speak` 同参数 200 受理，串口
  I2S 切 playback、0 panic；上位机新元素 9 处在线。

### 修：文本转语音「输入与播放不一致」（2.2.0 发布当天真机抓到）

**症状**：上位机输入文本，设备播出的语气/内容与选择不符。
**取证**：设备端加日志 + 一个「echo 探针」（记录设备发往 TTS 端点的
body）——路由层 `extra_used=52`（构造正确），**发到网关的 body 却一个
extra 字段都没有**。
**根因**：路由把 extra 拼成了**裸 JSON 片段**（`"tone":…,…`，没有花括号），
`speak_ex` 里 `sys_json_parse` 解析它失败返回 NULL，合并**静默跳过**——
tone/text_lang/split_method 全丢，GPT-SoVITS 收到的是无参数请求。
**修法**：路由构造完整对象（包花括号）。**终验**：设备触发的合成在
网关存档（`gateway/last_tts.pcm`）→ ASR 回读 = 输入逐字一致。
→ 教训：**「字段拼好就完事」和「对端能解析」之间隔着一个格式契约**；
两边各打一行日志（路由打构造结果、发送端打 body）比对着源码猜快得多。
网关现在会把每次合成存到 `gateway/last_tts.pcm`，随时可 ASR 回读验证。




**新功能：本地语音服务接入（ASR/TTS 网关 + 上位机文本播放）。**（MINOR）

### 是什么

设备端 ASR/TTS 端点（`voice/config`）接上电脑上的**明日香 GPT-SoVITS v2Pro**：

- **电脑侧网关** `<voice_gateway>/gateway/voice_gateway.py`
  （用整合包自带 runtime 跑，零新环境）：`/asr`（funasr 中文 paraformer，整合包
  自带模型）+ `/tts`（转发本机 api_v2 :9880 明日香模型，32k→16k 重采样）+
  `/health`（带 CORS，供上位机浏览器直测）；`start_voice.bat` 一键起两个服务。
- **上位机**（AI 面板）新增「本地语音服务」卡片：状态灯（浏览器直测网关）、
  「一键填写并保存」端点、「复制启动命令」兜底；新增**「文本转语音」输入框**：
  输入一段话 → 设备用配置的 TTS 端点合成并从喇叭播放。
- **设备固件**：新增 `POST /api/v1/voice/speak {"text"}` —— 把既有的
  `voice_service_speak_async()`（AI 回复朗读路径）暴露成路由，受理即返回。
- **开机自启**：登录文件夹快捷方式 `ToDoHelperVoice.lnk`（最小化启动两个服务），
  删除即取消自启。

### Verified（真机 COM34，2026-10-25）

- 网关闭环：`/tts` 合成「你好，我是明日香…」→ 输出 4.5 s @16kHz 裸 PCM →
  喂回 `/asr` **逐字识别还原**（9.4 s GPU 合成）。
- 设备端 `voice/speak` 200 受理，串口见 I2S 切入 playback 模式，0 panic；
  固件 `App version 2.1.0`；上位机新卡片元素全部在线（grep 计数 11）。
- **调试中修掉的真 bug**：播放任务 5 s 拿不到 codec（"playback gave up
  waiting for the codec"）——根因是 `s_playing` 在**拿到锁之后**才置位，
  而唤醒监听看这个标志让路；标志晚到让监听在播放等锁期间继续批量霸锁。
  修法：`s_playing` 提到**拿锁之前**置位（监听 chunk 级让路在等待期就生效）。

### 剩余（需用户在场）

喊「你好小智」的真声确认；对设备说话走本地 ASR 的识别质量确认。

---

## [2.0.0] — 2026-10-24

**新功能：本地关键词唤醒（esp-sr WakeNet10，离线）。** 「你好小智」喊一嗓子
即唤醒进入 AI 对话。**分区表变更 → 与 v1.16.x 的 OTA 不兼容，本次必须 USB
擦烧**（按 `AGENT.md §8.1` 判据取 **MAJOR**）。方案依据见
`docs/LOCAL_VOICE_PLAN.md`。

### 为什么能做到本地（推翻一个旧结论）

AGENT.md 曾写「esp-sr 不可用（本地镜像没有）」——那是组件镜像的局限。
实测 esp-sr **2.6.0 官方支持 esp32s31**（预编译库齐全，官方基准：
WakeNet10 内部 RAM 16 KB / PSRAM 523 KB / 19.9% 单核），直接从组件
registry 拉取全家（esp-sr 2.6.0 + esp-dl 3.3.14 + dl_fft 0.8.0 +
esp_new_jpeg 1.0.2）。**诚实的边界**：本地能做的是唤醒（WakeNet）与
命令词（MultiNet，未启用）；自由语音转文本仍需云端 ASR——
xiaozhi-esp32 也是这个分工（本地只有唤醒+前端，ASR/LLM/TTS 全云端）。

### 实现

- **模型**：`wn10_nihaoxiaozhi`（你好小智，与 xiaozhi 同款）打包进新
  **model 分区**（partitions.csv：0xA10000 / 4 MB，从 assets 划出，
  assets 缩到 1.9 MB——里面只有 9 KB PNG）。构建时 esp-sr 按 Kconfig
  自动打包 `srmodels.bin`（实测 826 KB）并在烧录时写入。
- **`voice_wake.c`**（voice_service 内新模块）：AFE
  （AFE_TYPE_SR / LOW_COST，管线 `[input] → |VAD(WebRTC)| → |WakeNet|`，
  分配走 `MORE_PSRAM`）+ 单任务 feed/fetch 循环。采集与录音路径同格式
  （48 kHz 立体声 → 降混 + 1/3 抽取 → 16 kHz mono），批式工作：
  每批约 1 s，**批内每个 chunk 检查录音/播放标志**——按下录音或开始
  播放的瞬间监听立刻交出 codec（TTS 一句话都不用等）。
- **唤醒后联动**：`VOICE_EVENT_WAKE`（事件早预留了）→ voice_wake 亮屏 →
  AI 对话页（全局订阅，任何页面都接得住）→ 自动开始录音 → 说完 2.5 s
  静音自动截断（**录音新增静音截断**：只在听到过声音后计时，按钮路径
  同样受益）→ 识别 → DeepSeek → 回复。
- **配置**：唤醒模式沿用 AI 面板/上位机既有的 `wake_mode` 设置
  （none/button/keyword 三选，keyword 持久化到 NVS，开机自动恢复）。

### Verified（真机 COM34，2026-10-24）

- 烧录 `Hash of data verified.`（含 model 分区）；bootloader 正确识别
  `model 00a10000 00400000`；`device/info` 报 **2.0.0**。
- 开机自动进入 keyword 模式：`AFE_CONFIG: Set WakeNet Model:
  wn10_nihaoxiaozhi` → `AFE Pipeline: [input] -> |VAD(WebRTC)| ->
  |WakeNet(wn10_nihaoxiaozhi,)| -> [output]` → `AFE ready, feed chunk
  512 samples`；0 panic / 0 watchdog，静默监听稳定。
- **内存水位**（唤醒开启的常态）：after voice_service internal 131 KB
  (largest **48 KB**) / int-low 79 KB——最大连续块被 AFE 压到 48 KB，
  WiFi PHY 需要的 ~30 KB 仍满足，但这是**新常态**，后续功能要盯着。
- **调试中修掉的两个真 bug**：
  1. `esp_afe_handle_from_config(NULL)` —— 签名像可空其实不可空，
     真机 panic（Load access fault，config+0x60），addr2line 十分钟定位；
     修正为「先 `afe_config_init` 再取 handle」（xiaozhi 的顺序）；
  2. `voice_wake_start` 没触发 audio bring-up，监听永远等不到麦克风
     —— 补 `voice_service_ensure_audio_async()`（异步：调用方可能是
     httpd 任务，codec 的 I2C 初始化决不能内联跑）。
- **真唤醒（人对设备喊「你好小智」）待用户确认**——检测管线就绪已验证，
  命中后的亮屏/切页/自动录音链路在代码上与按钮路径共用。
- **固件体积**：3.95 MB / 槽位 3.97 MB，**只剩 3%** —— esp-sr 预编译库
  的链接体积所致。后续加 MultiNet 或新功能前必须先瘦身（assets 已无
  可让空间，得动 LVGL 字体或关 unused 组件）。



**修：右栏令牌向导被压成一字一行。** 用户实拍暴露（PATCH）。

### 症状与根因

三栏后右栏（配置列）约 500px 宽，但令牌向导里「路径一/路径二」用了
通用的 `grid2` **两列网格**，加上两条 CLI 命令 `white-space:nowrap`：

- `grid2` 的单列回退写在 `@media (max-width:600px)` 里，按**视口**宽
  判断——宽屏视口下右栏这个**窄容器**里的两列网格照样生效；
- grid/flex 子项默认 `min-width:auto` 不可收缩，长命令把网格列撑爆，
  中文说明被挤成一字一行竖排，页面还被撑出横向滚动条。

### 修法（三处，教训都是「容器窄 ≠ 视口窄」）

1. `#mm-token-guide .grid2` 强制单列（路径说明上下堆叠，容器内的布局
   由容器决定，不看视口）；
2. `#mm-token-guide code{white-space:normal;word-break:break-all}`，
   长命令在窄栏里换行显示（等宽、可复制不变）——并清掉命令块上的
   **内联** `white-space:nowrap`（内联样式优先级高于 id 规则，不清等于没修）；
3. 全局 `.grid2>*{min-width:0}`，grid/flex 子项放开收缩限制，
   防同类问题在别的卡片复发。

### Verified

烧录 `Hash of data verified.`，`device/info` 1.16.1；`GET /` 158,107 B：
两条 CSS 规则在线、命令块内联 nowrap 清零。

---

## [1.16.0] — 2026-10-24

**新功能：令牌真·一键获取（纯浏览器）+ 上位机三栏重构。** 用户反馈
「布局不宜于看内容、token 能不能一键」后落地（MINOR：一键获取是新的
用户可感知能力）。

### 一键获取令牌（向导新增「路径〇·推荐」）

v1.15.1 的命令行方案仍要求用户开终端。实测墨墨 OIDC 服务端后找到
纯浏览器路径：

- **token 端点对任意来源回 CORS 头**（预检 204、POST 响应实测带
  `access-control-allow-origin`）→ 浏览器可以直接换令牌；
- 授权端点只接受 loopback 回调（设备 IP 一律 400、无设备码流程），
  但**端口任意放行**（v1.15.0 实测 127.0.0.1:8 也 303）→ 用
  `http://127.0.0.1:47096/callback`（避开官方 CLI 的 18884）。

流程：点「一键获取令牌」→ 弹出墨墨官方登录页（PKCE S256 + state，
全程本页与墨墨之间，无第三方）→ 登录授权后浏览器跳到本机回环地址的
「打不开的页面」→ **把地址栏整条粘贴回来** → 页面校验 state、解析
code、换令牌、填入输入框并自动触发「保存并校验」。

令牌性质与续期（页面内已如实说明）：

- OIDC 换到的是 **access_token（约 1 小时）+ refresh_token（90 天）**，
  与官方 CLI 登录拿到的是同一形态（CLI 源码证实 access_token 就是它
  的 API bearer）；
- refresh_token 只存在**本机浏览器** localStorage；每次打开上位机页面
  时静默续期并同步到设备——**仅当设备当前用的就是 OIDC 令牌**
  （`mm_oidc_on_device` 标记）；手动粘贴长期 g_ 令牌或清除令牌都会
  清掉标记与凭据，绝不会覆盖手动配置；
- 设备端自动续期（401 时用 refresh_token 自换）留作后续。

### 三栏布局重构

原来「设备状态」横贯全宽把待办列表压下去，左栏待办少时两侧大片空白。
重构为 **grid-template-areas 三栏**：

```
≥1280px:  [ 状态 3fr | 待办 4.6fr | 配置 3.4fr ]   三栏并行
1080–1279: [ 状态 横贯 ] / [ 待办 7fr | 配置 5fr ]  双栏（同 v1.15）
<1080px:   单列顺排（状态→待办→配置）               同旧版手机视图
```

设备状态（含访问地址卡）独立成左列；待办列表回到屏幕中央最宽处；
连接设置/墨墨/OTA/控制台/AI 集中右列。全部 JS 元素 id 不变，纯位置
移动。

### Verified（真机 + 页面）

- 烧录 `Hash of data verified.`；`device/info` **1.16.0**；
- `GET /` 157,719 B：三栏 DOM 顺序 `col-status → col-todo → col-conf`、
  一键流程元素（按钮/粘贴框/PKCE/47096 端口）齐全；
- CORS 两连测：OPTIONS 预检 204、POST（假 code 得 400）响应均带
  `access-control-allow-origin` —— 浏览器换令牌链路成立；
  完整登录需真实墨墨账号，由用户在页面上完成。

---

## [1.15.1] — 2026-10-24

**修/调：三处 UI 打磨（真机实拍反馈）。** 无新功能新页面（PATCH）。
用户发来两张实拍截图后逐条落实：

### 设备端：易忘词对话框排版

首张实拍暴露的问题：10 个词用空格连成**一行**，读起来是一团。
现在正文按 **3 词/行** 换行（LVGL label 原生多行），末尾加
「共 N 个」计数行。真机复核：对话框正文首行
`questionable  information  technique`，body 高度从 150 涨到 246，
msgbox 尺寸随内容自适应。

### 上位机：令牌向导升级 + 布局微调

- **一键命令**：原来只给 `npx @maimemo/memo-api auth login`，用户还得
  自己去 `~/.config/memo-api.json` 里翻 `apiToken` 字段。现在分系统给
  两条「登录 + 令牌直接进剪贴板」的完整命令（各自带复制按钮）：
  - Windows PowerShell：`... ; Get-Content "$env:USERPROFILE\.config\memo-api.json" | ConvertFrom-Json | Select-Object -ExpandProperty apiToken | Set-Clipboard`
  - macOS / Linux：`... && node -e "...apiToken..." | pbcopy`（Linux 换
    `xclip -sel clip`），node 来自 CLI 自身的依赖（Node ≥ 18），无需另装解析器。
  - 附 `auth whoami` 核对登录状态的提示。
- **布局**：容器 1360 → 1480px（超宽屏两侧仍显空）；墨墨面板的
  「设备端学习记录」改为默认收起的 `<details>`——右栏默认长度让给
  状态/令牌/向导，想看记录一键展开。

### Verified（真机 + 页面）

- 烧录 stub 快路径，`Hash of data verified.`；对话框实测见上。
- `GET /` 148,312 B：两条一键命令与复制按钮、1480px 容器、学习记录
  details 均已上线（grep 计数确认）。

---

## [1.15.0] — 2026-10-24

**主题：墨墨与背单词增强 + 上位机改进。** 一轮五个新功能（MINOR）。
灵感与依据来自墨墨官方 GitHub 组织（`github.com/orgs/maimemo`）的四个仓库：
`memo-api-cli`（端点形状）、`memo-skills`（能力清单）、`SSP-MMC`（调度算法）、
`kaishi-zh-cn`（词库，因无 License 未采用）。

### 1. 回传提速：`/vocabulary/query` 批量解析

`maimemo_advance_spellings()`（方案 D 回传）原来逐词 GET 解析拼写→voc_id，
N 个词 N 次 TLS 握手；现在一次 `POST vocabulary/query`（CLI 证实支持
`{"spellings":[...]}`，上限 1000）解析全部，串行路径降级为批量端点
不可用时的兜底。握手次数 N → 1。

### 2. 云生词本（`memo/notepads`）

墨墨开放 API 的生词本 CRUD 一直没被本工程使用（能力表里标 ❌ 的那行）。
现在：

- 设备端 `maimemo_notepad_list()` / `maimemo_notepad_add_words(_async)()`：
  按名字找生词本（没有就建，`UNPUBLISHED`），**先读回旧内容再合并**
  （update 是整段替换，不读回会把别的设备存进去的词冲掉），
  已存在的词跳过（大小写不敏感）；
- HTTP：`GET /api/v1/maimemo/notepads`、`POST /api/v1/maimemo/notepad`
  `{"title","words":[...]}`（异步 worker，与其它墨墨路由同一套模式）；
- 单词页「今日易忘词」对话框里一键「存入云生词本」（见 3）；
- 令牌能力探测新增「云生词本」一行。

### 3. 单词页「今日易忘词」

`get_today_items` 的 `first_response`（FORGET/FAMILIAR）本来就和队列一起
拉回来了，只是一直没人用。现在 `word_service` 在构建云端队列时把它按词
存下（`s_cloud_first`），`word_cloud_weak()` 纯内存读出（可从 LVGL 回调直接
调），单词页底栏多一个「易忘 N」按钮：列出这些词，可翻着看，也可整批
存入云生词本。本地词库模式（无墨墨队列）该按钮隐藏。

### 4. 复习调度换 SSP-MMC（KDD 2022）

`word_service` 原来的间隔启发式（认识 → 2^level 天、模糊 → 明天、
不认识 → 10 分钟）换成墨墨自家的 **SSP-MMC** 最优策略（MIT，226 星）：

- **DHP 记忆模型**：每词维护 (难度 d, 半衰期 h 天)，回忆概率
  `p = 2^(-t/h)`；每次评分按他们的拟合公式更新 h（模糊/忘记都算一次
  遗忘 —— 那是他们 2.2 亿条真实学习记录拟合出的三档映射，不是本地发明），
  遗忘时 d+2（封顶 18）；
- **最优间隔策略表**：他们的值迭代（`algo/main.cpp`）在 18×152 的
  （难度×半衰期）网格上解出成本最优的下次间隔。原版 C++ 在本机 msys2
  下段错误，`tools/gen_ssp_policy.py` 是它的忠实 numpy 移植（常量/网格/
  收敛判据逐行对齐，含产物不变量校验），生成的表约 5.4 KB const 进固件，
  运行期只是一次查表 + 半衰期更新；
- **进度兼容**：`progress.json` 每词新增 `d`/`h` 两个可选字段，老文件
  自动迁移（level ≥ 1 的词按旧调度最后用的间隔近似 h = 2^level 天），
  `level` 字段照旧写（老固件读新文件不炸，新固件读老文件不丢进度）。
  **行为变化**：「不认识」不再是 10 分钟后重见，而是按策略表
  （小半衰期状态通常 1 天）—— 这是从真实数据得出的更优间隔。

### 5. 上位机：获取令牌向导 + 宽屏双栏布局

- **获取令牌向导**（墨墨面板内）：先说结论 —— 实测墨墨 OIDC 服务端
  （`accounts.maimemo.com`）只接受 loopback 回调（设备 IP 回调 400，
  设备码流程未开放），纯网页全自动取令牌做不了。向导给两条官方路径：
  手机 App（我的 → 设置 → 开放 API）和**官方 CLI 一键登录**
  （`npx @maimemo/memo-api auth login`，浏览器登录后令牌落在
  `~/.config/memo-api.json`，命令可一键复制），终点都是现有的
  「保存并校验」。
- **布局**：原来整页 `max-width:960px` 居中，宽屏两侧全空。现在
  ≥1080px 起双栏（左栏 7fr = 添加表单 + 待办列表，右栏 5fr =
  连接设置/墨墨/OTA/设备控制台/AI 卡片流），容器放宽到 1360px；
  窄屏单列、顺序与原来完全一致。

### Verified（真机，COM34，2026-10-24）

- **构建/烧录**：`Project build complete.`（0 错误）；stub 快路径烧录
  `Hash of data verified.`；开机 0 panic / 0 watchdog；`App version: 1.15.0`；
  老进度 14 词**自动迁移成功**（无字段丢失）。
- **F1 批量解析**：直接对照官方 API，`POST vocabulary/query` 一次返回整批
  voc_id（200）；设备端 advance 链路的唯一报错来自 `advance_study` 的
  `common_permission_denied` —— **当前令牌是只读的**（写作用域没开），
  非代码问题，换带写权限的令牌即可用。
- **F2 云生词本**（真账号实测全流程）：list 200；创建 `{"added":2}`；
  二次合并 `{"added":2}`（已有词正确去重）；再发重复词 `{"added":0}`。
  三个服务端边界也如实上报：`limit=50 → common_invalid_param`（改用 CLI
  默认的 10）、`notepad_invalid_notepad_count`（**免费账号云词本数量有
  上限，本测试账号只有 1 个名额**）、`common_permission_denied`。
  测试建的词本已用 API 删除，账号恢复原状。
- **F3 易忘词**：队列实测含 FAMILIAR×6、VAGUE×1、FORGET×3（`VAGUE` 是
  线上才见到的第三档「模糊」，已一并算易忘）；单词页按钮显示
  **「易忘 10」**（数字与数据逐个对上）；点击弹出词表对话框；
  「存入云生词本」链路触发正常（被上面的账号配额挡住，错误路径可见）。
  本地词库模式下按钮按设计隐藏（控件树确认 `[hidden]`）。
- **F4 SSP-MMC**：`accessory`（迁移词，level 1）评「认识」→ 下次
  **5.00 天**（旧调度是 2^2=4 天）；评「不认识」→ **1.00 天**
  （旧的是 10 分钟）——间隔由策略表驱动，非旧启发式。
- **F5 上位机**：`GET /` 146,985 B，含获取令牌向导（`mm-cli-cmd` 可一键
  复制）与 `class="cols"` 双栏容器；容器放宽到 1360px。
- **调试中修掉的三个真 bug**：① `notepad_list_worker` 把 2.8 KB 数组放
  6 KB 任务栈上，叠加 TLS 握手直接把板子干重启 —— 数组改 PSRAM；
  ② 云词本 id 实测 64 字符，`char[24]` 截断后 GET 报
  `common_invalid_res_id` —— 扩到 80；③ `maimemo_notepad_list` 把所有
  错误吞成 INVALID_STATE —— 改为透传分类后的真实原因（正是它把
  `limit=50` 参数错误暴露出来的）。

---

## [1.14.0] — 2026-10-24

**新功能：顶部状态栏显示城市、天气、温度和湿度。** 用户可见的新功能
（按 `AGENT.md §8.1` 的判据取 **MINOR**）。

### 是什么

状态栏原来是「WiFi + 存储 | 时钟 | 同步状态」三段。现在右侧多了一段：

```
WiFi -52 dBm  SD          12:34:56          南昌 多云 23°C 湿度60%  已同步
```

- 内容：**城市**（地理位置）、**天气现象**（晴/多云/雨…，与天气页同一套
  WMO 代码映射）、**温度**（`%.0f°C`，与天气页同格式）、**湿度**（`湿度%d%%`）。
- 数据源就是 FR3 的天气读数（Open-Meteo，含缓存降级）：开机先显示缓存值，
  联网刷新后自动更新；没有读数时（首次开机且无缓存）该段为空，不占位。
- 天气现象为空（provider 返回未映射代码）时自动省略中间那一段。

### 怎么做的（分层合规）

状态栏在 `ui_core`（L2），按分层规则不能依赖 `weather_service`（L3）。
走的是工程里唯一认可的 L3→L2 通道（`sys_status.h` 自己写明的约定）：

1. `sys_status_t` 新增 `weather_valid / weather_city / weather_condition /
   weather_temp / weather_humidity` 五个字段；
2. `weather_service` 在**四个数据变化点**把快照发布进 `sys_status`
   （`weather_publish_status()`）：加载缓存、刷新成功、`weather_set_location()`、
   `weather_set_city()`。锁内取快照、锁外发布，`sys_status_update()` 发出的
   `SYS_EVENT_STATUS_CHANGED` 会让状态栏自动重绘，UI 侧零轮询；
3. `ui_statusbar` 右侧改为「天气 + 同步」组合容器（与左 cluster 对称，
   时钟保持视觉居中），渲染沿用状态栏既有的**脏检查**模式
   （文本没变就不碰 label，流畅度铁律 AGENT.md §9.0.1.1 第 2 条）。

### Verified

**离线**：`Project build complete.`（0 警告，`-Werror` 全开）；`build/todohelper.bin`
3,303,296 B，ELF 含新代码独有字符串（`湿度%d` 格式串，防「exit 0 但没构建」）；
构建未改写 `dependencies.lock`。

**真机（COM34，ESP32-S31-Korvo，2026-10-24）**：

- 烧录走 esptool **stub 快路径**（921600 + 压缩，3.3 MB 镜像 27 s，
  `Hash of data verified.`）。注意：`idf.py flash` 对 esp32s31 硬编码的
  `--no-stub`（ROM 下载协议）在这片预览版硅上**误报**
  `This chip is ESP32-S3, not ESP32-S31`（手动 stub 探测则正确识别 S31），
  烧录请走 `tools/flash.ps1` 同款参数（§8.3 本来就推荐它）。
- 开机日志 0 panic / 0 watchdog（75 s + 70 s 两份抓取）；
  `App version: 1.14.0`；天气模块 ready，**缓存先上屏**（`南昌, 江西 23.7 C '晴'`），
  联网后**新读数顶上**（`22.4 C, 71%, '晴' (code 0)`）。
- **状态栏实测**（debug shell `widgets` 导出的控件树）：
  ```
  label 568,10 199x19   南昌, 江西 晴 22°C 湿度71%
  ```
  城市居右、时钟居中（321,8 `16:06:45`）、WiFi 居左（14,10 `-40 dBm`），
  布局与设计一致；显示的温湿度是**新拉取的值**（22/71%，非缓存 23.7），
  「刷新成功 → `weather_publish_status()` → `SYS_EVENT_STATUS_CHANGED` →
  状态栏重绘」全链路真机打通。
- HTTP 佐证：`device/info` `version: 1.14.0`、`wifi_state: connected`；
  `/api/v1/weather` `valid:true, 南昌, 江西, 22.4°C, 湿度 71, 晴, stale:false`，
  与屏幕逐字一致。
- 离线分支顺带验过：断网开机时天气走缓存，状态栏显示缓存读数，刷新报
  `ESP_ERR_INVALID_STATE` 但界面不空 —— 缓存降级对状态栏同样生效。

---

## [1.13.3] — 2026-10-21

**修：AI 的流式回答在屏幕上乱序、回答完气泡变空白。** 修 bug（按 `AGENT.md §8.1`
的判据是 **PATCH**：没有新功能，没有新的存储/API 语义）。

### 症状（真机截图）

设备上问了一句「hello what is esp32」，回答的大气泡是**对的**，
但下面多出一个小气泡，内容是答案结尾的**打乱重排**：
「做智能家居、传感器节点等小项目。」显示成了「。项目小等节点传感器、家居智能做」。

### 根因一：跨任务事件队列是 LIFO

`ui_core` 的事件投递队列（`ui_post_event()` → LVGL 任务）用的是**后进先出**：
推送时 `ev->next = s_event_head`，取出时也从 head 取。
当初这么设计是为了「一串通知不会把最新的饿死」——
那话对**重绘通知**成立（每条都只是「重画我」，最后状态一样），
但对**带顺序的内容**是错的：

* AI 的流式回答是几十条 `REPLY_CHUNK` 事件，LIFO 把它们**倒着**送给页面
  → 屏幕上的文字是答案的一份重排；
* 待办更新带的是整张新表，LIFO 可能先画旧的再画新的；
* 「回答完成」是那一批里**最新**的一条，队列满的时候它第一个被丢
  → 页面会一直等一个早就到了的回答。

→ 改成 **FIFO**（尾部进、头部出），队列满时丢**最旧**的而不是最新的
（最新的才可能是「回答完成」或者答案的结尾）。
队列深度 64 → 128（每个事件按实际载荷分配，流的 chunk 只有几十字节）。

LIFO 是 a7d9dc7（解除事件系统与 LVGL 锁耦合那次重构）顺手加的，
**它修的是锁耦合和 interrupt WDT panic，不是顺序** —— 所以改回 FIFO
不会把那个老 bug 带回来。

### 根因二：气泡的 label 借着那块缓冲，流结束时被清空了

流式气泡的 label 用 `lv_label_set_text_static()`：**借用** `s_stream_text`，
不拷贝（这样答案每来一段都不用重新分配）。
而 `stream_finish()` 在结束时把那块缓冲清零了 ——
于是**回答完成后气泡变空白**，而**下一个**回答又会写进同一块缓冲，
把上一个气泡的内容顶掉。

→ `stream_finish()` 现在先把文本**冻进** label（`lv_label_set_text()` 会拷贝），
再清缓冲。

### 顺带

* 调试 shell 的 `text` 现在也能往**输入框**（textarea）里写字 ——
  「屏幕软键盘 → 输入 → 发送」这条最难脚本化的路终于能自动测了
  （这轮就是这么复现和验收的）；
* 调试输出的摘要在**多字节字符中间**截断，会让整个响应变成**非法 JSON**
  （浏览器的 `JSON.parse` 直接抛异常，页面什么都不显示）→ 现在只切完整字符。

### 真机验证

用调试 shell 走完整的「屏幕软键盘」路径：

```
click 输入问题            → 软键盘浮层打开
text textarea 讲个关于星星的冷知识
click 发送                → 已发送
```

回答完成后，屏幕上气泡的开头与服务端历史里的原文**逐字一致**
（`你知道吗？星星其实有"声音"，只是我们听不到。恒星内…`），
顺序正确、没有空白气泡；`widgets` 的输出也能按 UTF-8 严格解码了。

## [1.13.2] — 2026-10-21

**修：固定地址之后 DNS 没了，时间永远同步不上。** 修 bug（按 `AGENT.md §8.1`
的判据是 **PATCH**：存储格式 / HTTP API 的语义 / NVS 键语义都没变，也没有新页面；
下面那个 DNS 输入框是这次修复的**退路**，不是独立功能）。

### 症状

设备上永远显示「时间未同步」，`GET /api/v1/device/status` 的 `time_synced` 一直是
`false`、`server_ts` 一直是 0；天气、墨墨这类要访问外网的接口也全部失败。

### 根因

**固定地址时只固定了 IP、网关和子网掩码，忘了 DNS。**

DHCP 租约里带着 DNS 服务器，一 DHCP，lwIP 就知道「域名该问谁」。
一旦设成固定地址，`esp_netif_dhcpc_stop()` 把 DHCP 客户端停了 ——
**lwIP 就一个解析器都没有了**，于是所有域名解析失败
（`getaddrinfo()` 返回 202）。

而 NTP 服务器写的是**域名**（`ntp.aliyun.com`），域名解析不了 →
SNTP 查询发不出去 → **时钟永远同步不上**。
所以这个毛病的表面是「时间不对」，根子在「DNS 没配」。

### 改了什么

* `wifi_manager`：设固定地址时**一并设 DNS**，取用顺序
  ①用户填的 → ②上次租约里学到的 DNS（新增 NVS 键 `wifi_dns`，和网关/掩码一样记住）
  → ③**网关**（家里路由器和 Windows 热点都是把 DNS 放在网关上）。
  哪个是哪个，日志里会写清楚。
* `POST /api/v1/wifi/config` 多收一个可选的 `"dns"`；`GET /api/v1/wifi/status`
  多回 `static_dns`。
* 网页端「把地址固定下来」那一栏多一个 **DNS 输入框**（留空 = 用网关），
  并写清楚为什么不能留空。
* **lwIP 的 SNTP 重试间隔从 1 小时改成 5 分钟**
  （`CONFIG_LWIP_SNTP_UPDATE_DELAY=300000`）：第一次查询失败之后，
  原先要等一小时才再试 —— 用户改好设置也得等一小时才看得到时间同步。
* 调试 shell 新增 **`ntp`** 命令（立刻要一次时间），
  网页端「设备控制台」的预置指令里也加了一个「校时」按钮；
  `time` 命令现在会报告 `synced yes/no`，没同步时给出「DNS 没了」的提示。

### 真机验证

```
TH:wifi: static address 192.168.1.50 (gw 192.168.1.1, mask 255.255.255.0)
TH:wifi: DNS server 192.168.1.1
TH:calendar: SNTP started (ntp.aliyun.com)
TH:calendar: time synchronised: 1792562190
```

* `GET /api/v1/device/status` → `time_synced: true`、`server_ts: 1792562253`；
* `GET /api/v1/calendar/now` → `synced: true`、`datetime: 2026-10-21 13:58:36`；
* `GET /api/v1/weather` → **修好之前一直是坏的**（域名解析不了），
  现在正常返回「南昌, 江西 / 22.9 °C / 阴」。

## [1.13.1] — 2026-10-21

**发布前的脱敏自查**（文档/杂项，按 `AGENT.md §8.1` 的判据是 **PATCH**）。

仓库准备公开，于是按 `AGENT.md §8.4`（新加的自查清单）把整棵树又扫了一遍。

### 结论：**没有任何凭据**

DeepSeek Key、墨墨令牌、WiFi 密码、HTTP 鉴权令牌**一条都不在仓库里** ——
它们只存在设备的 NVS 里（`wifi_pass` / `ai_api_key` / `auth_token`），
既不进仓库也不进日志。扫描当前树与**整个 git 历史**都没有找到。

### 清掉的本机环境信息

* **真实热点 SSID**（`docs/ROADMAP_v1.10.0.md` 里一处）；
* **真实热点网段**（本机 Windows 热点的那个网段，12 个文件、30 处）——
  统一换成通用示例 `192.168.1.50` / `192.168.1.1`；
* **`build_queue_probemock.log`**：一个 19 字节的一次性排障残留
  （内容只有「Access is denied.」），从版本控制里移除并加进 `.gitignore`。

### 顺带

* `tools/bench_font_ram.py` / `bench_glyphs.py` / `page_tour.py` 的默认设备地址改成
  **通用示例**，并支持用环境变量 `TODOHELPER_HOST` 覆盖
  （取用顺序：`--host` > `$TODOHELPER_HOST` > 示例值）；
* `AGENT.md` 新增 **§8.4「发布前的脱敏自查」**：四条要在**当前树**上跑的命令、
  以及「保留通用示例 / 清掉真实环境信息 / 不改写历史」的取舍。

### 历史里的残留（**不改写**）

* 板子的真实 MAC（`1c:29:04:xx:xx:xx`）在**早期提交**里出现过 9 次，
  当时的提交就把它打码了（当前树里没有）；
* 热点 SSID 在历史里出现过 9 次。

这两项要彻底清除只能改写历史（`git filter-repo`），
代价是所有人重新 clone、所有 tag 重打 —— 和 2026-09-28 那次一样，
**这次也不改写**，但在这里写清楚。
提交者身份（姓名/邮箱）留在每个 commit 的元数据里，那是 GitHub 账号本身。

## [1.13.0] — 2026-10-21

**上位机的设备控制台：交互式敲命令 + 预置指令。** 新增功能（按 `AGENT.md §8.1`
的判据是 **MINOR**：网页端新增一张卡片）。

### Added

- **网页端新增「设备控制台」卡片**（`components/sync_server/web/index.html`）：
  * **输出区**：等宽字体、深色、自动滚到底，最多留 400 行；
  * **输入行**：`Enter` 执行，`↑`/`↓` 翻历史（最近 50 条）；
  * **清屏**按钮。
- **预置指令 19 个**，按用途分五组：
  * 「看一眼设备」：版本 / 内存 / 任务 / 接口 / 存储 / 时间；
  * 「看一眼界面」：当前页 / 界面结构 / 控件树 / 字形缓存 / 全部命令；
  * 「量一量」：整屏重绘 / 冷字耗时；
  * 「动一动」：回首页 / 亮度 / 退出待机 / 说一句话 / 麦克风自检；
  * 「危险的」：重启设备。
  每个按钮鼠标悬停有一句话说明和对应的命令原文；
  预置表是数据（`SHELL_PRESETS`），加一条指令就是加一个数组项。

### 为什么走 HTTP 而不是物理串口

设备端本来就有一个调试 shell（`/api/v1/debug/exec`，几十条命令），
但只能 `curl` 敲。**设备和串口上跑的是同一套 shell**，
所以网页端把它做成一个终端，用的就是 HTTP 这条路：

* 串口上跑的是**日志**，命令本来就只在 HTTP 上；做真串口还得先给设备加一条
  「从 UART0 读命令」的路，而 UART0 的 RX FIFO 与 IDF 控制台输出共用，有风险；
* Web Serial 只有 Chromium 系浏览器有；
* HTTP 这条路的命令、鉴权、LVGL 任务 marshal 全都是现成的。

### Fixed

- **危险指令改成「点两次」**（原来的 `window.confirm()` 靠不住）：
  实测在嵌入式浏览器里原生确认框**被自动接受** —— 点一下「重启设备」，
  设备直接就重启了。现在第一次点按钮变成「再点一次确认」（变红），
  五秒内再点才真执行，超时自动取消。不依赖任何浏览器对话框。
- 终端输出**一律当纯文本**（`textContent`），设备返回什么都不会被当成 HTML。

### 真机验证

浏览器里逐条点过：卡片展开 → 五个分组、19 个按钮都在；点「内存」→ 终端里出现
`$ heap` 和设备的真实输出；输入 `version` 回车同样有效；`↑`/`↓` 翻历史正常；
「清屏」正常；「重启设备」点一次没有任何命令执行、等 6 秒自动取消、再点两次才真的重启。

详见 `docs/ROADMAP_v1.13.0.md`。

---

## [1.12.0] — 2026-10-21

**字库进内存 + 把 OTA 的几个真问题修掉。** 新增功能 + 修 bug
（按 `AGENT.md §8.1` 的判据是 **MINOR**：有新的功能；
HTTP API 只**新增**字段和路由，没有破坏性变更）。

### 字库进内存：画一个新字从 7.8 ms 到 0.6 ms

- **新增 `components/ui_core/src/ui_font_ramfs.c`**：一个**只读**的文件系统
  （IDF 的 `esp_vfs_register_fs`），挂在 `/ramfont`，文件内容就是 PSRAM 里的字节。
- `components/ui_core/src/ui_fonts.c`：开机把 SD 卡上的字库（1.25 MB）读进 PSRAM
  并发布出去，FreeType 改用 `/ramfont/ui_cjk.ttf` 这个路径。
  **任何一步失败都退回原来那条路**（直接从 SD 卡读），只是慢而已。
- 新增 `CONFIG_TODOHELPER_FONT_IN_RAM`（默认开）。

**为什么值得做**：FreeType 读字库用的是最普通的 `fopen()`，
所以「字库文件在哪儿」直接等于「画一个字多快」——
原来字库在 SD 卡上，每画一个字要花约 8 ms 去读卡。

**实测**（同一台设备、同一段代码、同一串 74 个从没画过的字，
用「第一次画（字不在缓存里）减第二次画（全在缓存里）」把布局和整屏刷新的
开销减掉）：

| 字库在哪儿 | 光栅化这 74 个字 | 折算每个字 |
|---|---|---|
| SD 卡 | 578 363 µs | 7 816 µs |
| PSRAM | 44 694 µs | **604 µs** |

**约 13 倍。** 代价：开机多 390~430 ms（读 1.25 MB）+ PSRAM 多占 1.25 MB。

### OTA：修了三个真问题（子代理集群独立复核过）

1. **【高】第二次上传会擦掉刚写好的镜像。**
   原来只在「正在写入」时拒绝第二次上传，而擦目标槽位
   （`esp_ota_begin()`，好几秒）是在状态置位**之前**做的 ——
   那个窗口里第二次上传会被放行，写的还是**同一个**槽位，
   于是刚校验通过的镜像被擦掉，甚至让设备从写了一半的镜像启动。
   → 改成单独的**忙标志**：请求一被接受就置上，直到重启才清。
   真机验过：上传进行中再传一次 → **503**。
2. **【中高】「待启动的槽位」一直显示错。**
   `pending` 用的是 `esp_ota_get_next_update_partition()`，
   它**永远**是「另一个槽位」，哪怕根本没有待启动的固件。
   → 新增 `boot` 字段（`esp_ota_get_boot_partition()`），
   它才是「下次启动会跑哪个」；`pending` 的语义在 `docs/API.md` 里写清楚了。
3. **【中】上传成功的响应从来没到过浏览器。**
   设备在响应送到之前就重启了，**芯片复位会把 WiFi 协议栈一起带走**，
   那个响应就丢了 —— 网页上显示「上传失败」，而固件其实已经写好了。
   → **重启拆成单独一步**：`POST /api/v1/ota/upload` 只写好并「上膛」
   （一定有响应），新增 `POST /api/v1/ota/reboot` 才重启。

### Changed

- 网页端「固件升级」卡片：状态卡片**展开时才拉状态**（原来从来不拉）；
  上传过程中轮询设备自己的写入进度（原来进度条读的是
  「浏览器交给了 socket 多少字节」，设备写 flash 的那几秒一直停在 100%）。
- 上传被截断现在报「上传被中断（固件没传完）」，
  不再笼统地报「固件校验不通过」（这是两种原因）。
- **路由表从 64 涨到 96**：加上 OTA 的两条路由正好又是 64，**又是零余量**
  —— 同样的坑踩两次，就别再按最后一个路由去卡这个数了。
- 新增 `tools/bench_font_ram.py`：量「画一个新字多快」的脚本
  （同一段字画两次相减，避开布局和整屏刷新的干扰）。

### 真机验证

* 上传 → 响应完整到达（`{"ok":true,"state":"ready",...}`）→ 显式重启 →
  设备跑的是新槽位，`boot` 字段指向正确；
* 上传进行中再传一次 → 503「已有一次升级正在进行」；
* 传一半的镜像 → 「上传被中断（固件没传完）」，**启动分区没动**，设备照常跑；
* 截断的/乱码的镜像 → 校验失败，设备不重启。

详见 `docs/ROADMAP_v1.12.0.md`。

---

## [1.11.0] — 2026-10-21

**OTA：固件在线升级。** 新增功能（按 `AGENT.md §8.1` 的判据是 **MINOR**）。
⚠️ **flash 布局变了**（见下）。

### Added

- **`components/ota_service/`**：把新固件传上来，设备写进**另一个**槽位，
  校验通过后重启进新固件。
  * `POST /api/v1/ota/upload` —— **请求体就是固件镜像**；
  * `GET /api/v1/ota/status` —— 状态 / 已写字节 / 当前槽位 / 待启动槽位；
  * `ota_service_mark_valid()` —— 新固件启动后「认下」自己（app_main 里调）。
- **网页端「固件升级」卡片**：选 `build/todohelper.bin` → 上传（带进度条）→ 结果。
  上传期间设备照常工作（待办、AI、天气都不受影响），只有最后会重启一次。
- **开机回滚**（`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`）：新固件起来后
  要「认下」自己，认不了（崩了）bootloader 就**退回上一个版本** ——
  一次坏升级不会变砖。

### Changed

- **分区表：app 从一个 8 MB 的 factory 分区改成两个 app 槽位**
  （`ota_0` 0x20000/0x3E0000、`ota_1` 0x400000/0x410000），新增 `otadata` 分区。
  **`storage`（0x810000）和 `assets`（0xA10000）的偏移量没有动** ——
  storage 里是设备本地的数据（待办、单词进度、AI 历史），动了那些数据就找不到了。
  ⚠️ **代价：app 的空间从 8 MB 变成 3.97 MB**（当前固件 3.28 MB，余量 0.7 MB），
  固件涨过 3.9 MB 就装不下了。

### 真机验证（三条安全线都验过）

1. 传 1.11.0 的镜像 → 重启后 `running: ota_1`、版本 1.11.0，
   **待办 / API Key / WiFi 凭据 / storage 的 120 KB 全都还在**；
2. 传一个**截断**的镜像 → 当场回「固件校验不通过」，**设备没重启**，继续跑旧固件；
3. 传一个**不认自己**的镜像 → 重启后跑的是它；**再重启一次，bootloader 把它退回去了**，
   设备回到之前的版本 ✓

详见 `docs/ROADMAP_v1.11.0.md` 与 `components/ota_service/README.md`。

---

## [1.10.0] — 2026-10-21

**上位机的访问网址。** 新增功能（按 `AGENT.md §8.1` 的判据是 **MINOR**）。

### 现状（量出来的，不是估的）

* 设备确实在发布 mDNS（`todohelper.local`），但**这台 Windows 上解析不了**
  —— `nslookup` 查不到、`ping` 无应答、**浏览器里也是一页空白**。
  （Windows 解析 `.local` 要靠 Bonjour，有些路由器还把组播丢掉。）
* 能用的只有 DHCP 分配的 IP，而它**每次重连都可能变** ——
  这一轮做 AI 的一个下午，设备就换了三次地址（.232 → .119 → .138）。

### Added

- **固定地址**：`POST /api/v1/wifi/config` 多认一个 `ip` 字段
  （空串 = 改回 DHCP）。**网关和子网掩码不用填** —— 设备记着上次租约里的
  那两个值；地址在关联之前就设好，不会被租约覆盖。
- **网页端状态卡里多了「浏览器里打开」**：大号可点的地址 + 复制按钮 +
  一行说明（另一个名字是什么、为什么有些机器解析不了）+ 一个折叠区可以固定地址。
- **设备的 WiFi 页上多了「改回 DHCP」按钮**（只在固定地址生效时出现）：
  固定地址填错了网页端就连不上，而网页端正是填地址的地方 ——
  拿到设备跟前也得能救回来。IP 后面会标「（固定）」。
- `GET /api/v1/device/status` 多三个字段：`url_ip`（IP 那个地址）、`ip`、
  `static_ip`。

### Changed

- **设备设置页上的网址把 IP 放到前面**：原来 mDNS 名字在前，
  而它恰恰是打不开的那个。

真机验证：固定成 192.168.1.50 → 重启 → 地址没变
（日志「static address 192.168.1.50 (gw 192.168.1.1, mask 255.255.255.0)」）。

---

## [1.9.9] — 2026-10-21

**独立复核（第五轮，25 条已确认）里还没修的那些，加上一次真机全程验证。**
纯修 bug（**PATCH**）。

### Fixed

- **网页端「保存语音配置」会把设备上已配的端点静默清空** —— 而提示语却说
  「语音配置已保存」。原因：端点 URL 不回显（可能带令牌），所以输入框永远是空的，
  而网页每次都把空串发上去，设备就把它当成「清除」。
  现在**只下发用户真填了的内容**，另给一个明确的「清除两个端点」按钮。
- **AI 页的「语音」「朗读」按钮会把整个界面冻住最多 3 秒**：
  回调里调了 `voice_service_ensure_audio()`，而它在等 codec 起来
  （LVGL 锁被回调占着）。现在开音频改成**后台做**，界面只提示「正在打开…」。
- **音频初始化的互斥是错的**：那把 mutex 既是「创建任务」的锁又是「完成」的信号，
  计数会被给两次。现在分成「创建锁」和「完成标志」两样。
- **录音文件只写不删** —— 一次最长 320 KB，SD 卡迟早被吃满。
  现在按 `CONFIG_TODOHELPER_VOICE_KEEP_PCM` 保留最新的几个、删掉最旧的
  （为此给 storage_manager 加了 `storage_list_dir()`）。
- **识别结果在隐藏的页面上也会建气泡**（违反铁律四）；而且
  `ai_service_chat_async()` 的返回值被丢掉，上一轮没结束时那条提问
  永远等不到回答，界面却什么都不说。
- **探针会把上一次录音的陈旧数字当成本次的结果**（「captured 0 ms」其实是
  「codec 没打开」）。现在每次录音开始前先把统计清零。
- 顺带：`GET /api/v1/voice/status` 纳入强制鉴权；网页端的「保留对话轮数」
  上限改成设备真认的 12；系统提示词旁注明「改了会清空对话历史」；
  唤醒方式补上 keyword 项；AI 的英文报错有中文对照了；「试问结果」有样式了。

### 一个自己捅出来的崩溃

复核时顺手加的「清理旧录音」把两个数组（约 750 B）放在了 `th_record` 的栈上，
而那个任务的栈只有 4 KB —— 设备直接崩：

```
***ERROR*** A stack overflow in task th_record has been detected.
```

数组改成静态的（只有录音任务会清理），任务栈也从 4096 提到 8192。
**教训**：新加的局部变量算的是**那个任务**的栈，不是函数的。

### 真机全程验证（v1.9.9 的固件）

拿 `tools/voice_proxy.py` 的假识别/假合成当端点（不花钱不出网），
设备上点「语音」：

```
麦克风 → 录音 1168 ms（峰值 1983）→ POST /asr → 「这是代理的假识别结果」
      → 变成提问气泡 → DeepSeek 真的回答了「你好！有什么想聊的」
      → 点「朗读」→ POST /tts → 喇叭播出来
```

三段全通：录音、识别→提问→回答、朗读。
（DeepSeek 那一段用的是设备上已经配好的真 Key。）

---

## [1.9.8] — 2026-10-21

**给语音端点配一个能直接用的适配层。** 新增工具 + 一条调试命令（**PATCH**）。

### Added

- **`tools/voice_proxy.py`：语音适配层**（只用 Python 标准库）。
  设备端的协议是**故意厂商中立**的（识别收裸 PCM 回 `{"text":...}`，
  合成收 `{"text":...}` 回裸 PCM），而主流云服务一个都不是这个形状
  （OpenAI/硅基流动要 multipart 文件、合成默认回 MP3；讯飞/阿里云要 base64
  塞 JSON 里；Edge TTS 回 MP3，而设备没有 MP3 解码器）。
  这个代理就是中间那层，**设备端一个字都不用改**，换一家服务只改个参数：
  - `--asr-backend openai` —— OpenAI 兼容的 `/v1/audio/transcriptions`
    （硅基流动的接口与 OpenAI 一样，`--base-url` 换一下就行）；
  - `--tts-backend openai` —— `/v1/audio/speech` + `response_format: "pcm"`
    （那份 PCM 是 24 kHz，代理按请求里的 `sample_rate` 重采样到 16 kHz）；
  - `--tts-backend edge` —— Edge TTS（免费、音色自然；需要 edge-tts 和 ffmpeg）；
  - `--mock` —— 假识别 + 一声测试音，不花钱不出网，用来验证设备这一侧。
- **调试 shell 新增 `speak <text>`**：直接走 TTS 端点把一句话念出来 ——
  「朗读」按钮要有一句回答才能念，而回答要 API Key；这条命令把
  「TTS → codec → 喇叭」这半截单独测掉。

真机复验：代理的 `/asr`、`/tts`、`/health` 三个接口都验过
（假识别回 `{"text":...}`、假合成回 32000 字节的 16 kHz PCM）。

---

## [1.9.7] — 2026-10-21

**独立复核（第五轮）查出的两处。** 纯修 bug（**PATCH**）。

### Fixed

- **新加的 `GET /api/v1/ai/config` 没有进强制鉴权的名单。**
  路由器只对**写方法**强制鉴权，GET 要自己标记 —— 而这条会说出
  「Key 配了没」「用的哪个模型」「留多少轮历史」，跟同样被保护的
  `/api/v1/ai/history` 是同一类东西。现在它跟 `/ai/history` 一样进
  `s_protected_routes[]`。
  真机验证：设了令牌后，不带 `X-Auth-Token` 是 **401**，带上才是 200
  （验证完把令牌擦掉了，设备恢复原状）。
- **API.md 里路由条数的注解是反的**：62 本来就是**含**调试 shell 那 2 条的值
  （本工程 `CONFIG_TODOHELPER_DEBUG_SHELL=y`，调试 shell 是开着的），
  而且那段拆分把 `/ws/events` 重复计了一次。现在按组件逐条列，正好 62。

真机复验：设备已恢复（无鉴权令牌）；堆空闲 183 KB、最大连续块 100 KB；
麦克风照常（1168 ms、峰值 2520）。

---

## [1.9.6] — 2026-10-21

**独立复核（第四轮）查出的两处。** 纯修 bug（**PATCH**）。

### Fixed

- **事件的载荷被截到 255 字节，而绑定自己声明的是 1024。**
  v1.9.0 让设备端真的走上了流式，于是这个上限开始咬人：
  一次流式增量或一句识别结果超过 255 字符就会被**从中间截断**，
  界面上表现为回答断掉、或者识别出来的提问少了半句。
  现在 `UI_EVENT_PAYLOAD_MAX` 从 256 提到 1024（与最大的绑定声明一致）。
  内存不是固定池：每个事件按自己的载荷 malloc，所以上限大一点不花钱。
- **ROADMAP 的资源数字改成可复核的来源**（`build/todohelper.bin` 的大小、
  分区表、`heap` 命令），并且写明「仓库里不留串口日志，文档只写能自己复算的数」。

真机复验：堆空闲 183 KB、最大连续块 100 KB；麦克风照常（1168 ms、峰值 2376）。

---

## [1.9.5] — 2026-10-21

**独立复核（第三轮）查出的三处。** 纯修 bug（**PATCH**）。

### Fixed

- **网页端「试一下」用的是全页共用的串行队列。** 一次 AI 回答最长 45 秒，
  而它把**整页**的其它请求一起堵住（待办列表 15 秒一次的轮询也卡）。
  墨墨那类长请求早就单独开了一条 `slowQueue` —— 「试一下」现在也走那条。
- **音频初始化超时之后，状态会自相矛盾。** 调用方 3 秒就放弃并按
  「没有音频硬件」回答了，但初始化任务并没有被取消，它可能在几秒后成功，
  然后改写 mic/speaker 的状态 —— 跟刚才的回答对不上。
  现在超时时打个「已放弃」的标记，迟到的结果被丢弃。
- **TTS 失败了用户一点反馈都没有。** 异步接口把错误码直接丢掉，
  也没有失败事件：点了「朗读」，不播也不提示。
  现在 `VOICE_EVENT_PLAY_DONE` 带上结果码，界面上分「朗读完成」与
  「朗读失败：xxx」。顺带把语音响应上限从 256 KB 提到 1 MB
  （TTS 是原始 PCM，16 kHz/16 bit/单声道 = 32 KB 一秒，256 KB 只够 8 秒）。

真机复验：麦克风照常（1466 ms、峰值 671）；AI 页正常；堆空闲 165 KB、
最大连续块 102 KB。

---

## [1.9.4] — 2026-10-21

**独立复核（第二轮）查出的三处。** 纯修 bug（**PATCH**）。

### Fixed

- **网页端「把对话历史存到 SD 卡」这个复选框永远显示不出设备的真实状态，
  而且每次点「保存设置」都会把它写成 false。** 设备的 `GET /api/v1/ai/config`
  根本没回这个字段，页面只能按默认值（关）发回去 —— 于是用户开了这个功能，
  下一次点保存就把它关掉了。现在配置接口回 `save_history`，页面按设备的
  真实状态显示。
- **录音和播放没有互斥，而它们操作的是同一颗 ES8389。**
  麦克风与扬声器是同一颗 codec 的两个 esp_codec_dev 实例，
  打开任何一个都会重写这颗芯片的寄存器配置（工作模式、增益）——
  两个路径同时跑就会互相踩。现在加了一把 mutex，让它们轮流用芯片。
- **`audio` 这条诊断命令最长能把 HTTP 服务器堵住约 18 秒。**
  等待采集结束的上限从 5 秒收到 2 秒、单次录音上限从 10 秒收到 5 秒，
  注释也写清楚了：它是个开发工具，等待是有界的。

真机复验：麦克风照常（1466 ms、峰值 3068）；`save_history` 能读能写；
语音状态报 `audio_ready`（不再因为查状态就占掉 20 KB 内部堆）。

---

## [1.9.3] — 2026-10-21

**麦克风一直是好的 —— 是我自己的采集循环读错了返回值。**
独立复核员查出来的（复现员把两条链路逐段核对后复现了）。纯修 bug（**PATCH**）。

### Fixed

- **`esp_codec_dev_read()` 返回的是错误码，不是字节数。**
  0 表示「读成功」，负数才是失败；**真正读了多少字节这个 API 根本不告诉你**
  （底层 `i2s_channel_read()` 是「填满缓冲区或超时」为止）。
  而原来的采集循环把返回值当成字节数：

  ```c
  const int got = esp_codec_dev_read(mic, chunk, sizeof(chunk));
  if (got <= 0) { continue; }   /* ← 每次「成功」都被当成「没数据」扔掉 */
  ```

  于是**每一次成功读取都被扔掉**，设备看上去「一个样本都收不到」。
  v1.9.0 因此把「麦克风采集通路」判成了**待定** —— 那是冤枉硬件。
  改对之后真机实测：录 1.5 秒 → **1466 ms、峰值 3124/32767**（真实信号）；
  连着三次、以及刚开机后的第一次，都稳定在 1461~1466 ms。
  → **「麦克风采集通路待定」这条撤销**，设备上的语音输入这一半是通的。
- **语音状态接口不该把音频外设起起来。** 它回答的是「这块板子能不能用语音」，
  而起音频要占 ~20 KB 内部 RAM 且不释放 —— 以前仅仅是**在网页端展开一下
  AI 分区**就把这 20 KB 永久拿走了。现在报的是**板子的能力**
  （BSP 的 `BSP_CAPS_AUDIO_MIC/SPEAKER`，不花钱），另外多一个
  `audio_ready` 字段说明外设起没起。

真机复验：语音状态 `{"microphone":true,"speaker":true,"audio_ready":false}`，
堆空闲 183 KB（起音频前）；`audio 1500` → 1466 ms、峰值 3124。

---

## [1.9.2] — 2026-10-21

**自查发现的两处。** 纯修 bug（按 `AGENT.md §8.1` 的判据是 **PATCH**）。

### Fixed

- **TTS 的文本没释放**：`voice_service_speak_async()` 把文本复制到一块内存交给
  任务，任务用完没人 `free()` —— 每念一次就漏一块。
- **`th_asr` / `th_tts` 的栈只有 4096**：这两个任务都要发 HTTPS 请求，而
  mbedTLS 握手吃调用者的栈 —— `AGENT.md` §9.0.1.4 记着「跑 TLS 握手的任务栈
  不能低于 6 KB（实测）」，4096 属于「会随机 panic」那一类。
  现在用 8192（AI service 同样用途、这块板子上验证过的尺寸）。

真机复验：堆空闲 183 KB、最大连续块 100 KB；`audio` 探针正常返回。

---

## [1.9.1] — 2026-10-21

**一个诊断命令差点把 HTTP 服务器带走 —— 修掉它。** 纯修 bug（按 `AGENT.md §8.1` 的判据是 **PATCH**）。

### Fixed

- **音频初始化会把 HTTP 服务器卡死。**
  v1.9.0 试过在 `components/bsp/` 里自己建一路 codec（怀疑 MCLK 没接上），
  真机结果是：**设备活着（ping 通、串口日志照常），但 HTTP 一个请求都不回** ——
  因为音频初始化是在 **httpd 任务**里做的，而 codec 不应答时那一步会永远阻塞，
  整台设备的 HTTP 就此停摆。
  → 音频初始化现在**在自己的任务里做，最多等 3 秒**（`VOICE_INIT_TIMEOUT_MS`）；
  超时就当「没有音频硬件」，HTTP 服务器不受影响。
  `voice_service_ensure_audio()`（语音状态接口会调它）与调试 shell 的
  `audio` 命令都走这条有界路径。
  → 那次 codec 实验已回退；「麦克风采集通路」仍然是**待定**
  （证据与两条假设见 `docs/ROADMAP_v1.9.0.md` §2）。

真机复验：`audio 1500` 正常返回（仍是 0 个样本），之后 HTTP 一切正常
（`heap` 立刻应答），内部堆空闲 170 KB、最大连续块 100 KB。

---

## [1.9.0] — 2026-10-21

**AI 对话与语音。** 需求：上位机配 AI Key、语音输入转文字、AI 用文字或语音回答。
按 `AGENT.md §8.1` 的判据（新增功能）这是 **MINOR**。
规划与资源评估见 `docs/ROADMAP_v1.9.0.md`。

### Fixed

- **网页端根本没有 AI 配置界面**（设备上却写着「本机没有键盘，请在网页端配置」）。
  现在网页端多了一个「AI 对话与语音」分区：API Key（只写）、模型、系统提示词、
  保留轮数、对话历史是否存盘、**「试一下」**（当场问一句看回答），
  外加 ASR / TTS 两个云端语音端点。
  设备侧补了 `GET /api/v1/ai/config`（读状态用 GET）。
- **设备端 AI 页从来没走过流式**：worker 调的是阻塞版接口，整段回答作为「一个 chunk」
  一次性上屏 —— 页面上那套逐字渲染的代码写了却从没被喂过。现在走
  `ai_service_chat_stream()`，delta 逐段上屏。
- **TTS 返回的音频被 `free()` 丢掉，`voice_service_speak()` 无条件返回
  `ESP_ERR_NOT_SUPPORTED`** —— 「AI 用语音回答」这条路是断的。
  现在 TTS 的 PCM 真的播出去了（和文件回放同一条路径）。
- **语音状态报「没麦克风」只是因为没人问过**（音频是惰性起来的）。
  状态接口现在会真的把外设起起来再回答。
- 顺带：AI 的 12 KB 响应缓冲搬到 PSRAM；`voice_service` 的两处 `cJSON_Parse()`
  换成带深度上限的 `sys_json_parse()`；二进制响应（PCM）不再用 `strlen` 算长度。

### Added

- **AI 对话页多了「语音」与「朗读」两个按钮**：语音 = 录音 → 识别 → 当成提问发出去；
  朗读 = 把上一条回答念出来。识别/合成都走用户自己配的云端端点（设备本地没有模型）。
- **调试 shell 新增 `audio [ms]`**：音频硬件探针（枚举 / 有没有数据 / 峰值 / 堆）。

### 待定

- **麦克风采集通路没打通**（真机实测：codec 起来了，但 2 秒录到一个样本都没有）。
  证据与两条假设写在 `docs/ROADMAP_v1.9.0.md` §2。在硬件通之前，
  语音输入会自动降级成文字输入。

---

## [1.8.9] — 2026-10-21

**独立复核（第四轮）剩下的五条。** 纯修 bug + 更正文档（按 `AGENT.md §8.1` 的判据是 **PATCH**）。

### Fixed

- **「page」命令的「首次重绘耗时」测的是个空转。**
  `ui_page_cb` 是**在 LVGL 的定时器回调里**跑的（`ui_event_drain_cb`），
  它里面再调 `lv_timer_handler()` 会被 LVGL 的 `already_running` 重入保护
  直接挡掉 —— 测到的 1~2 µs 是函数进出的开销，跟重绘毫无关系。
  改用 `lv_refr_now(disp)`（不走那个保护）之后，数字才有意义：
  某页首次绘制 226~416 ms（冷，字要重新光栅化），而整屏重画的稳态是 24 ms。
- **`ftstats` 把上限标成「(per font size)」是误导** —— 上限是**所有字号共用**的
  （LVGL 的缓存节点 key 是 文件+样式+渲染模式，没有字号）。
  标签、帮助文本、注释都改了。
- **头文件里「每个字号各留一份位图缓存」「所以按字号分别给」是错的** ——
  LVGL 的 FreeType 根本没有 per-size 上限这个概念，
  `ui_font_mem_set_cache_cnt()` 也做不到按字号给。注释改成「所有字号共用一个上限」。
- **换掉 `font_draw_buf_handlers` 的影响面比注释里写的宽。**
  LVGL 给每个 label 准备的 A8 字形暂存缓冲也走同一组回调
  （`lv_draw_label.c:646`），画完即释放 → **每帧每个 label 一次
  PSRAM 分配/释放**；位图本身也从内部 RAM 换到了 PSRAM，于是混合时掩码
  是从 PSRAM 读的。注释改成如实描述（实测整屏重画 24 ms 里已经算上了）。
  要把两者分开只能改 LVGL 源码（用的是同一组 handler），本轮不动。
- **「PSRAM 满了退回普通堆」这个兜底有前提**：只在
  `CONFIG_HEAP_ABORT_WHEN_ALLOCATION_FAILS` 关闭时成立（本工程是关的）；
  打开它以后 PSRAM 满 = 直接 abort，这条兜底变成死代码。注释里写清楚了。

真机复验：整屏重画稳态 24 ms；页面巡游两遍后内部堆空闲 150 KB、
最大连续块 86 KB、最低水位 109 KB。

---

## [1.8.7] — 2026-10-21

**独立复核（第三轮）查出的两处。** 纯修 bug（按 `AGENT.md §8.1` 的判据是 **PATCH**）。

### Fixed

- **「是不是 FreeType 字体」不该靠读 `font->dsc` 的头几个字节去猜。**
  `ui_font_mem_stats()` 原来把 `font->dsc` 强转成 `lv_freetype_font_dsc_t`
  再看 magic 号来区分字体类型 —— 内置字体时读到的是
  `lv_font_fmt_txt_dsc_t` 的头几个字节，**跨类型读**。
  现在由调用方（`ui_fonts.c`，它知道自己是走的哪条路）直接告诉
  `ui_font_mem_track(font, is_freetype)`，不用猜。
- **同一个字体被包装两次会无限递归。**
  `wrap_font()` 原来只靠 `s_tracked` 的查重挡着（隐式约定）。一旦查重失效，
  `orig_get_glyph_dsc` 就等于包装函数自己 → 递归到栈溢出。
  现在 `wrap_font()` 自己检查（已经是包装过的就直接返回），
  并且 `ui_font_mem_forget_all()` **先把原始回调装回去**再清 bookkeeping ——
  免得留下一个「原始回调就是包装函数」的字体。
  （`ui_fonts_reload()` 里的调用顺序也跟着改了：先 forget、后释放句柄，
  因为装回原始回调时字体还必须活着。）

真机复验：整屏重画稳态 24.2 ms；页面巡游两遍后内部堆空闲 150 KB、
最大连续块 86 KB、最低水位 109 KB。

## [1.8.6] — 2026-10-21

**独立复核（第二轮）查出的两处，外加一处更正。**
纯修 bug + 更正文档（按 `AGENT.md §8.1` 的判据是 **PATCH**）。

### Fixed

- **「画字区间」是布尔量，嵌套时内层的 leave() 会把外层也关掉。**
  区间开着的这段时间里，LVGL 分配的正好是字形缓存的元数据；
  一旦嵌套，内层先关，外层剩下的分配就回到内部堆 —— 正好是这次改动
  想省下的那块。现在改成**计数器**（`ui_lv_mem.c`），嵌套没有这个问题。

### Corrected

- **v1.8.5 把「切页 16~174 ms → 4~6 µs」归因于字形缓存 —— 那个归因是错的。**
  独立复核员指出：切页函数根本不画字，那 4~6 µs 说明那次切的是早就建好的页面。
  A/B 实证（同一串切页动作，只改缓存上限）：

  | 页面 | 缓存 64 | 缓存 512 |
  |---|---|---|
  | todo（第一次进） | 181.6 ms | 170.4 ms |
  | settings（第一次进） | 60.6 ms | 60.7 ms |
  | calendar（第一次进） | 92.9 ms | 93.0 ms |
  | word（第二次进） | 7.4 ms | 7.5 ms |

  两栏几乎一模一样 —— **切页耗时跟字形缓存无关**，慢的是 v1.8.3 引入的
  「页面隐藏时销毁控件、回来时重建」。字形缓存带来的 31 倍提升是真的，
  但它体现在**重画**上（整屏重画 = 滚动一帧：727 ms → 23.5 ms），
  不在切页上。文档（CHANGELOG / AGENT.md / sdkconfig.defaults / ROADMAP）
  已全部更正。**切页慢是下一轮的活**（见 ROADMAP §6.2）。

## [1.8.5] — 2026-10-21

**界面流畅度还回去了。** 这一轮先把「卡」变成数字，再照着数字改。
纯性能修复 + 加测量工具（按 `AGENT.md §8.1` 的判据是 **PATCH**）。

### Fixed

- **字形缓存太小，界面每个字都要重新光栅化。**
  查出来的真相有三层：
  1. LVGL 9 的 FreeType 按**（字体文件, 样式, 渲染模式）**给缓存做 key，
     **没有把字号算进去** —— 四个字号（16/20/28/48 px）**共用同一份位图缓存**。
     所以 `CONFIG_LV_FREETYPE_CACHE_FT_GLYPH_CNT=64` 的真实含义是
     「四个字号加起来 64 个字」，每个字号平均只有 16 个位置，
     而一屏就有 30~40 个汉字 → 缓存永远不够用。
  2. 光栅化一个字要 **10 ms**（FreeType 自己只要 100~200 µs，其余是从 SD 卡读 TTF）；
     缓存上限 64 时同一个字要 45 ms（连字形描述都查不到，每次都重查 TTF）。
  3. 决定手感的是**稳态**：一屏几十个字，缓存装不下的话，**每一帧**都要把
     同样的字重新光栅化一遍。
  现在缓存上限 **64 → 512**（实测整个界面用到 516 个组合、415 个位图），
  并且位图与缓存元数据都搬去了 PSRAM（内部堆腾得出来）。
  **实测：整屏重画（= 滚动一帧）的稳态耗时 727 ms → 23.5 ms，快 31 倍。**

### Added

- **只给 FreeType 一条通往 PSRAM 的路**（不动全局分配阈值）：
  - `components/ui_core/src/ui_font_mem.c` —— 把 LVGL 的 `font_draw_buf_handlers`
    换成显式带 `MALLOC_CAP_SPIRAM` 的 `heap_caps_malloc`，
    **不经过 `malloc()`**，所以 `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL` 一个字没动
    （v1.8.2 试过压它，结果 **TLS 握手失败** `-0x008D`）。
  - `components/ui_core/src/ui_lv_mem.c` —— LVGL 换成 `CONFIG_LV_USE_CUSTOM_MALLOC=y`，
    自己实现分配器：**平时跟 `malloc()` 完全一样**，只有「画字」这一个区间
    （由 FreeType 的 `get_glyph_dsc` / `get_glyph_bitmap` 两个回调包出来）
    改走 PSRAM —— 区间里分配的正好就是字形缓存的元数据。
  - 效果（页面巡游三遍之后）：内部堆最大连续块 **12 KB → 80 KB**，
    空闲 **73 KB → 150 KB**，最低水位 38 KB → 109 KB。
- **三条测速工具**（这一轮的结论全靠它们）：
  - debug shell `bench-screen [repeats]` —— 整屏重画 N 次并打印每次耗时
    （**这就是滚动一帧的代价**，稳态那一栏是决定手感的数）；
  - debug shell `bench <target> <text> [index] [repeats]` ——
    设标签文本 → `lv_refr_now()` 同步重绘 → 打印耗时（µs）；
  - debug shell `ftstats` —— 打印 FreeType 字形缓存的条目数；
  - debug shell `page` —— 现在会打印切页耗时；
  - `tools/page_tour.py`（巡游所有页面并打印堆）、
    `tools/bench_glyphs.py`（串起 `bench-screen`，报滚动一帧的稳态耗时）。
- **调试 shell 的 JSON 解析改用 cJSON**：原来是自己用 `strstr`/`strchr` 抠出
  `"cmd"` 的内容，**不解析转义** —— 标准 JSON 编码器发中文时都会写成
  `\uXXXX`，于是一条中文命令到设备上变成了字面的反斜杠序列。
  （`bench` 那次「30 个汉字只要 3 ms」就是这么来的：它压根没画汉字。）
  GET 形式的 `cmd=` 也补上了 URL 解码。
- **`realloc` 不再把 PSRAM 的块搬回内部堆**：`heap_caps_realloc_base()` 只在
  请求的 caps 与原堆兼容时才原地扩，而 `realloc()` 对 ≤4096 B 的块是要内部
  RAM 的 —— 于是画字区间里从 PSRAM 分配、又被 realloc 的块会被复制回内部堆。
  现在画字区间里的 realloc 用 `MALLOC_CAP_8BIT`（两个堆都满足），块留在原处。
- **字形缓存上限可以在运行时调**：NVS 键 `ft_glyph_cache`（范围 16~4096），
  不用重新编译就能对比。

### Changed

- 内部堆的账变好了：开机后 166 KB / 最大连续块 122 KB → **186 KB / 140 KB**。

---

## [1.8.4] — 2026-10-21

**独立复核员在 v1.8.3 里查出的四个问题，其中一个是越界读。**
纯修 bug 的一轮（按 `AGENT.md §8.1` 的判据是 **PATCH**）。

### Fixed

- **事件载荷被截断后没有结尾的 `\0`**（**越界读**，改动前就有的老 bug）：
  `ui_post_event()` 把载荷截到 256 字节，而**绑定声明的大小**是事件类型自己定的
  （AI 对话的流式文本声明 1024）。处理器只拿到指针，若按 C 字符串处理（`strlen`），
  遇到「正好被截断」的载荷就会**越过载荷读堆** —— 界面上是乱码，最坏是越界。
  现在每个载荷后面都补一个结尾的 `\0`。
- **单词页与日历页的滚动位置没有复原**（本轮引入的用户可见变化）：
  页面容器是可滚动的，销毁内容会让 LVGL 把滚动偏移夹回新内容高度允许的范围，
  重建之后没有复原 → 每次进这两页都回到顶部。已在隐藏时记住偏移、
  回来时按记住的值复原（判据是「跟记住的一样吗」，不是「是不是 0」）。
- **AI 对话页：问过两次同一句话，新问的那条会消失**：
  重建时「设备上刚输入的那条提问」是按**内容**去历史里匹配的，
  会先匹配到**旧**的那条 → 认为「已经在历史里了」→ 把待补的提问清掉，
  而新输入的这条还没进历史 → 重建后没有气泡。
  改成**只与历史里最新的一条用户提问比对**。
- **AI 对话页：同一条回答可能被贴两个气泡**：
  「这条回答是不是已经贴上去了」只跟**最后一个**气泡比；回答之后历史又长了
  （用户趁这一页隐藏时从网页端又问了一轮），最后一个气泡就不是那条回答了 →
  同一条回答被再贴一次。改成**遍历所有气泡**。

### 验证

- `bash tools/build.sh build` → **0 error 0 warning**；
- **巡览所有页面三遍**：不崩，日志里除了「墨墨令牌无效 401」没有别的错误；
  巡览之后内部堆还剩 **118 KB**、最大连续块 22 KB、最低水位 28 KB（没到过 0）；
- 连抓启动日志：SD 一次挂上、FreeType 就绪、`after boot complete` internal 160 KB。

---

## [1.8.3] — 2026-10-21

**页面切换后不再把上一页的控件留在堆里，字形缓存因此能从 32 放回 64。**
纯内存与流畅度的一轮（按 `AGENT.md §8.1` 的判据是 **PATCH**）。

### 为什么

v1.8.2 为了不让「逛一遍页面」把设备撑死，把 FreeType 字形缓存从 256 压到 32 ——
**结果界面明显变卡**：被挤掉的字形每一帧都要重新渲染
（FreeType 每个汉字约 100~200 µs，一屏 30~40 个汉字 → 每帧多几毫秒）。

而这两个毛病是**同一个瓶颈的两面**：内部堆只有 290 KB，
「页面的控件」和「字形位图」都在抢它。实测各页面的控件加起来约 **290 KB** ——
逛一遍所有页面正好把内部堆吃干净。

### 改了什么

- **各页面的控件在隐藏时销毁、回来时重建**（设置页 / 单词页 / 日历页 /
  待办详情页 / AI 对话页 / 天气页）。做法和 v1.8.1 在待办列表上用过的一样：
  把 `create()` 拆成「外壳（只建一次）」+「内容（可重建）」。
  **界面观感、文案、布局一个字都没改** —— 这一轮只改「什么时候创建、什么时候销毁」。
- **字形缓存 32 → 64**（`CONFIG_LV_FREETYPE_CACHE_FT_GLYPH_CNT`）。
  实测这个值是「堆还活着」的上限：

  | 缓存个数 | 巡览三遍之后 | 界面 |
  |---|---|---|
  | 256 | 内部堆 **0 KB**，设备崩 | 流畅 |
  | 128 | 最低水位掉到 **0 KB**，随时可能 panic | 流畅 |
  | **64（本轮选的）** | 最低水位 **31 KB**，最大连续块 23 KB，还剩 114 KB | 比 32 明显顺 |
  | 32（v1.8.2 选的） | 最低水位 54 KB | **明显卡** |

### 验证

- `bash tools/build.sh build` → **0 error 0 warning**；
- **巡览所有页面三遍**：不崩，日志里除了「墨墨令牌无效 401」没有别的错误
  （30 次页面销毁+重建，LVGL 没有报过一次空指针）；
- 巡览之后内部堆还剩 **114 KB**、最大连续块 **23 KB**，最低水位 31 KB（没到过 0）。

### 已知未解决

- **界面还没完全回到 v1.8.1 之前的流畅度**：缓存 64 仍会漏掉一部分字形。
  要彻底解决得让**字形位图单独走 PSRAM**。
  试过把全局的 `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL` 压到 128（让位图落 PSRAM），
  结果 **TLS 握手直接失败**（`mbedtls_ssl_handshake returned -0x008D`）——
  所以这条路留给下一轮：**只给 FreeType 一条通往 PSRAM 的路，不动全局分配阈值**。
- **字库仍然依赖 SD 卡**（v1.8.2 的遗留项）。

---

## [1.8.2] — 2026-10-21

**修两个会让设备「用着用着就出问题」的毛病：逛一遍页面会把内存吃光然后崩掉，
SD 卡偶尔挂不上会让中文变成方块。**
纯内存与健壮性的一轮（按 `AGENT.md §8.1` 的判据是 **PATCH**）：
存储格式、HTTP API、NVS 键语义都没变，也没有新功能或新页面。

### Fixed

- **逛一遍所有页面会把内部堆吃光，设备崩掉**（这一条最严重）：
  实测「自动巡览所有页面各三遍」，内部堆从 290 KB 一路掉到 **0 KB**
  （最大连续块 0 KB），然后 Guru Meditation。
  根因是 **LVGL 的 FreeType 字形缓存**：缓存里装的是**每一个用过的汉字的位图**
  （28 px 约 784 B，48 px 约 2.3 KB），而 LVGL 用的是 C 库的 malloc
  （`CONFIG_LV_USE_CLIB_MALLOC=y`），这些位图全落在内部堆里
  （≤4096 B 的分配优先内部，见 `AGENT.md §9.0.3`）。
  把 `CONFIG_LV_FREETYPE_CACHE_FT_GLYPH_CNT` 从 256 压到 **32**：

  | 缓存个数 | 巡览三遍之后 |
  |---|---|
  | 256（默认） | **0 KB，设备崩掉** |
  | 64 | 54~64 KB，最大连续块 5~17 KB |
  | **32** | **76~88 KB，最大连续块 22~35 KB**（过了 PHY 需要的 ~30 KB） |

  代价是被挤掉的字形要重新渲染（FreeType 每个汉字约 100~200 µs，
  一屏 30~40 个汉字 → 每帧多几毫秒，滚动略慢但不掉帧）。
  顺带把开机时的堆也养好了：`after boot complete` 的 largest 从 108 KB → **128 KB**。

- **SD 卡偶尔挂不上 → 满屏方块**：中文字库（`fonts/ui_cjk.ttf`，1.25 MB）在卡上，
  挂载失败 → FreeType 用不了 → 退回内嵌的 GB2312 一级子集（~2500 字）→
  **生僻字变成方块**。实测 312 次开机里有 2 次 `SD card not available (ESP_ERR_TIMEOUT)`，
  这两次开机用户看到的就是满屏方块。
  现在挂载会**重试 3 次**（间隔 500 ms）——
  IDF 在挂载失败时会把 SDMMC host 反初始化，所以重试是安全的。
  连抓 4 次开机：SD 每次都一次挂上，FreeType 就绪，无方块。

### 验证

- `bash tools/build.sh build` → **0 error 0 warning**；
- 连抓 4 次启动日志：SD 一次挂上、FreeType 就绪、无 abort / 栈溢出；
  `after boot complete` internal **172~173 KB** / largest **128 KB**；
- 巡览实验（临时加在 app_main.c 里的「自动巡览所有页面」任务，**未提交**）：
  256 → 崩；32 → 三遍跑完还剩 76~88 KB。

### 已知未解决

- **字库仍然依赖 SD 卡**。重试只是把「偶发」变成「几乎不发生」，
  真正稳的做法是**把字库复制一份到内部 flash**，让文字渲染彻底不依赖卡
  （内部 LittleFS 分区 2 MB，现在只用了 120 KB，放得下 1.25 MB 的字库）。
- 巡览三遍之后的稳态最大连续块 22~35 KB，仍在 PHY 需要的 ~30 KB 上下浮动。
  剩下的来源是**各页面常驻的对象**（设置页 182 个、单词页、日历页）——
  按待办列表那套办法（页面隐藏时销毁）处理即可。

---

## [1.8.1] — 2026-10-21

**把内部堆的「最大连续块」拉回来：16 KB → 27 KB，WiFi 扫描页那 1.9 KB → 21 KB。**
纯内存与碎片的一轮（按 `AGENT.md §8.1` 的判据是 **PATCH**）：
存储格式、HTTP API、NVS 键语义都没变，也没有新功能或新页面。

### 为什么是这件事

WiFi PHY 重新使能需要一大块**连续**的内部 RAM（`AGENT.md §9.0.3`）。
翻历史崩溃日志发现真实机制比想象的更狠：

```
# build/w1.log（历史崩溃）
I (5929) TH:heap: after calendar_service internal 106 KB (largest 60 KB)
ESP_ERROR_CHECK failed: esp_err_t 0x101 (ESP_ERR_NO_MEM)
  func: ets_timer_setfn
  expression: esp_timer_create(...)
```

**当时最大连续块有 60 KB，照样 abort** —— 因为 `esp_phy_enable()` **先**分配射频缓冲
（把最大的连续块吃掉），**然后**才去建那个 100 字节的 PLL 跟踪定时器，这时堆已经碎了。
所以判据是「最大连续块」，总空闲量再多也没用。

而 v1.8.0 之后的稳态是：**总空闲 103 KB，最大连续块只有 16 KB**；
打开 WiFi 扫描页（扫到 24 个 AP）更掉到 **1.9 KB** —— 任何 2 KB 以上的分配都会失败。

### 用户可见的变化

| 变化 | 说明 |
|---|---|
| **WiFi 扫描页** | 扫到 24 个 AP 时**只建视口内的几行**（上下各留 1 行缓冲），滚到哪里建到哪里。列表的总高、滚动条长度、每一行的位置、点哪一行连哪个 SSID —— **与改动前逐像素一致** |
| **待办列表** | 页面被切走时把行控件销毁（这一页最大的一批对象），回来时重建。滚动位置**记住并精确复原** |
| **AI 对话卡片** | 「有没有配 API Key」改成内存里的一个布尔量，首页每 5 秒不再读一次 NVS（读 NVS 会和网页端的写抢分区锁，把 UI 冻住） |
| **待机动画** | 每 33 ms 无条件重写的 32 个属性改成「值没变就跳过」（原来约 970 次/秒的无效写） |
| **状态栏时钟** | 进待机时暂停 1 Hz 时钟定时器，不再每秒往一个隐藏的标签里写 |

### 内存（真机实测，同一块板）

| | 改之前 | 改之后 |
|---|---|---|
| 稳态 internal free | 103 KB | 103 KB |
| **稳态 internal largest** | **16 KB** | **27 KB** |
| **WiFi 扫描页（24 个 AP）largest** | **1.9 KB** | **21 KB** |
| WiFi 扫描页的控件数 | 186（整屏口径） | 122（整屏口径），窗口内只有 8~9 行 |
| `after boot complete` largest | 108 KB | 108 KB |

### Fixed

- **待办列表的滚动位置没有真正复原**（独立复核员查出来的）：
  行控件被销毁后列表内容塌成两个占位对象，LVGL 会在下一次布局时把滚动位置
  **夹**到剩余内容允许的最大值；而复原的判据写的是「当前值是不是 0」，
  夹断后的值不是 0 → 直接返回 → 位置根本没复原。
  改成「跟记住的值一样吗」，并在 `on_hide` 里停掉惯性滚动动画（否则记住的是动画中途的值）。
  **这条路径需要人在触摸屏上确认一次**（点开一条待办 → 从详情页返回，列表位置不变）。
- **调试 shell 能把 AI Key 读回来**：新增的 `cfg get` 会把任何键的值打出来，
  而 AI Key 是不能读回来的（需求 8.8）。现在 `cfg get ai_api_key` 只回答
  「设了没有」，`cfg set ai_api_key` 走 `ai_service_set_api_key()`
  （绕开服务直接写 NVS 会让新加的缓存标志失同步）。

### 验证

- `bash tools/build.sh build` → **0 error 0 warning**；
- **已烧到真机（COM34）**：连抓 3 次启动日志，无 abort / 栈溢出；
  开机 3505~3846 ms，`after boot complete` internal 151 KB / largest 108 KB；
- **WiFi 扫描页的窗口化逐条验过**：
  - 扫到 24 个 AP → 窗口内 8~9 行，控件数从 186 降到 122；
  - 滑动 700 px → 窗口跟着走（行内容换成了更靠后的 AP）；
  - 滑到底 → 列表总高不变（滚动停在最后一个 AP），内容高度与「全部建出来」时一致；
  - **滑到底之后点最后一行 → 「连接到 ECUT-STUD」**（就是扫描结果里的最后一个），
    说明窗口挪动后点击回调拿到的仍是正确的那个 AP；
- **待办列表**：反复进出 38 次，稳态最大连续块**稳定在 27 KB 不再下降**；
- 两个方向各由一名独立复核员按规格逐条核对，**发现 1 个 high 并已修掉**；
  「WiFi 扫描页」那个方向的复核员长时间无输出（provider 网络错误），
  改由主控人工复核 + 真机逐条验证。

### 顺带加的两个调试命令

- `slider <target> <value>`：把滑块拨到某个值（并**手动补发** `LV_EVENT_VALUE_CHANGED`，
  因为 LVGL 9.5 的 `lv_slider_set_value()` 自己不发这个事件）。
- `scroll <target> <dy>`：滚动一个可滚动对象 —— 用来验证「窗口跟着滚动走」，
  这是光看控件树看不出来的。

### 已知未解决 / 需要人验证

- **待办列表滚动位置的精确复原**需要人在触摸屏上确认一次（见上）。
- 稳态最大连续块 **27 KB 仍低于 PHY 需要的 ~30 KB**（历史崩溃的门槛是 33 KB）。
  剩下的缺口在「逛过所有页面之后」—— 设置页（182 个对象）和单词页的对象
  也一样是常驻的，下一轮按待办列表的办法处理。
- 本轮的测量是在**设备还能连上本机热点**的时候做的；后来工作环境换到了
  校园网（设备与本机被分到不同网段），最后几项测量改用串口日志完成。

---

## [1.8.0] — 2026-10-20

**开机从 6.55 秒降到 3.4 秒、内部 RAM 的最大连续块从 12 KB 拉到 108 KB、
三处「点一下就卡住界面」的回调 bug 修掉。**
纯性能与可靠性的一轮：**不改任何 HTTP 协议、存储格式、NVS 键语义与界面观感**。

### 开机时间：6.55 s → 3.34~3.76 s（连抓 4 次）

| 步骤 | 改之前 | 改之后 |
|---|---|---|
| `boot complete` | 6552 ms | **3338 / 3525 / 3764 ms** |

省下来的 3 秒是**开机末尾那段「为了让用户看清启动日志而硬等的 3 秒」**：
它前面的 `run_modules(false)` 早就把所有模块跑完了，这 3 s 什么也没等，
用户看到的是一屏一动不动的日志（占开机时间的 46%）。
现在改成**有上限的条件等待**——等最后一条启动日志真的显示出来了就切首页，
最多等 1 秒，超时也照样切。启动日志照旧滚到底，一行不少。

### 内部 RAM：最大连续块 12 KB → 108 KB

| | v1.6.0 | v1.7.0 | **v1.8.0** |
|---|---|---|---|
| `after boot complete` internal | 55 KB | 58~72 KB | **152 KB** |
| `after boot complete` largest | 12 KB | 12~28 KB | **108 KB** |
| WiFi 驱动吃掉的内部 DRAM | 138 KB | 138 KB | **~119 KB** |
| 项目静态数组占内部 DRAM | 25.4 KB | 25.4 KB | **8.1 KB** |

两块肉：

- **WiFi 静态收发缓冲 16 → 10**（释放约 19 KB 内部 DRAM）。
  esp32s31 的 WiFi 适配层把静态队列和所有 DMA 缓冲**硬钉在内部 RAM**，
  所以 `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP` 在这些缓冲上完全无效；
  每个缓冲约 1.6 KB，16→10 就是 19 KB。
- **10 个项目静态数组搬进 PSRAM**（`EXT_RAM_BSS_ATTR`，释放约 17.3 KB）。
  工程早就打开了 `CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY=y`，
  但全项目 `EXT_RAM_BSS_ATTR` 一次都没用过。这些数组就在 `.dram0.bss` 里、
  紧贴 `_heap_start` 之前 —— 挪走 1 字节就等于把内部堆的起始地址往下挪 1 字节。
  `.dram0.bss` 从 **41,328 B 缩到 23,632 B**，`_heap_start` 相应下移。

**为什么这是头号目标**：WiFi PHY 重新使能需要约 **30 KB 连续**的内部块，
拿不到就 `ESP_ERROR_CHECK` abort 重启（AGENT.md §9.0.3，历史日志里复现过两次）。
现在开机后有 108 KB，扫描实测**没有再 abort**。

### 一次只跑一个 HTTPS（`-0x008D` 归零）

真机日志里反复出现这一条：

```
E esp-tls-mbedtls: mbedtls_ssl_setup returned -0x008D
```

`-0x008D` = -141 = **`PSA_ERROR_INSUFFICIENT_MEMORY`** ——
**不是证书问题、不是 DNS 问题，是分配 TLS 会话内存失败**。
病因：地址刚到的那一刻，天气、墨墨同步、云端队列三个 HTTPS 同时握手，
mbedTLS 的会话缓冲（每个方向 16 KB）加上握手状态，内部堆的连续块不够。

现在加了一把**共享的网络锁**（`sys_net_lock()`）：所有出网的请求持锁发，
一次只跑一个握手。锁是递归的、等待有上限（20 s）、持锁期间只准发请求。
**实测：连抓 4 次启动，`-0x008D` 从每开机 1~2 次变成 0 次。**

### Fixed

- **点时区按钮会把设备卡死**（v1.6.0 就有的老 bug，本轮上机时查出来的）：
  `tz_apply_task()` 是「一次性任务」，但它**忘了 `vTaskDelete(NULL)`** ——
  FreeRTOS 的任务函数不能直接返回（返回等于「任务结束了但栈还没还回去」，
  调度器会踩到一块已经失效的栈）。真机表现：点一下时区按钮，网页就连不上、
  串口不出字，只能复位。已补上收尾。
- **天气页「重新定位」按钮点下去界面冻住最多 12 秒**：它在 LVGL 事件回调里
  同步跑了一次完整 HTTPS（DNS + TLS + 请求）。改成异步入口
  （`weather_detect_location_async()`，v1.5.0 就有了但 UI 侧一次都没用过），
  结果通过已有的 `WEATHER_EVENT_UPDATED` 事件回来，界面全程可交互。
  「已定位到 …」那句提示改成跟着这次定位走，不被 900 秒的周期刷新冒领。
- **设置页三个滑块每拖一步就擦一次 flash**：回调里直接 `nvs_commit`，
  一次拖动最多约 100 次提交，写期间 UI 整个停住（用户看到「拖不动」）。
  改成回调只改内存、**停手 600 ms 后**由一次性任务去写 NVS
  （照抄同文件里时区按钮早就做对的那个写法）。
  **落盘失败现在会被发现**：写失败会把对应的键重新标脏、下一拍重试，
  并给用户一句提示 —— 以前写失败是**静默丢值**（亮度立刻生效了，
  但那是内存里的值，下次开机又回到旧的）。
- **待办列表一帧建 240 个 LVGL 控件，而且返回值一个都没检查**：
  分配失败就是空指针解引用。改成**只渲染视口内的行**（滚动时按需补建），
  每个控件的返回值都检查。可见内容（行数、顺序、文案、颜色、到期日、
  同步徽标、勾选框、删除按钮）**一项都没变**。
- **页面第一次打开被渲染两遍**：`create()` 里取一次数、`on_show()` 又取一次
  （首页那次还要重跑 833 条进度的遍历 + 一次 NVS 读）。改成只取一次。
- **墨墨同步改由「拿到 IP」触发**：以前开机无条件发一次，早 486 ms 没有 IP，
  注定失败。现在订阅 WiFi 事件，地址到了才同步。
- **日历的 SNTP 启动得太早**：判据用的是「关联上了」而不是「拿到地址」，
  第一包 NTP 查询根本发不出去 —— 实测开机后 **32 秒**设备时钟才可信。
  改成等地址，现在 **5.4 秒**就同步上了。

### 验证

- `bash tools/build.sh build` → **0 error 0 warning**；
- **已烧到真机（COM34），连抓 4 次启动日志**：无 abort / panic / 栈溢出，
  无 `-0x008D`，天气每次都刷出来；
- **WiFi 扫描实测通过**（会重新使能 PHY，最容易 abort 的那条路径），
  扫出多个 AP，设备无异常；
- **滑块的去抖落盘实测通过**：把亮度滑块改成 33 → 停手 → 重启，
  设置页里仍然是 33（值真的进了 NVS）；
- **时区按钮实测通过**（修好 `vTaskDelete` 之后）：点一下设备不再卡死，
  `cfg get tz` 读得到 CST-8；
- 两个方向各由一名独立复核员按规格逐条核对，
  复核发现的「落盘失败会静默丢值」已修；
- 「天气定位与校时」这个方向的实现员长时间无输出，改由主控手工完成。

### 顺带加的一个调试命令

板载调试 shell 多了一条 `slider <target> <value>`：把滑块拨到某个值
（并**真的发一次 `LV_EVENT_VALUE_CHANGED`**，跟手指的效果一样）。

为什么需要它：LVGL 的滑块**只有按下去才会改值**（按压处理程序从输入设备
读指针坐标），所以 shell 的 `click` 对滑块无效 —— 而设置页的三个滑块
恰好是「带去抖落盘」的那条链，没有它就只能靠人用手拖才能验证。
（LVGL 9.5 的 `lv_slider_set_value()` 也不发 `VALUE_CHANGED`，
只有按压路径才发 —— 命令里是手动补发这个事件的。）

### 已知未解决

- **WiFi 扫描页本身就吃约 50 KB 内部 RAM**（每个 AP 一行、每行四个控件，
  十几个 AP 就是上百个对象），扫完之后的内部最大连续块会掉到 12 KB。
  这是 PHY 那 30 KB 需求剩下的最后一块缺口 —— 治法跟待办列表一样：
  只渲染视口内的行。下一轮做。

---

## [1.7.0] — 2026-10-20

**开机少等 0.4 秒、待办开机不再白写一次 flash、词库改成后台加载、
天气与墨墨不再在还没有 IP 时白跑一轮握手。**
纯性能与可靠性的一轮：**不改任何 HTTP 协议、存储格式、NVS 键语义与界面观感**。

### 用户可见的变化

| 变化 | 说明 |
|---|---|
| 开机更快 | `boot complete` 从 **6.55 s → 6.10~6.30 s**（真机连抓 5 次）。开机末尾那次「把清单原样写回去」没有了（省 ~500 ms），词库的 343 ms 解析挪到后台（开机不等它） |
| 天气开机就能用 | 以前开机那一次请求必然失败（还没 IP，DNS 都解析不出来），然后要等 **900 秒**的周期定时器才有机会再试。现在等到有地址再发；地址来得慢还有「地址到了补一次」的机制 |
| 墨墨不再白烧一次握手 | 以前开机无条件发一次同步，注定失败（早 486 ms 没有 IP），实测白付 **7.7 秒**电台时间换一个 401。现在先等地址；令牌被拒（401）**不再重试**，等用户换令牌 |
| 单词页 | 词库还在加载时，页面显示「词库加载中…」而不是「今天没有单词」；接口返回明确的「还没好」而不是空列表 |

### Fixed

- **待办开机时不再把刚读进来的清单原样写回去**（真机实测这一步约 500 ms）：
  LittleFS 的第一次写要擦块、要分配，读进来又原样写回去是白等半秒 + 白磨一次 flash。
  **但**有一处必须落盘：从 SD 卡读到的那份要**提升**到片内缓存 ——
  否则拔卡之后设备会退回片内那份旧清单，看起来「变回旧版」。
  （这一条是独立复核员查出来的，我第一版改错了。）
- **待办清单的 `take_root` 判定与存储层的契约对不上**：存储层的注释还写着
  「选中的那一份会被写回片内」，与新语义相反，已一并改正。
- **天气「还没有地址」的判据是错的**：`sys_status.wifi_ip` 在没拿到地址时是
  `"0.0.0.0"`（不是空串），所以「非空即有网」的判据恒为真 ——
  新加的「等 IP 再发请求」那段代码其实是**死代码**，一次都没进过。
  判据已改成和 `word_service` 同一套（非空 **且** 不等于 `"0.0.0.0"`）。
- **同步路径的等待预算被撑破**：等网最多 6 s + 一次 HTTP 12 s > 同步路径的 20 s，
  接口会从「回 200 + 缓存读数」变成「回 503」。等网上限压到 6 s，
  并且「没有地址」直接按离线处理（不再发起注定失败的 DNS + 连接）。
- **墨墨同步失败后 3 分钟内网页「立即同步」一直被拒**：退避睡眠占着
  「一次只允许一个同步」的名额，而且那段时间还占着 6 KB 内部任务栈。
  现在退避由一次性定时器驱动（worker 立刻退出，栈立刻还回内部堆），
  名额只在**真的在电线上**的时候才占。
- **启动日志偶发重复行**：环形缓冲里「已认领但尚未发布」的那一行会让追加分支
  半途退出，已经追加进去的那几行却留在了缓冲里，下一拍又追加一遍。
  现在改成回滚重来。
- **「云端队列任务栈 4 KB」把板子搞崩了**（真机实测）：
  `***ERROR*** A stack overflow in task th_word_cq has been detected.`
  这个任务要跑一次完整的 TLS 握手，4 KB 不够（实测用了 4184 B）。
  已改回 6144 —— 现在每次跑完都会打印栈水位（`cloud queue worker: 1960 stack
  item(s) never used`），下次要调就有据可依。

### 内存

- 词库解析、待办写盘、文件读取缓冲都改成**优先落 PSRAM**：
  `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=4096` 意味着 ≤4096 B 的普通分配一律先进内部堆，
  而内部堆恰恰是这块板子最紧的资源（WiFi PHY 重新使能需要约 30 KB **连续**块）。
- `th_word_cq`（云端队列）之外，词库加载任务改成**一次性任务**（干完自己删），
  跑完打印栈水位。
- 开机后内部 RAM 最大连续块：基线 **12 KB** → 现在 **15~28 KB**（视 WiFi 连接时机）；
  在 WiFi 尚未连上时实测到 **82 KB**。

### 验证

- `bash tools/build.sh build` → **0 error 0 warning**（注意：**别信工作流里那个构建闸门**，
  它会「exit 0」但根本没重新链接，详见 AGENT.md §9.0.6）。
- **已烧到真机（COM34），连抓 5 次启动日志**：无 abort / panic / 栈溢出。
- 逐条复核：6 个方向各由一名独立复核员按规格核对，发现 6 个问题并全部修掉；
  其中「单词服务」「存储层」两个方向的复核员长时间无输出，改由主控人工复核
  （分配/释放配对、后台任务竞态、双槽落盘协议）。

### 已知未解决（记在 v1.8.0 的施工规格里）

- **并发 TLS 握手会因内存不足而失败**：真机日志里
  `esp-tls-mbedtls: mbedtls_ssl_setup returned -0x008D`，
  `-0x008D` 就是 `PSA_ERROR_INSUFFICIENT_MEMORY`（= -141）。
  开机后地址刚到时，天气、墨墨同步、云端队列三个 HTTPS 同时握手，
  内部堆的连续块不够，其中一两个握手会分配失败。
  治法是**把内部 RAM 腾出来**（WiFi 静态缓冲 16→10、项目静态数组搬 PSRAM），
  而不是加重试 —— 见 `docs/ROADMAP_v1.8.0.md` §1。
- 开机末尾仍有 **3 秒死等**（`app_main.c` 的 `vTaskDelay(3000)`，纯粹留给用户看启动日志），
  占开机时间的 46%。

---

## [1.6.0] — 2026-10-20

**首页变仪表盘、日历页头部瘦身、设置页补上 AI 与单词选项。**
纯 UI 与功能组织的一轮：**不改任何 HTTP 协议、存储格式与 NVS 键语义**。

### 用户可见的变化

| 页面 | 变化 |
|---|---|
| **首页** | 抬头（问候 + 时钟 + 摘要）压到 **62 px**；新增**三张等宽状态卡**——**AI 对话 / 单词 / 日历**——同一行、同一高度、同一套视觉，点整张卡进对应页面；磁贴从 6 个减到 4 个（单词与日历已有卡片当入口，不再给两个磁贴） |
| **日历页** | 头部重做成**一行三段**：返回 · 大时间（48 px）· 「日历 · 10 月 20 日 星期二 / 本月 N 项到期」· 回到今天 / 校时；底部那条行动条并进头部，省下的 44 px 给网格；日期格子从 **30 px 高变成 40 px**；选中日详情区常驻在网格下方（可列出当天待办），不再与行动条互换位置 |
| **设置页** | 新增**「AI 对话」卡片**（Key 状态 / 模型选择 / 保留轮数 ± / 系统提示词摘要 / 清空对话）；「单词」卡片补上当前词书、云端词库开关（切换前确认）、学习概览；「时间与时区」补一行时区与校时状态；「设备信息」从一整块文本改成**两列键值网格**；六张卡标题统一字体与颜色 |

### Fixed

- **日历页的时钟标签被裁**（真缺陷）：24 px 的固定高度标签里塞两行文字（时间 + 日期），
  第二行必然被裁。改成每个标签高度自适应，日期移到中列。
- **日历网格空着的第 6 行白吃高度**：LVGL 的 FR 轨道把剩余高度平均分给**所有** FR 行，
  空行也照样分一份。固定 6 行时，5 行的月份（大部分月份）白白丢掉 1/6 的高度，
  日期格子只有 30 px 高 —— 改成按这个月的周行数重算轨道（`cal_grid_rows()`）。
- **首页放不下一屏**：加了三张卡之后内容 466 px > 可视 435 px，磁贴整行落到折叠线以下。
  收紧后（抬头并行、今日待办最多 2 条、状态卡去掉第三行）磁贴底边落在 475 px，一屏可见。
- **单词卡的「今日 14 / 10」是个看着像错数字的显示**：`due` 是**该复习**的条数、
  `daily` 是**每日新词**目标，两个不是一个口径。改成「待复习 N 项」。
- **ai_service 少了系统提示词的 getter**：设备端设置页要显示它，补上
  `ai_service_get_system_prompt()`。

### 内存

- 本轮 UI 改造**净增约 2 KB 内部 RAM**（逐模块对比 v1.5.0 的 `TH:heap` 读数）。
- 顺带查清了一件之前说不清的事：开机后内部 RAM 看着比 v1.5.0 少 11 KB、最大连续块从
  34 KB 掉到 12 KB，**这不是 UI 的锅** —— 那 11 KB 是 `th_word_cq`（墨墨云端词队列线程）
  的 **6 KB 栈 + 队列缓冲**，而且**只有联网时才会出现**（v1.5.0 那次抓日志时设备没连上网，
  队列压根没建）。FreeRTOS 的任务栈只能来自内部 RAM，所以这条路的代价躲不掉。
  已记进 `docs/ROADMAP_v1.6.0.md` 的下一轮清单。

### 验证

- `bash tools/build.sh build` → **0 error 0 warning**。
- **已烧到真机（COM34）**，开机无 abort / panic / 断言。
- 布局用**板载调试 shell 的 `widgets`**（打印控件树，带坐标与尺寸）逐页量过：
  首页磁贴底边 475 px（可视 480）、日历页整页 59…466 px 全在可视区内、
  设置页六张卡依次排开并可滚动。数字都记在 `components/ui_pages/README.md` 里。
- ⚠️ **目视验收还没做**：这是纯视觉改动，屏幕上的观感需要人看过才算完。

---

## [1.5.0] — 2026-10-20

**「待办清单」补成一条真正能用的主线：设备端看得到截止与优先级、能筛选、能撤销误删；
网页端能批量、能排序、能导出导入；落盘不再在点按的瞬间同步写卡；坏文件不再能让设备开机就崩。**

> 本轮不是「加功能」，是先把工程做了一次**六方向并行体检**（69 条问题，其中 13 条高危经独立复核**全部成立**），
> 再按性价比敲定范围施工。施工规格见 `docs/ROADMAP_v1.5.0.md`（含每条目的验收标准与全局硬约束）。
>
> **HTTP 契约**：新增 3 条路由、鉴权范围扩大（只读接口开始要 token）——见下方「行为变更」。

### 起因（用户原话）

> 完善这个 to do 列表功能，优化并升级 ui 以及其他功能，优化性能。

### 行为变更（不兼容，需要留意）

| 变更 | 说明 |
|---|---|
| **鉴权模型收敛成两档** | **没设令牌** → 局域网默认不校验（所有路由都通）；**设了令牌** → **所有路由都要带 `X-Auth-Token`，包括 GET**。此前是「写方法要令牌、读方法不要」——也就是**开了鉴权，待办清单和 AI 对话记录仍然是公开可读的**，而网页一直告诉用户相反的话。网页「连接设置」新增「让设备用这个令牌」「关闭设备鉴权」两个按钮（此前网页**无法**设置第一个令牌） |
| **落盘时机变了** | 待办的增删改**不再同步写卡**，改成去抖后台落盘（安静期 400 ms）。需要立刻落盘的入口（导入后、网页端改完、关机前）走 `todo_save()` |
| **新增 3 条路由** | `POST /api/v1/todos/ack`、`GET /api/v1/todos/export`、`POST /api/v1/todos/import` |
| **待办固定存片内** | 待办清单改存片内 LittleFS（不再跟着「存储根」跑），插拔 SD 卡不再让待办看起来凭空消失；首次启动会自动把 SD 上的旧清单迁移过来 |

### 必修 bug（本轮修掉的，都是已独立复核确认的）

| # | 位置 | 问题 | 怎么修的 |
|---|---|---|---|
| 1 | `todo_manager.c` | **设备端点一下复选框，就同步重写整份 `todos.json`**——LVGL 回调里做 SD/flash 写（违反流畅度铁律一），而 `todo_save()` 抢 `s_io_lock` 用的是 `portMAX_DELAY`，httpd 任务正在写卡时，LVGL 任务会**持着适配器锁无限期等** | 改成去抖后台落盘（`todo_mark_dirty()` + `th_todo_save` 线程，400 ms 安静期）；写锁等待上限 3 s，超时返回 `ESP_ERR_TIMEOUT` |
| 2 | `storage_manager.c` | **落盘不是原子的**：先 `remove(目标)` 再 `rename(tmp→目标)`，两步之间掉电，上一份有效清单和新临时文件**一起消失**。README 宣称的「原子写」当时并不成立 | 改成**双槽协议**：`X.new` → `X` 改名 `X.bak` → `X.new` 改名 `X`；启动时 `storage_recover_tree()` 把残留的 `.new`/`.bak` 收敛回来。（关键约束：FatFs 的 `f_rename()` 目标存在时返回 `FR_EXIST` 而不是覆盖，所以**不能**简单删掉 `remove()`） |
| 3 | `todo_manager.c` / 全工程 | **畸形 JSON 会爆栈**：`cJSON_Parse` 每层递归 96 字节（objdump 实测），cJSON 自带上限 1000 层 → 最坏 96 KB 栈，而开机主任务只有 12 KB。`todos.json` 是用户能直接编辑的文件，**一个坏文件就能让设备每次开机都崩** | 新增 `sys_json_parse(json, max_depth)`：解析前先扫文本统计嵌套深度，超限直接拒绝；所有解析外部输入的地方都改用它（待办/词库/墨墨/AI/网页推送） |
| 4 | `word_service_http.c` | `GET /api/v1/words/history` 把**栈上局部变量的地址**交给异步 worker，handler 返回后 worker 再解引用 → use-after-return，接口行为随机 | 参数改成按值复制进 worker 自己的结构体 |
| 5 | `word_service.c` | 云端独占词评分时，写进学习记录的是队列里**第一个**云端词的拼写，不是用户刚评的那张卡 → 设备端学习记录全错 | 把「刚评的那张卡的拼写」显式传进记录函数 |
| 6 | `ai_service.c` | AI 对话历史用静态数组占 **24.4 KB 常驻内部 DRAM**（开机后 66 KB 内部 RAM 余量的 37%），而 AI 只是可选的 P2 功能 | 改成按需分配到 PSRAM；8 KB 的 `th_ai` 任务改成按需创建 |
| 7 | `ai_service_http.c` | `POST /api/v1/ai/chat` 与 `/chat/stream` 在唯一的 httpd 任务里跑完整轮请求（超时上限 **45 s**），期间设备任何 TCP 连接都建不上；对话存档还在 httpd 任务里写 SD 卡 | 照 `sync_server.c` 的 SSE 模式改异步（`httpd_req_async_handler_begin()` + 自有任务 + `httpd_req_async_handler_complete()`），对外报文格式不变 |
| 8 | `weather_service_http.c` | `POST /api/v1/weather/locate` 同步跑最长 12 s 的 HTTPS 定位，整台设备的 HTTP 全程不可用；设备端的 `city_clicked_cb()` 还会把 UI 冻 12 s | 同样改成异步（请求-响应式，不是流式） |
| 9 | `sync_server.c` | 「即使读操作也强制鉴权」的名单**从未生效**，任何 GET 都不校验令牌 | 让名单真正生效：路由器在路由被标记时对 GET 也调鉴权钩子；`GET /api/v1/todos*` 与 `GET /api/v1/ai/history` 被标记 |
| 10 | `todo_manager.c` | 设备端改过的待办**永远停在「待同步」**，除非用户去网页手动点「标记已同步」——与 FR2「联网后自动同步」相悖 | 新增 `POST /api/v1/todos/ack`：客户端收到推送并把数据吃进本地列表后回执，设备据此标记这几条 |
| 11 | `todo_manager.c` | 导入时 priority 不夹取（可造出比「紧急」更高的优先级）、可造出**重复 id**（之后更新/删除会作用到错的条目）、标题按字节截断会把 UTF-8 **切成半截** | 统一夹取；导入时 id 去重；新增 UTF-8 安全截断 |
| 12 | `page_todo.c` | 删除按钮**一按即永久删除**，无确认无撤销，误触即丢数据 | 新增 `ui_dialog_confirm()`（取消 + 危险色确认），删除前必须确认 |
| 13 | `todo_manager_http.c` | 每次 HTTP 写操作把整份清单**写盘两遍**（`todo_add()` 一次、`todo_mark_synced()` 一次），httpd 是单任务，其它请求被整段堵住 | 两次变更合并成一次去抖写盘 |
| 14 | `todo_manager.c` / `Kconfig` | `CONFIG_TODOHELPER_TODO_BACKUP_KEEP` 是个**死配置**（没有任何代码读它），清单只有一份副本 | 导出/导入通道（`/api/v1/todos/export` `/import`）+ 存储层通用 `.bak` 兜底；Kconfig 的说明同步更正 |
| 15 | `idle_face.c` | 待机动画的 30 Hz 定时器**创建后永不暂停**：第一次进过待机后，即使回到别的页面，LVGL 任务仍被每秒唤醒 30 次去更新**隐藏对象** | 不在待机时暂停定时器，回到待机再恢复（对表情连续性做了保护） |
| 16 | `weather_service.c` | 天气响应缓冲首分配 2048 B 落内部 RAM，再用 `realloc` 长到 16 KB——`realloc` 复用内部堆，**不会自动搬到 PSRAM** | 改用 `heap_caps_malloc_prefer(..., SPIRAM, DEFAULT)` |
| 17 | `sync_server.c` | 令牌每个请求都从 NVS 重读（两遍 `nvs_get_str` + 全局配置锁） | 令牌缓存到内存，设置时刷新；令牌**不写日志** |
| 18 | `sync_server.c` | `s_sse_clients` 计数在 httpd 任务与 SSE 任务之间**无锁**读改写，丢一次更新后设备会丢弃所有推送事件，而网页仍显示「推送中」 | 加互斥量（临界区极短） |
| 19 | `word_service.c` | `review_log.jsonl` 追加失败时**那一行已经被出队**，永久丢失；掉电撕裂的半行会与下一次追加粘成一行 | 失败时把行放回队列；追加前先检查文件尾是否完整 |
| 20 | `maimemo_http.c` | `POST /api/v1/maimemo/advance` 每次成功调用**泄漏**一份 job 与其中的拼写字符串 | worker 结束时释放 |
| 21 | `maimemo_client.c` | 释义缓存命中条件写错：有助记但释义为空时永远不命中 → 每次翻卡重跑 4 次 HTTPS 往返并整文件重写 `enrich.json` | 修正命中条件 |
| 22 | `ai_service.c` | `DELETE /api/v1/ai/history` 只清内存、**不删磁盘文件**，重启后对话又回来 | 一并删除磁盘上的存档 |
| 23 | `ui_core.c` | 事件分发**不检查目标页是否可见**：用户在主页时，网页每改一条待办，设备就把整份清单复制一遍并逐行刷新 | 不可见时只记脏标记，等 `on_show` 再刷新 |
| 24 | `page_todo.c` | 勾选框 34×34、删除按钮 52×34，都小于工程自己规定的 44 px 触摸目标；点勾选框下缘会落到标题上变成「打开详情页」 | 全部改成 ≥ 44×44 |

### Added（待办主线）

- **设备端待办行现在看得到截止与优先级**：到期徽标（逾期 / 今天 / 明天 / M月D日，未校时时**不编造日期**）
  + 优先级色条（紧急=危险色、重要=警告色）。徽标与色条只在内容变化时更新。
- **设备端筛选栏**：全部 / 未完成 / 今天到期 / 已完成，取数走 `todo_list_filtered()`，
  统计行跟着筛选走。
- **首页「今日待办」卡片**：今天到期且未完成的条数与进度、最多 3 条标题、点击直达待办页；
  1 Hz tick 下用 `todo_version()` 做脏检查，内容没变一个字都不改。
- **详情页到期时间格式化**：`2026-10-21 09:00`（此前设备上直接显示 `到期 1750000000`），
  优先级显示中文（普通/重要/紧急），未校时显示「未校时」。
- **删除二次确认**（新增 `ui_dialog_confirm()`：取消 + 危险色确认，回调拿得到弹窗对象）。
- **网页端批量操作**：「清除全部已完成」「全部标记完成」，**串行**发送（并发会把设备唯一的
  httpd 任务打爆），带进度显示与二次确认。
- **网页端排序**：按到期 / 优先级 / 更新时间 / 添加顺序，语义与设备端一致。
- **网页端导出 / 导入**：一键下载整份清单 JSON，一键回灌。
- **待办导出 / 导入 HTTP 路由**：`GET /api/v1/todos/export`、`POST /api/v1/todos/import`。
- **待办回执路由**：`POST /api/v1/todos/ack`。
- **新的只读接口**：`todo_due_bucket()` / `todo_list_filtered()` / `todo_version()` /
  `todo_mark_dirty()` / `todo_count_due_today()` / `sys_json_parse()` /
  `storage_write_cache_pinned()` / `storage_read_cache_pinned()` / `ui_dialog_confirm()`。

### 体验与性能

- **设备端点一下待办不再卡**：勾选/删除只改内存并置脏，落盘交给后台线程。
- **列表渲染有上限**：最多建 30 行（每行约 8 个 LVGL 对象，全落内部 RAM，而内部 RAM 余量只有 66 KB），
  超出部分在底部提示「还有 N 条未显示（在电脑网页端查看全部）」。
- **页面不可见时不再整页刷新**。
- **待机动画定时器不再空转**（不在待机时暂停）。
- **网页端 SSE 加心跳看门狗**：连接半开时页面不再永远显示「推送中」而列表停在旧数据上。
- **网页端错误提示显示设备给的 `detail`**（此前只显示英文原文 `internal error`）。
- **网页端文案纠错**：「推送客户端 N / 4」→ 3（设备上限是 3）；「设备屏幕只读」→ 设备其实可以勾选/删除；
  鉴权说明与设备实际行为对齐。
- **网页端删除二次确认不再被列表重绘清掉**（此前「反复点删不掉」）。
- **网页端长耗时请求（墨墨校验/探测，30~60 s）不再堵住整页其它请求**。
- **天气每 15 分钟不再无条件重写 3 个 NVS 键**（值没变就不写 flash）。
- **AI 与天气任务的栈按 TLS 握手需要给足**（`esp_http_client` 没有自己的任务，握手吃调用者的栈）。

### 上机后补的三处（烧到板子上才发现的）

> 下面三条是**真机跑出来**的，不是纸面推演。烧上板子抓串口日志时才发现，
> 也因此才看清了旧版落盘协议到底怎么丢数据的。

1. **旧协议掉电丢掉的清单，现在能认领回来。**
   v1.4.0 的落盘协议是「写 `X.tmp` → `remove(X)` → `rename(X.tmp, X)`」，
   掉电落在 `remove` 与 `rename` 之间时，**正式文件被删了、只剩 `X.tmp`**——
   而 `X.tmp` 是写完的完整内容（先写完才改名），所以它是用户**丢掉的那份清单**。
   本次上机的板子上就是这样：卡上只剩 `todos.json.tmp`，正式文件没了。
   → `todo_manager` 启动时若片内没有清单，就去卡上找 `.tmp` / `.new` / `.bak`，
   **校验是合法 JSON 且含 items 数组**才认领（坏文件不能把开机路径搞崩）。
2. **「两份清单哪份更新」不能靠文件时间戳判断。**
   LittleFS 不保留源文件时间戳，两个后端的 mtime 都不可靠。实测就判错过：
   卡上是 4 条（next id 48，完整的那份），片内是 2 条（next id 3，某次没插卡的残留），
   mtime 规则却留了旧的那份。
   → 改成按**清单自己带的信息**比较：最新一条的 `updated_at` → `next_id` → 条数。
   存储层只负责「片内没有就补一份」，不再猜谁更新。
3. **每次开机都把同一个文件重迁一遍。**
   迁移判据同样用了不可靠的 mtime，导致开机日志里每次都出现
   `the SD copy of 'todos.json.tmp' is newer; replacing the internal one`。
   → 迁移只补**缺失**的文件，并且跳过协议临时件（`.tmp` / `.new` / `.bak`）。

### 文档

- 新增 `docs/ROADMAP_v1.5.0.md`：本轮的施工规格（范围、接口契约、验收基线）与**下一轮候选**。
- `docs/API.md`：登记 3 条新路由、鉴权矩阵的新形态、落盘协议的变化、新增的组件接口。
- 各组件 `README.md` 补上新的契约与新的坑（`todo_manager` / `storage_manager` / `ai_service` /
  `sync_server` / `word_service` / `maimemo_client`）。

### 验证

- `bash tools/build.sh build` → **0 error 0 warning**；`todohelper.bin` 0x2f8f20（app 分区剩 63%）。
- **已烧到真机（COM34）并抓串口日志**：开机无 abort / panic / 断言；
  SD 卡与片内 LittleFS 同时挂载成功；待办清单加载正常；
  内部存储分区从 1324 KB 降到 32 KB（不再把词库/进度重复搬进片内）；
  待办清单从「片内 2 条（陈旧）+ 卡上 4 条（完整）」正确收敛到 4 条。
  期间发现并修掉了上面那三处。
- **HTTP 端到端**（设备联网后实测，`192.168.1.50`）：
  | 用例 | 结果 |
  |---|---|
  | `GET /api/v1/todos` | 200，4 条待办 |
  | `GET /api/v1/todos/export` | 200 + `Content-Disposition: attachment; filename="todos.json"` |
  | `POST /api/v1/todos/import`（把 export 的内容原样回灌） | 200 `{"imported":4,"total":4,"pending":0}`，列表**逐条未变** |
  | `POST /api/v1/todos/ack` | 200 `{"acked":[4,45,46,47],"missing":[],"count":4}` |
  | 设备状态 | `routes: 61`（比 v1.4.0 多 3 条，正是上面这三条）、`time_synced: true`、`wifi_connected: true` |
  | 设了令牌后 `GET /api/v1/todos`（无令牌 / 错令牌 / 正确令牌） | **401 / 401 / 200** —— 那个洞在真机上被证实堵上了 |
  | `GET /api/v1/ai/history`（无令牌） | 401（v1.4.0 是 200） |
  | 调试 shell `POST /api/v1/debug/exec -d 'heap'` | 200，可读内部 RAM 实测值 |
  | **网页按钮真机点过** | 「让设备用这个令牌」→ 设备状态从「未开启」变「已开启」，列表与 SSE 自动重连；「关闭设备鉴权」→ 回到「未开启」。两个按钮都是本轮新增的 |
  | 测试结束后 | 已把设备恢复到原状（**鉴权关闭**、待办 4 条未动） |
- **UI 目视确认**：用户已在设备上确认，**没问题**。
- ⚠️ **仍未验证**：内部 RAM / 帧率的实测数值没复核（本板 `int-low` 46 KB、
  最大连续块 15 KB @ 运行期，比 §8 基线的 54/22 KB 低；**开机后**的读数是
  internal 87 KB / largest 42 KB / int-low 71 KB，比基线好，但运行期的碎片化需要再看）。
  判据见 `docs/ROADMAP_v1.5.0.md` §6 与 `AGENT.md` §8。

---

## [1.4.0] — 2026-09-28

**单词背诵主线改为「墨墨词表 + 本地词库补内容」：云端词终于带释义，学过的词回传复习计划。**
HTTP API 与 NVS 键**都是新增**，旧的调用与配置继续有效（无破坏性变更）。

### 起因（用户原话）

> 单词背诵里面没有墨墨单词的单词 只有本地词库的 其实我希望的功能是在 esp 上进行单词背诵的
> 整个流程 本地词库是在无法联网以及展示的时候使用

复现确认：设备上「单词背诵」即使开着云端模式，也只有本地 CET-6 词库那 833 个词**有内容**。
因为 `get_today_items` **只返回拼写**，卡片要靠 `local_index_for()` 匹配回本地书才拿得到
音标/释义/例句；匹配不上就只有光秃秃一个单词。实测线上 20 词队列里 12 词命中本地书，
`quagga` / `narwhal` / `committee` 都不在 —— **那 8 个词在板上没有东西可背**。

### 调研结论（决定了方案边界，均已对照官方源码核实）

| 结论 | 依据 |
|---|---|
| **墨墨开放 API 没有「提交复习评分」的接口** | `study` 只有 `progress` / `today` / `records` / `add` / `advance` 五个操作；`study.proto` 里没有任何上报端点的类型 |
| **`POST /study/advance_study` 存在**（本仓库此前未用） | `AdvanceStudyRequest{voc_ids}` → `advanced_count`，上限 1000/次 |
| **`GET /api/v1/interpretations?voc_id=` 能读释义** | `{interpretations:[{interpretation,tags,status,...}]}`；**这是"云端词补释义"唯一的正规来源** |
| `/vocabulary` **只返回 `{id, spelling}`** | `vocabulary.ts`：没有释义/音标/例句，所以它只能做「拼写→ID」解析 |
| 评分枚举还有 `VAGUE` / `WELL_FAMILIAR` / `CANCEL_WELL_FAMILIAR` | `study_model.ts` |

> 依据：[官方开放 API 功能页](http://memodocs.maimemo.com/docs/PNvOw2E1AivPtlkRlQgce1W1n2c)、
> [官方 CLI `memo-api-cli` 源码](https://github.com/maimemo/memo-api-cli)（`src/commands/study.ts`、
> `src/types/study_model.ts`、`src/types/vocabulary.ts`、`src/types/interpretation.ts`）。

### Added

- **`maimemo_fetch_meaning()`**（`maimemo_client`）：读 `/interpretations` 拿释义。
  它**与 `/notes`、`/phrases` 是不同的作用域**，所以代码不再"助记被拒就整个放弃"——
  只有学习权限的令牌常常读不到助记/例句，**却读得到释义**，而释义正是本地词库没有的词
  最需要的东西。两者按词分别缓存（`meaning_unavailable` 独立于 `unavailable`）。
- **`maimemo_advance_words()` / `maimemo_advance_spellings()`**：用 `advance_study` 把设备上
  学过的词**排回墨墨复习计划**。这是「上传设备端学习情况」在平台能力内**唯一**的合法形态。
- **`maimemo_probe()` + `POST /api/v1/maimemo/probe`**：一次调用逐条试 6 个端点，返回每个
  端点的结果与含义（可用 / 令牌无权 / 令牌被拒绝 / 没有数据）。把"我的令牌到底能做什么"
  从猜测变成可观测的事实 —— 不需要手工 curl。
- **`word_cloud_refresh()` 现在给每个云端词填满内容**（`cloud_fill_content()`）：
  **本地书命中就用本地**（零流量、离线可用），**否则才问墨墨**补释义/例句，并缓存到 SD 卡。
  云端队列因此从"只有拼写的占位卡"变成完整的 `word_item_t`。
- **`words/maimemo.json`（`word_cloud_export()`）**：把当日墨墨词表落成一个**普通词库文件**，
  于是它**重启后还在、断网也能背**，也可以在网页上位机里查看/编辑。
- **设备端学习记录 `words/review_log.jsonl`**（`word_history_append/read/clear`）：
  一行一条「词 / 评分 / 时间 / 来源」。`progress.json` 只存**每词最新状态**，答不了
  "今天背了什么"，这正是"上传学习情况"在设备侧需要的记录。用 **JSONL 追加**而不是 JSON 数组，
  因为数组要整文件重写 = 每评一张卡一次 O(n) flash 写；追加是 O(1)，且断电只损失最后一行。
  - **追加本身也不能就地写**：`word_history_append()` 是从 `word_review()`（LVGL 回调，
    **持适配器锁**）来的，而 `storage_append_file()` 是同步 `fopen`/`fwrite`/`fclose`。
    所以行在 RAM 里拼好、进一个 **16 条的定长环形队列**，由**已有的**去抖保存 worker
    一并排空（`word_history_flush_pending()`）—— 形状与 `word_save_progress_async()` 一致，
    **不新建任务**（本板内部 RAM 最大连续块只有约 13 KB，`AGENT.md §9.0.7 ③`）。
    读取前会先排空队列，否则"刚评完的卡看不到"会像功能坏了。
- **`GET/POST /api/v1/words/history`**、**`POST /api/v1/words/export`**、
  **`POST /api/v1/maimemo/advance`**。
- **网页上位机**：「探测令牌能力」按钮（逐条结果 + 一句人话解释）、「设备端学习记录」列表
  （最近 30 条，含"再点一次确认清空"的两段式防误触），并在面板上**明确写出**平台限制。

### Changed

- **`page_word.c` 的卡片**：云端卡显示真实释义/例句；没有释义时**区分原因**——云端词的提示指向
  「探测令牌能力」，本地词才显示「无释义」。进度行区分「墨墨今日」与「今日队列」（词表来源可见）。
- **`page_word.c` 的助记预取不再每张卡都建任务**：v1.3.2 记录的"进单词页内部 RAM 从 74 KB /
  最大连续块 18 KB 掉到 49 KB / 5 KB"就是**每张卡一个 5 KB worker**。既然同步阶段已把内容
  填进卡片，只有"卡片确实缺内容"时才值得起这个任务。
- **已学词的云端回传改为批量**：以前只有「不认识」会单张推（一词一次 resolve + 一次 add）；
  现在所有评分都进一个**固定 24 条的小队列**，满队或离开页面时**一次**发出，
  请求数与"一次学习会话"成正比，而不是与"评了几张卡"成正比。

### Known gaps（诚实说明）

- **墨墨开放 API 没有提交评分的接口**，所以**设备上背完的词不会让墨墨 App 的「今日 N/M」增加**。
  打开回传开关后，设备用 `advance_study` 把学过的词排回复习计划，让云端继续安排它们。
  这一点写进了网页面板的说明文字，而不是假装成功。
- **用户令牌读不到释义**：实测 `POST /api/v1/maimemo/probe` 里 `interpretations` 为
  `ESP_ERR_NOT_SUPPORTED`，所以**本地词库没有的词目前只有拼写，没有中文释义**。
  这是令牌权限而非代码问题，换权限更宽的令牌即可解锁 —— 见下文"Verified（真机）"。
- **`/study/advance_study` 尚未在"可见成功"的情况下实测**（需要账号里有可推进的词，
  且要先开启回传开关）。依据是官方 CLI 源码里的端点定义与类型。

### 实现细节（踩过的坑，别再犯）

- **5 KB 的栈数组会把这个 worker 打爆**：`maimemo_advance_spellings()` 原本用
  `char storage[64][80]` 局部数组存 voc_id（5120 B）+ `ids[64]`（512 B），而它是在
  **5 KB 的任务**里跑的（`th_word_up` / `mm_run_async` 的 worker），叠加 TLS 握手自身的栈
  就会溢出。已改成 `heap_caps_calloc_prefer(..., MALLOC_CAP_SPIRAM)`。
  判据：本板栈**只能来自内部 RAM**，而批量数据必须显式走 PSRAM（`AGENT.md §9.0.1` / §9.0.5）。
- **不要把"助记读不到"当成"释义也读不到"**：两者是**不同的作用域**，
  而释义恰恰是本地词库没有的词唯一的内容来源。`unavailable` 现在只管助记/例句。

### Verified（真机，本轮烧录后实测）

用户要求"烧录并告诉我应该看到的现象"，所以本版**做了真机验证**，并因此发现并修掉了
三个只有上机才会暴露的问题（见下面的"上机才发现的三个问题"）。

| 项 | 结果 |
|---|---|
| 固件版本 | `GET /api/v1/device/info` → `"version":"1.4.0"`，`sd_available:true`（8 GB 空闲）|
| 路由 | `device/status` → `routes:58`（上限 64，`HTTP_ROUTER_MAX_ROUTES`）|
| **云端队列真的在服务墨墨的词** | `GET /words/today` → `local:0 / CLOUD-ONLY:10`，词是 `pathway`、`undergraduate`、`taxpayer`、`kilogram` 等**不在 CET-6 词库里的** |
| 云端队列规模 | 串口 `cloud queue: 55 words (2 from the local book, 2 with a meaning)` |
| 词表落盘 | 串口 `memo wordbook written: 55 cards, 2043 B` |
| 令牌能力探测 | `get_study_progress`/`get_today_items`(55)/`vocabulary` = **ok**；`interpretations`/`notes`/`phrases` = `ESP_ERR_NOT_SUPPORTED` |
| 内存（构建队列后） | `internal 63 KB / largest 12 KB / int-low 15 KB` —— 未退化 |
| Web 服务器 | 队列构建**之后** `GET /` 仍 **HTTP 200**，TLS 仍可用（不再冻死）|

### 上机才发现的三个问题（都已修）

这一节是本次烧录最有价值的部分：**三个问题在编译期、甚至在看代码时都完全看不出来。**

1. **云端队列只在"用户正好打开单词页"时才构建** —— 这是**用户原始抱怨的真正根因**。
   原来唯一的调用点是 `page_word.c` 的 `MAIMEMO_EVENT_SYNC_DONE` 处理函数。于是从网页
   点「立即同步」（或开机自动同步、此时没人翻到单词页）时，**计划的词数、进度都更新了，
   但一张卡都没进队列**，设备继续用本地书。实测复现：`sync` 返回 `{"started":true}`、
   串口打出 `study progress: 0/55`，而 `GET /words/today` 仍然是 CET-6 的
   `adverse/advocate/...`。
   → **修法**：`word_service` 自己订阅该事件（依赖方向不变），谁发起的同步都会重建队列。

2. **`esp_event_handler_register()` 注册在默认事件循环上，而本项目用的是自定义循环。**
   `sys_event_post_to()` 内部是 `esp_event_post_to(s_loop, ...)`（自定义 `s_loop`），
   所以用 ESP-IDF 的默认注册 API **永远不会触发，而且不报任何错**。
   实测：同步成功、事件已发、handler 一次都没进（加日志才看出来）。
   → **修法**：改用项目自己的 `sys_event_subscribe()`。

3. **一次性给整队 55~64 个云端词拉内容会把板子打死。** 第一版在构建队列时对每个云端词
   调 `maimemo_enrich()`：每词 `GET /vocabulary` + 2~3 次 TLS，且**每次都整文件重写
   `enrich.json`**。实测内部 RAM 被碎片化到 **`largest` = 160 字节**、`int-low` 从 45 KB
   掉到 **472 字节**，随后 `task_wdt: IDLE0 (CPU 0) did not reset the watchdog` 反复刷屏、
   `CPU 1: httpd` 卡死，设备 **ping 得通但所有 TCP 连不上**（v1.3.3 那个形状的重演）。
   → **修法**：构建队列**完全不联网**。本地书命中就在构建时填满；云端独占词先用
   `maimemo_enrich_cached()`（纯 PSRAM 读）挂上历史缓存，没有的**等用户翻到那张卡时**再补，
   补完写缓存。代价与"用户看了多少"成正比，而不是与"账号里有多少"成正比。
   修后实测 `int-low 15 KB`，队列构建后 TLS 与 Web 服务都正常。

**另外两个不是本版引入、但顺手确认了的**：

- `/words/history`（读整个学习日志）与 `/words/export`（整文件写词表）原本在 httpd 单任务里
  同步做文件 IO —— 与第 3 条同类的隐患。已改为异步 handler（`word_run_async()`），
  与 v1.3.3 给墨墨路由做的处理一致。
- 开机那次同步可能撞上 **DNS 未就绪**（`esp-tls: getaddrinfo() returns 202`）而失败，
  属正常时序，下一次同步即成功。

### Known gaps（诚实说明）

- **用户令牌读不到释义**：实测 `interpretations` / `notes` / `phrases` 全部返回
  `ESP_ERR_NOT_SUPPORTED`。所以**本地词库没有的词，卡上目前只有拼写，没有中文释义**。
  「探测令牌能力」按钮就是用来一眼看清这件事的。
  - **这不是平台没有这个能力**：官方把"调取墨墨词库的单词**释义、例句、助记**内容"列为核心功能
    （[开放 API 功能介绍](http://memodocs.maimemo.com/docs/PNvOw2E1AivPtlkRlQgce1W1n2c)），
    所以这是**个人令牌没有这些 scope**。
  - **升级路径**：官方是 [open.maimemo.com/app](https://open.maimemo.com/app) 创建应用 →
    填**授权范围**→ 审核 → OIDC 授权（文档明确写"后续需要增加权限可以再次编辑"）。
    但那条路需要 `client_id`/`client_secret`、HTTPS 回调地址与一个后端，
    **sdk 端目前只实现了"个人令牌直接填"这一条**。代价与建议见
    `components/maimemo_client/README.md` 的"开放平台令牌（OIDC）的接入代价"。
  - **先试最省事的一步**：在 App 里**重新生成一个个人令牌**再探测一次 ——
    个人令牌的范围由墨墨控制，不排除新令牌不同，成本为零。
- `/study/advance_study` 本身**仍未在"可见成功"的情况下实测过**（需要账号里有可推进的词）。

### Verification（构建）

- `bash tools/build.sh build` 通过（`todohelper.bin` 0x2edd00，分区余 63%）。
- 网页 JS 用 `node --check` 校验语法通过；新增的 8 个元素 id 与脚本引用一一对应。

---

## [1.3.3] — 2026-09-28

**修：墨墨推送方向的请求会把整个 Web 服务器冻死。** 无破坏性变更。

### Fixed

- **`POST /api/v1/maimemo/push`（设备 → 墨墨）在设备上不可用**：
  推词时设备 **ping 得通但所有 TCP 连接都建不上** —— `GET /`、`/api/v1/device/info`
  全部超时，而且**不会自行恢复**，只能重启板子。真机复现：推 `narwhal` 后 HTTP
  完全无响应，等 45 s 仍是死的。

  **根因**是 `esp_http_server` 的 handler 在**唯一的 httpd 任务里串行执行**，而
  `push_post_handler` 在里面做阻塞 TLS：先按词逐个 `GET /vocabulary` 解析 `voc_id`，
  再 `POST /study/add_words` —— **10 个词就是 11 次 HTTPS 往返**，全程占着 httpd。
  这就是 `AGENT.md §9.0.1` 最后一条警告的实例（同组件的 SSE 早已按此修过）。

  **同一模式还影响另外三个路由**，一并修掉：

  | 路由 | 阻塞原因 | 最坏耗时 |
  |---|---|---|
  | `push` | 每词一次 resolve + 一次 add_words | 词数 × 往返 |
  | `today` | get_today_items（可能回退 query_study_records）| 1–2 次往返 |
  | `enrich` | 未命中缓存时 resolve + notes + phrases | 3 次往返 |
  | `config{verify:true}` | 活体校验 | 5–15 s |

  **修法**：新增 `mm_run_async()`，用 `httpd_req_async_handler_begin()` 把 socket 交给
  自己的 worker 任务、handler 立即返回；worker 在自己的 req 副本上写响应。
  `httpd_req_async_handler_complete()` 统一放在 trampoline 里 —— 漏掉它会永久占用
  会话槽、最终 httpd 连 `accept()` 都不再做（IDF 头文件明确写了），所以不能指望每个
  worker 自己记得。

  配套：push 的 spellings 要 `strdup`（原同步版本借用 cJSON 指针是安全的，因为一切
  都在同一函数内），enrich 也要复制查询串（handler 的栈缓冲在 worker 跑起来时已失效）。

### Verified（真机）

| 项 | 结果 |
|---|---|
| `POST /maimemo/push {"spellings":["quagga"]}` | `{"accepted":1,"count":1}` |
| **紧接着** `GET /api/v1/device/info` | 正常返回（**修复前这里必死**）|
| 墨墨端确认 | `query_study_records?spellings=quagga` → 已在计划内 |
| `GET /maimemo/today` | count 54，服务器存活 |
| `GET /maimemo/enrich?spelling=abrupt` | 正常返回 `unavailable:true`（学习作用域令牌读不到助记，属预期）|

### Notes

- **推送方向本身一直是好的**，坏的只是"从设备上触发"这条 HTTP 路径：
  同一令牌用 curl 直接打墨墨 API（resolve → add_words）实测 `added_count:1` 成功。
  修好后设备端与 API 端行为一致。
- 语义上 push 现在**立即返回**（真实结果仍写在同一个 socket 上，所以 `curl` 等响应
  看到的还是最终 `accepted` 数值）。
- `ai_service_http.c` 的 `/api/v1/ai/chat`（阻塞版）**仍有同类隐患**，未在本轮修。

---

## [1.3.2] — 2026-09-28

**新增板载调试 shell（`components/debug_shell/`）+ 两个配套脚本**，把"只能靠看屏幕确认"
的 UI bug 变成可脚本断言的对象。**无破坏性变更**：HTTP API 只增一个**默认不编译**的
调试路由，存储格式与 NVS 键都不变。

起因是 v1.3.1 修"鉴权弹窗关不掉"时，验证手段是"请你在板子上点一下、告诉我看到什么" ——
板子不在手边就没法验证，而且以前**没有办法从脚本切页或按控件**。这次补上了。

### Added

- **`components/debug_shell/`（L4）**：`POST/GET /api/v1/debug/exec`，一条命令进去、
  文本输出出来。命令分两类：
  - **只读**：`help` / `version` / `status` / `heap` / `tasks` / `routes` / `pages` /
    `time` / `storage` / `cfg` / `nvs` / `log`；
  - **驱动 UI**：`ui` / `widgets [过滤] [深度]` / `click <标签>` / `text` / `page <名>` /
    `tap <x> <y> [click]` / `idle` / `bright` / `idle-timeout` / `reboot`。
  - **默认关**（Kconfig `TODOHELPER_DEBUG_SHELL`，本仓库开发用 `sdkconfig.defaults`
    打开）；关掉时整个组件不参与编译，`debug_shell_init()` 是返回 `ESP_OK` 的空函数。
  - 路由用 `http_router_require_auth(..., true)` **强制要求鉴权，即使全局鉴权是关的** ——
    它能切页、按控件、改 NVS、重启，所以"编了调试固件"不等于"把设备控制权暴露在开放网络上"。
- **`tools/dsh.sh`**：发一条命令并打印文本输出。**自动处理令牌轮换** ——
  那个"生成 token"按钮本身就会轮换令牌，而本组件路由永远要求鉴权；脚本每次重新发现
  令牌、401 时换候选重试、成功者记进 `build/.dsh_tokens`（日志只在**生成**时才有一行）。
- **`tools/dsh_debug_probe.sh`**：单独取当前 HTTP 鉴权令牌。**优先查日志**，
  NVS 仅兜底 —— 因为读 flash 会**复位板子**（esptool 无法在应用运行时附加）。

### Verified（真机，全程无人值守）

用 shell 跑通 v1.3.1 那个"只靠看屏幕才能确认"的弹窗，一次请求同时证明四件事：

```
$ bash tools/dsh.sh click 生成并开启
clicked button (matched label '生成并开启')
top layer now: 2 child(ren), 1 msgbox(es)  <- dialog is OPEN

$ bash tools/dsh.sh widgets
  msgbox     24,136   752x208  [click]        ← 752 宽 / 208 高 = 横排
    label      45,145   685x34   HTTP 鉴权已开启
      image     739,150    12x24              ← 「×」在
    label      40,238   353x48   把下面的 token 填进…   ← 左列 353 px
      obj       407,226   353x72
        label     419,238   329x48   d84ad67d…ca      ← 右列 353 px，令牌可见
      label     370,306    60x24   知道了

$ bash tools/dsh.sh click 知道了
top layer now: 1 child(ren), 0 msgbox(es)    ← 关掉了
```

**结论：打开 → 令牌真的渲染 → 两列横排（各 353 px）→ 能关**，全部由脚本断言。

### Known issues

- **首次进入单词页会让内部 RAM 从 74 KB / 最大连续块 18 KB 掉到 49 KB / 5 KB**，
  离开页面不回收（反复采样稳定，不是持续泄漏）。那个 5 KB 正是 `page_word.c` 里
  **每张卡一个、5 KB 栈**的 `th_mm_enrich` worker，与 v1.3.1 给评分路径做 NO_MEM
  降级时的判据一致。这是本板最紧的一处，改单词页时请注意。
- `tasks` 的逐任务栈水位需要 `CONFIG_FREERTOS_USE_TRACE_FACILITY=y`，当前为**关**
  （它按任务占 RAM，而内部 RAM 是本板最紧的资源）；该命令会打印任务数与说明。
- 本轮的 bug 1/2/3 修复**仍按 v1.3.1 的结论有效**，本轮只加了验证手段。

---

## [1.3.1] — 2026-09-28

**修三个上机实测的 bug**（用户报告）：鉴权弹窗样式/布局/关不掉、单词评分报
`ESP_ERR_NO_MEM`、墨墨拉不到也推不上单词。**无破坏性变更**：HTTP API、存储格式、NVS 键
全部不变；只动了 `ui_core` 的对话框实现、`word_service` 的落盘回退、
`maimemo_client` 的取词请求体与新增一个异步推送入口。

三个 bug 的根因都不在"看起来出错的地方"，这是本轮的主要收获：
**弹窗关不掉是 LVGL 事件目标取错了对象**、**NO_MEM 不是内存真的没了而是任务栈要内部 RAM**、
**"今日单词为空"不是账号没词而是 beta 端点要显式过滤参数**。

### Fixed

- **鉴权弹窗：风格不匹配 / 被挤成竖条 / 关不掉**（`ui_core/src/ui_widgets.c`）
  - **关不掉是主 bug，也是三处里最隐蔽的**：`dialog_close_cb` 用
    `lv_event_get_current_target(e)` 取"消息框"，但回调是注册在 **footer 按钮**上的，
    所以拿到的是按钮本身；`lv_msgbox_close(button)` 是**静默 no-op**。
    → 改为把消息框作为 event user data 显式传入，并在标题栏加 LVGL 自带的关闭按钮
    （`lv_msgbox_add_close_button`，它的回调绑定的就是消息框，天然正确），
    于是「知道了」和「×」两条路都能关。
  - **横过来了**：面板是 800×480（横屏），原来标题/说明/token/备注**竖着堆**，
    高度很快用完就被"挤压"（用户原话"面板挤压太长了，应该是横着的而不是竖着"）。
    → `ui_dialog_secret()` 改为**两列横排**：左边短说明、右边 token 高亮框。
    实测几何：对话框宽 `94%×800 = 752 px`，内宽 720 px，两列各 ~353 px，
    32 字符 token 一行需要 ~320 px → **正好一行放下**，不再折行。
  - **风格统一**：新增 `dialog_style()` / `dialog_style_button()`，把卡片色
    （`UI_COLOR_SURFACE` / `_ALT` / `_PRIMARY`）、`UI_CARD_RADIUS`、正文/标题字体
    应用到消息框与按钮，取代 LVGL 默认的浅色皮肤。
  - 备注：`lv_msgbox_create(lv_layer_top())` **不会**创建独立遮罩（传 NULL 才创建），
    所以没有给"背景"上色——那会把 `ui_toast()` 一起压暗。已写进代码注释。

- **单词评分报 `ESP_ERR_NO_MEM`**（`word_service` / `page_word` / `maimemo_client`）
  - **根因**：评分回调里调 `word_review()` → `word_save_progress_async()`，而它要
    `xTaskCreate()` 一个 **4 KB 栈**的落盘任务；**任务栈只能来自内部 RAM**
    （AGENT.md §9.0.1），本机 boot 结束内部 RAM 只剩 **57 KB 空闲 / 最大连续块 13 KB**
    （真机实测，比 v1.3.0 记录的 18 KB 更紧）。任务建不出来就返回 `ESP_ERR_NO_MEM`，
    UI 原样弹成"记录失败"——**看起来像按钮坏了，其实评分已经生效，只是没落盘**。
    → 建任务失败时**回退为就地同步写盘**（慢一点，但绝不丢评分），并保留 WARN 日志。
  - **同一路径还有第二个问题**：`grade_clicked_cb` 里直接调了**阻塞 TLS**的
    `maimemo_push_unknown()`，即"在持 LVGL 锁的回调里做完整 TLS 往返 + 建任务"，
    这正是上面那个 NO_MEM 的触发窗口。→ 新增 `maimemo_push_unknown_async()`：
    廉价检查留在调用方，网络调用交给 worker 任务，评分路径改用它。
  - `enrich_start()` 建 worker 失败时现在只记 DEBUG 并跳过助记（卡片本就不必须），
    不再让可选的预取影响主流程。

- **墨墨拉不到今日词表 / 推不上单词**（`maimemo_client`）
  - **拉到的是空**：`maimemo_fetch_today()` 发的是 `{}`。实测（真实令牌）对比：
    ```
    POST /study/get_today_items  {}                          -> {"today_items":[]}
    POST /study/get_today_items  {"is_finished":false,...}   -> 51 个词
    POST /study/query_study_records {}                       -> 58 条记录
    ```
    即 `/study/get_today_items` 是 **beta** 端点，官方文档写明"如果当日未打开 App 进行
    初始化则无法准确计算"——空数组**不代表账号没词**。→ 改为发送
    `{"is_finished":false,"limit":<max>}`（官方文档给出的取队列方式）。
  - **兜底**：`today_items` 仍为空时，改用**非 beta** 的
    `POST /study/query_study_records` 重建队列（`mm_fetch_today_from_records()`），
    按 `limit` + `next_study_date.end` 取计划内的词，`last_response` 映射到
    `first_response`，`study_count==0` 视为新词。于是"账号有计划词"与"卡片有词可背"
    不再脱钩。
  - **响应体积**：一条 record ≈ 350 B（60+ 字符的 voc_id 占大头），24 KB 的
    `MM_MAX_RESPONSE` 只装得下约 60 条。→ 新增 `MM_RECORDS_MAX=56` 并写明理由：
    请求更多会让**响应**溢出而导致整次调用失败，比队列短更糟。实测 56 条 = 19.6 KB，
    在 24 KB 之内。
  - 推送侧的接口本身是对的（`{"words":[{"id":voc_id}],"advance":bool}`，
    `advance` 必填），实测 `added_count: 1`；本轮修掉的是**它被从 UI 回调同步调用**。

### Verified（真机）

| 项 | 结果 |
|---|---|
| 构建 | 0 warning（`-Werror` 全开），`todohelper.bin` `0x2e6000`，分区余 64% |
| 烧录 | `tools/flash.ps1` 31.4 s，`Hash of data verified.` |
| 启动 | 0 panic / 0 abort / 0 wdt，`TH:app: ready (storage=/sdcard)` |
| `GET /api/v1/maimemo/today` | **51 词**（修复前该账号拿到空表）；串口 `TH:maimemo: today: 51 words from the study plan` |
| 兜底路径 | 用真实令牌实测 `query_study_records` 兜底：56 条 / 19656 B，在 24 KB 上限内 |
| 推送 | 全链路实测（拼写→voc_id→add_words）：`{"added_count":1}`，`success:true` |
| 弹窗几何 | 752 px 宽、两列各 ~353 px、token 单行 ~320 px → 一行放下 |

### Known issues

- 弹窗的**目视确认**未做：设备没有"远程切页/点按钮"的 HTTP 路由，无法脚本化触发那个
  对话框（本轮只验证了编译、启动与几何计算）。请上机点一次「设置 → 生成并开启 token」
  确认横排观感与「知道了 / ×」都能关闭。
- `int-low` 从 v1.3.0 的 50 KB 降到 **44 KB**、最大连续块 13 KB（真机），
  内部 RAM 依旧是最紧张的资源；`word_save_progress_async()` 的回退路径因此不是理论分支。

---

## [1.3.0] — 2026-09-27

**单词学习接入墨墨背单词（开放 API）+ 音标字形修复。** 需求条目没有变化，改的是"这个词到底
从哪来、进度算谁的"这件事。**没有破坏性变更**：HTTP API 只增不改，存储格式向后兼容
（新增一个可选的 `words/enrich.json`），NVS 只新增 `mm_token` / `mm_mode` / `mm_push` 三个键。

两件事各有一条"根因写在现象之外"的教训：**音标缺失不是字库选字少了，而是 Noto Sans SC
根本没有 IPA 字形**；**构建失败不是代码错，是 MSYS 下 `idf.py` 根本没法被驱动**。

### Added
- **新组件 `components/maimemo_client/`（L5，墨墨背单词 OpenAPI）**，实现用户选定的三个方案：
  - **方案 A —— 学习同步**：今日词队列与账号**真实进度**改从墨墨取，不再只认本地词库。
    端点 `POST /study/get_study_progress`（finished/total/study_time）、
    `POST /study/get_today_items`（voc_id / voc_spelling / is_new / is_finished /
    first_response）、`POST /study/query_study_records`（body `{"as_count":true}` 取计划词数）。
    **实测（真实令牌）**：10/20 已完成、20 词队列。
  - **方案 B —— 助记/例句预取**：`/notes`（助记）与 `/phrases`（例句）缓存到
    `<app_dir>/words/enrich.json`，走 `storage_read_text()` / `storage_write_file()`
    （**原子写**，tmp + rename），所以卡片离线也能显示助记与例句。
    **整个文件一次性载入 PSRAM、整文件重写**，不做逐词小文件（这台设备的内部 RAM 只有
    ~310 KB，批量数据必须显式走 PSRAM，见 `AGENT.md §9.0.5`）。
  - **方案 C —— 反向推送**：评为「不认识」的词用 `POST /study/add_words` 推回墨墨学习计划。
    **默认关闭、必须显式开启**（NVS `mm_push`），因为它会**修改用户在云端的学习计划**，
    不是只读操作。
- **令牌的作用域被当成一等问题处理**：用户的令牌是**学习作用域**的，`/study/*` 与
  `/vocabulary` 可用，而 `/notes`、`/phrases` 返回 `common_permission_denied`。
  这被映射为 `ESP_ERR_NOT_SUPPORTED`（"这个令牌不许做这件事，别再问了"）并**按词缓存为
  不可用**，而不是当成错误反复重试。
- **新增 6 条 HTTP 路由**：`GET /api/v1/maimemo/status`、`POST /api/v1/maimemo/config`、
  `POST /api/v1/maimemo/sync`、`GET /api/v1/maimemo/today`、
  `GET /api/v1/maimemo/enrich?spelling=`、`POST /api/v1/maimemo/push`。
- **网页上位机新增「墨墨背单词（开放 API）」面板**（`components/sync_server/web/index.html`）：
  令牌录入（**只写不读**，已核实回显路径不存在）、推送开关、带轮询的「立即同步」按钮、
  今日词表查看器。
- **构建工具 `tools/build.sh`（bash 入口）+ `tools/build.ps1`**：
  `bash tools/build.sh build`（或 `flash`，或 `-v build`）。
  MSYS/Git-Bash **无法直接驱动 `idf.py`** —— ESP-IDF 的 python wrapper 会识别 MSYS 环境
  并拒绝运行（`MSys/Mingw is no longer supported`）。三个坑都会**静默产出空日志 + 退出码 0**，
  修法见本节 `### Fixed` 与 `AGENT.md §4.2.1`。`build_last.log` 已加入 `.gitignore`。
- **构建期字库校验 `validate_font()`**（`tools/gen_cjk_font.py`）：重新打开**已保存**的文件，
  当任一分字形度量表与 `maxp.numGlyphs` 不一致、`numberOf*Metrics` 超过字形数、
  或必需的内容字符不在 cmap 里时**直接让构建失败**。

### Fixed
- **「HTTP 鉴权已开启」弹窗整块溢出屏幕**（用户上机截图）：标题被切掉、正文从底部跑出屏幕
  以外，整页被它盖住且无法读完。
  根因是 `ui_dialog()` 建出来的 msgbox **按内容自适应尺寸**，既没有最大高度也没有滚动，
  而这个弹窗的正文是全 UI 最长的一段多行中文 —— 内容一长就必然超出 480 px 面板。
  现改为把 msgbox **夹到屏幕的 88%（高）/ 92%（宽）**，并让**正文自己可滚动**：
  这样无论正文多长，标题与「知道了」按钮始终可达 —— 这才是弹窗需要的性质，
  无上限增长不是。
- **同一个弹窗还犯了一个更直接的错：它让用户"复制下面的 token"，但正文里根本没有 token。**
  原文案只有一段解释（"见串口日志，或调用 GET /api/v1/device/status …"），
  用户拿不到那个 32 位令牌本身。
  新增 `ui_dialog_secret()`：把内容拆成**引导语 + 高亮令牌 + 灰色说明**三段，
  令牌单独放在底色方框里、**按 32 个十六进制字符换行**（不换行会在 480 px 上被截断），
  说明文字压到一行。生成令牌的按钮现在走这个弹窗。
- **设置页的"地址"一直藏在正文里，并且可能过期**：
  `sync_server_url()` 原来只在**首次调用**时计算并缓存，DHCP 换址后会一直显示旧地址。
  现在每次调用都重算（一次 `snprintf` 加一次网卡查询，代价可忽略）。
  同时在「局域网与安全」卡片给网址**单独一行、标题字号、主题色**（它是全页唯一
  需要用户"看一眼再手打"的字符串），mDNS 开启时**同时显示 `.local` 与纯 IP 两种**
  —— Windows 只有装了 Bonjour 才解析 `*.local`，部分网络还直接封多播，
  所以只给 `.local` 是不够的。新增 `sync_server_ip_url()` 提供纯 IP 形式。
- **音标（IPA）字形缺失：`/əˈbrʌpt/` 在屏上渲染成 `/ br pt/`**（元音符号全是空白）。
  **根因不是"字库选字少了"，而是 Noto Sans SC（CJK 子集来源）里根本没有 IPA 字形** ——
  U+0259 ə、U+028C ʌ、U+026A ɪ、U+02D0 ː、U+02C8 ˈ 等**不在它的 cmap 里**；
  LVGL 内置的 Montserrat 兜底也帮不上（cmap 稀疏，只有 FontAwesome 区段）。
  修法是在 `tools/gen_cjk_font.py` 新增 `merge_ipa_glyphs()`：把 IPA 字形从一份拉丁字体
  （Linux 用 DejaVu Sans，Windows 用 segoeui / arial / calibri）**合并进 CJK 子集**，
  坐标从拉丁 em 方格（2048）**缩放到** CJK 的（1000）。
  - `fontTools.merge` **不能用** —— 它断言两边 `unitsPerEm` 相等，这里必然不等，于是只能手写。
  - 字形必须**展平成普通轮廓**：组件（composite）会引用目标字体里不存在的字形，
    编译期就炸 `KeyError: 'uni02BE'`。
  - 实测从 `segoeui.ttf` 合入 **203 个字形**，缩放系数 **0.488**。
- **合并逻辑里还藏着一个潜伏 bug：只更新了 `hmtx`，没更新 `vmtx`。**
  两张表都以**字形名**为键、都必须**每个字形一条记录**；只补一半的结果是文件本身已经不合法
  —— `vmtx` 比应有长度**少 406 字节（2 字节 × 203 字形）**，fontTools 连**重新解析**都做不到：
  `not enough 'vmtx' table data: expected 10686 bytes, got 10280`。
  这份 CJK 子集**确实带中文竖排度量**（`vmtx` / `vhea` 都在），所以这不是理论问题。
  修法是给每个合入的字形**同时写 `vmtx` 记录**，并把 `hhea.numberOfHMetrics` /
  `vhea.numberOfVMetrics` **夹到字形总数以内**。
  - **这个 bug 是被"cmap 检查通过了"放过去的**：第一版校验只问"文件里有没有 ə？"，
    而坏字体**每个 cmap 条目都在**，于是检查通过、坏字体照样出厂。
    这就是新增 `validate_font()` 的动机 —— 必须**重新打开保存后的文件**逐表核对，而不是查 cmap。
  - `validate_font()` 只要求**内容字符**（词书字符 + 有拉丁源时的 IPA），不要求装饰性
    Unicode 区段，否则检查会变成人人忽略的噪音。
- **构建脚本的三个静默失败**（都会产出空日志 + 退出码 0，最难查的一类问题）：
  1. IDF 的 PowerShell profile 把 `idf.py` 定义成**函数**并用 `@args` 转发参数，而调用方是
     `powershell -Command` / `-File` 时该简写**不绑定** → `idf.py build` 静默什么都不做。
     改为显式调用解释器：`& $python $idfPy @idfArgs`。
  2. **把原生 exe 接进 cmdlet 管道会失败**：`Cannot run a document in the middle of a
     pipeline: ...python.exe`，所以 `& $python ... | Tee-Object` 用不了；改为重定向到
     `build_last.log`。
  3. **用 `env -i` 清空环境是致命一击**：powershell 能起来并打印横幅，但原生 python 子进程
     **一点输出都没有**，且 `$LASTEXITCODE` 保持 `$null`。可行做法是**保留 bash 继承的环境**，
     在 PowerShell **内部**删掉 MSYS 标记（`Remove-Item Env:MSYSTEM`）—— 在 bash 里 unset
     `MSYSTEM` 毫无用处，因为 MSYS 运行时会把它**重新注入到每一个原生子进程**。

### Changed
- **`page_word.c` 在云端模式下显示账号真实进度**：「墨墨今日 10/20 · 已用 59 秒 · 计划 20 词」，
  否则回退本地词库计数器。**小于 1 分钟时显示秒**，因为把 59 秒四舍五入成「0 分」
  读起来就是"你今天没学过"。
- **助记/例句显示在答案下方**（方案 B），拿不到时**整块隐藏**（不是显示空标签）。
- **评「不认识」时把词推回账号**（方案 C 开启时）。
- **线程规则在 `maimemo_client.h` 里写明**：所有做 TLS 的函数都是阻塞的，
  **绝不允许从 LVGL 任务调用**（LVGL 回调持有适配器锁，见 `AGENT.md §9.0.1`）。
  UI 路径把抓取交给 worker 任务，结果经 `lv_async_call` / 事件应用回界面。
- **`word_service` 新增云端队列**：`word_cloud_mode()`、`word_set_cloud_mode()`、
  `word_cloud_refresh()`、`word_cloud_count()`（NVS `mm_mode`）。云端词会用 `voc_spelling`
  匹配回本地词库，匹配不上也要能在设备上评分（`WORD_ID_CLOUD`）。
- **`main/app_main.c` 的模块表多一项** `maimemo_client`（`optional = true`，排在
  `word_service` **之前** —— 云端队列要先能读到令牌）；开机时若处于云端模式则自动发起一次同步。
- **`tools/gen_cjk_font.py` 现在会真正校验产物**，所以"字库生成成功"不再等于
  "字库能用"。数值：词书 **1252 个不同字符，0 个缺失**；`/əˈbrʌpt/` 全部有真实轮廓且
  advance 正确缩放（ə=523 vs b=618 / r=388 / p=620）。
- **令牌处理与 AI Key 同规则**（需求 §8.8）：存 NVS 用 `sys_config_set_str`，从网页控制台写入，
  **从不记日志、任何 API 都不回读**。`GET /api/v1/maimemo/status` 只返回 `configured`
  与掩码提示（形如 `g_zV****`）。
- **无令牌时静默降级**：云端模式无声关闭，本地词库照常工作（不报错、不弹窗）。

### Verified（真机）
- ⚠️ **本轮没有烧录到设备，所以以下几项都不是真机验证**，请按"已验证 / 未验证"分别理解：
  - **离线构建（已验证）**：`todohelper.bin` **0x2e4fd0 字节**，app 分区剩 **64%**；
    构建 **0 错误 0 警告**。
  - **字体产物（已验证）**：`validate_font()` 通过，词书 1252 字符 **0 缺失**，
    合入 203 个 IPA 字形，advance 缩放正确。
  - **墨墨接口（已验证，对线上 API 实测）**：用真实令牌 —— `get_study_progress` 返回 10/20、
    `get_today_items` 返回 20 词队列、`add_words` 成功（服务器自报 `added_count`）。
  - **令牌作用域（已验证）**：`/study/*` 正常、`/notes` 与 `/phrases` 返回
    `common_permission_denied`，设备侧正确映射为 `ESP_ERR_NOT_SUPPORTED` 并按词缓存为不可用。
  - **错误模型（已验证）**：确认 API **即使权限错误也返回 HTTP 200**，设备读的是信封里的
    `success:false` + `errors[].code`，不是状态码。
  - **`advance` 必填（已验证）**：漏掉它即使请求其它部分完全合法也会失败 ——
    `common_invalid_param: {base} must have required property 'advance'`。
    现在**永远发送**（含 `false`），并回报服务器自己的 `added_count` 而不是发送条数。
    请求体形状是 `{"words":[{"id":<voc_id>},...],"advance":bool}` ——
    **按 id 加词而非拼写**，设备侧先用 `GET /vocabulary?spelling=` 解析
    （与官方 CLI `@maimemo/memo-api` v1.2.0 的 `advance` + `words[].id` 一致）。
  - **助记/例句的读取端点是 `GET`，不是 `POST`（已验证）**：
    `GET /api/v1/notes?voc_id=...`、`GET /api/v1/phrases?voc_id=...`。
    同路径的 `POST /api/v1/notes` 是**创建**笔记（body `{"note":{voc_id,note_type,note}}`），
    用 POST 去读会拿到完全不同的东西（甚至可能改写用户的笔记），所以本组件为其单独实现了
    `mm_get()`。响应结构 `{"data":{"notes":[{"note":"..."}]}}` /
    `{"data":{"phrases":[{"phrase":"..."}]}}`，已对照官方 CLI 源码核实。
  - **网页面板令牌只写不读（已验证）**：已核实没有任何回显路径。
  - **未验证（需上机）**：字库在屏上的实际观感、设备端云端队列、方案 B 的助记显示、
    方案 C 的推送落地、无令牌降级的实机行为。

### Known gaps
- **方案 B 的"快乐路径"没有在设备上被观察到**：当前令牌是学习作用域的，`/notes` 与
  `/phrases` 恒返回 `common_permission_denied`。**代码路径已实现、权限拒绝的处理已验证**，
  但"卡片上真的显示出一条助记"这件事**尚未在设备上看到过**。
  要验证需要换一个能读 `/notes` 的令牌，或等墨墨放开该作用域。
- **本轮所有功能都没有上机**：字库是运行时从 `<storage>/todohelper/fonts/ui_cjk.ttf`
  加载的（**没有烘进固件镜像**），所以部署新字库是**拷文件而不是重新烧录** ——
  但也因此，"拷上去之后屏幕上真的没有方框了"这件事仍待目视确认。
- 墨墨云端模式与本地进度是**两套记账**：云端词匹配回本地词库后，本地的
  level / 复习间隔照常生效；匹配不上的词（`WORD_ID_CLOUD`）在设备上一评分就只留痕在账号侧，
  本地不记进度。这是刻意的取舍（不把云端 id 硬塞进本地进度键），但换回本地书时两边的数字
  不会合并。
- 方案 C 一旦开启就无法"撤销"已经推上去的词：接口只负责加词，没有反向删除。

---

## [1.2.0] — 2026-09-24

**系统流畅度优化（第一轮：消除锁内阻塞 I/O + 高频无效重绘）。** 需求条目没有变化，
改的是"界面跟不跟手"这件事。**没有破坏性变更**：HTTP API、NVS 键语义、存储格式全部不变。

根因一句话：**适配器在持有递归锁的情况下调用 `lv_timer_handler()`，所以所有 `lv_timer`
回调与控件事件回调都在锁内运行**，回调里任何同步 I/O 都会冻结整个 UI。详见新增的
`AGENT.md §9.0.1.1`（流畅度五条铁律）。

### Fixed
- **点"校时"会冻屏最多 10 秒**（`page_calendar` / `page_settings`）：点击回调直接调
  `calendar_sync_ntp(0)` → `esp_netif_sntp_sync_wait()`，持锁等待网络往返；而且因为
  `ui_post_event()` 当时要取同一把锁，**整个事件系统一起冻住**（SSE、待机表情、
  各服务的事件消费者全部停摆）。
- **每次单词评分都会卡一下**（`page_word` → `word_review` → `word_save_progress`）：
  持锁做 cJSON 序列化 + SD 卡整文件重写（open→write→remove→rename）。设置页的
  "每日单词数 ±5"、时区切换（NVS flash 写）同理。
- **设置页的 250 ms 滑杆定时器永不释放**：句柄没保存、页面隐藏后仍以 4 Hz 重写 4 个标签。
  现在保存句柄、`on_hide` 暂停、`on_show` 恢复，且值没变就不写。
- **上机实测的一次 `interrupt wdt timeout`**（`MCAUSE=0x18`，两核栈都在
  `vListInsert`/`xQueueSemaphoreTake`；触发条件是"WiFi 切换期 DNS 失败 + 通知突发"）：
  事件排空对每个节点调一次 `lv_async_call()`，打满其小固定池后退化为反复 malloc/free。
  改为在排空回调内直接派发（见 Changed）。

### Changed
- **事件投递改为无锁队列**（`ui_core.c`）：`ui_post_event()` 不再取 LVGL 锁，只把节点挂到
  单链表（短临界区），由 ui_core 自己的 20 ms `lv_timer` 在 LVGL 任务内排空并派发。
  队列上限 64，满了丢事件并告警（丢通知可接受，阻塞发布者不可接受）。发布者
  （事件循环 / 各 worker）与渲染任务彻底解耦，不再有双向阻塞。
- **新增异步 API**：
  - `calendar_sync_ntp_async()` + `CALENDAR_EVENT_SYNC_RESULT` 事件；校时跑在按需创建的
    `th_ntp` 任务（3072 B / prio 4）上，UI 用 toast 呈现结果。
  - `word_save_progress_async()`：600 ms 合并窗口，连续评分 / 连点只写一次卡；
    `word_review()` / `word_set_daily_count()` / `word_reset_progress()` 全部改走它。
  - 时区 NVS 提交改由一次性任务 `th_tz` 执行（flash 写会短暂关闭 cache）。
- **所有周期性 label 刷新加脏检查**（文本 / 字段不变则不写；`lv_label_set_text*` 即使文本
  相同也会 invalidate 对象并触发重排）：状态栏 4 个标签、首页 summary 与时钟、日历时钟、
  WiFi 状态块、设置页信息块。状态栏此前每秒无脑重写 4 标签 + 4 次改色。
- `calendar_sync_ntp()` 与 `word_save_progress()` 的**头注释明确标注"禁止在 LVGL 任务调用"**，
  避免后来人再把同步版本接回 UI 路径。
- **切页动画全部删除，改为同帧原子替换**（`ui_core`）。原来有 220/240 ms 的
  `translate_x`/`translate_y` + 整屏 `opa` 双向动画。删除理由：
  1. **正确性**：两个页面容器同尺寸且不透明，动画期间只要不完全重叠就会把上一页从缝隙里
     露出来；更糟的是**旧页的隐藏只依赖退场动画的完成回调**，而 `page_anim_reset()` 会
     `lv_anim_delete()` 掉那个动画（回调一并删除），于是"退场结束前切走或切回"就永久留下
     残影 —— 这正是用户报告的"旧页面残留/重影不消失"。
  2. **成本**：整屏 800×480 alpha 动画让每个像素走软件混合路径十几帧。
  新增 `pages_show_only()`：每次切页把其余容器复位并隐藏，把"任意时刻只有一个页面容器可见"
  这条不变量显式钉死（不再依赖动画回调的时序）。
  副作用（已记录在 `idle_face/README.md`）：`idle_face_standby_exit()` 的睁眼过冲因此
  **在线下不再可见**，因为待机页同帧就消失了。这是为切页正确性付出的代价，不是 bug。

### Fixed
- **切页重影**（用户实测报告）：见上方 Changed。

### Added
- **待机动画新增四层连续/反射性动作**（`idle_face`）。此前所有层（眨眼/注视/扫视/呼吸/
  自发表情/困倦/瞳孔缩放/整脸漂移）都是**离散事件**，事件之间眼睛完全静止，盯久了仍能看出
  "在摆姿势"。四层全部是加法、有界、零分配（只扰动 `apply_params()` 已算出的值）：
  1. **连续视线游移**：两轴 Lissajous 缓慢漂移，频率故意不可通约，路径永不闭合；
  2. **眼睑回弹**：眨眼睁开后眼睑过冲 5.5% 再回落（260 ms），不再是"到位即停"；
  3. **注意力提振**：每 17–46 s 一次，眼睛放大 + 瞳孔收缩约 520 ms，像"注意到什么"。
     不改表情状态，所以读起来是反射而非情绪；
  4. **眨眼不对称**：30% 的眨眼两片眼睑深浅不同，且哪只眼更深随机。
  四层都会在任何真实表情到来时复位（否则进行中的 perk 会把 ERROR 脸拉宽）。
- **待机动画再增三层，打破"两只眼一起动"**（同样零分配、有界）：
  5. **呼吸联动**：呼吸的正弦同时把整对眼上下抬降 1.6 px。复用已算好的
     `breath_phase`，所以不存在第二个时钟，两者不会走散；
  6. **双眼扫视错峰**：微扫视时一只眼带衰减偏移，约 60 ms 后跟上，两眼从不完全同步。
     哪只眼迟到每次重抽（否则同一只眼总慢半拍，规律本身成为破绽）；
  7. **困倦点头**：困倦度 ≥ 0.55 后偶尔眼睑慢慢合上再抬起（520–900 ms）。
     曲线故意不对称（前 35% 合上、后 65% 抬起），才像"抗不住睡意"而非慢眨眼。
     三道门闩（困倦度阈值 / 8–26 s 随机间隔 / 45% 概率）让它保持为事件而非节奏。
- **`CONFIG_TODOHELPER_FPS_PROBE`**（默认关）：打开后状态栏的 1 Hz 定时器每秒打一行
  `TH:ui_core: fps N`，用于用数据而非印象判断流畅度。

### Fixed
- **切页重影**（用户实测报告）：整页过渡动画被完全移除。应用户要求切页改为**同帧原子替换**，
  详见下方 Changed 与 `AGENT.md §9.0.1.1`。
- **待机时眼睛发灰**：待机亮度默认值 20 → 100。眼睛本身一直是纯白
  （`UI_COLOR_IDLE_FG=0xFFFFFF`），发灰是背光被降亮造成的。设置页「待机亮度」滑杆保留，
  想调暗仍可用。
- **一次性 NVS 迁移**（`brt_migr` 标记位）：旧设备 NVS 里的 `idle_bright=20` 会盖过新默认值。
  用标记位而非直接 `erase` —— `nvs_erase_key()` 对不存在的 key 也返回 `ESP_OK`，
  无保护地调用会**每次开机都执行**，从而抹掉用户后来设置的亮度（实测复现）。

### 实测（COM34，插卡 `root=/sdcard`）
- 冷启动 ×4：`abort=0`、9 模块全 ready、`boot complete internal 64 KB (largest 20 KB)`、
  `int-low 52 KB` —— 与优化前的 67/24/55 KB 基本持平，说明异步化与新增动画没有吃掉内部 RAM
  （新任务都是按需创建、平时不占栈；新动画无新对象、无新定时器）。
- 触发条件复现 ×3（DNS 失败 + 12 路并发写 + weather/calendar 通知）：0 panic。
- HTTP 端到端：8 路并发 POST 全部落库、GET/DELETE 正常，设备稳定。
- **关键验证**：3.48 s 的 `POST /api/v1/weather/refresh` 进行期间，5 个 `/api/v1/todos`
  请求全部约 60 ms 返回（改前会排队到超时）。
- **待机动画**：打开 FPS 探针实测稳定 **28~30 fps**（设计值 `IDLE_FACE_TICK_MS=33`），
  无掉帧；用临时 INFO 探针确认新层确实执行：`attention perk` 与 `idle mood` 各触发 5 次，
  且困倦度正常累积（15%→28%→49%→67%）；另一轮 250 s 窗口确认
  **困倦点头按设计门闩触发**（第一次 `drowsy 70%`、第二次 `86%`，时长 690/865 ms，
  即它会等困倦度积累而不是按时钟乱放）。
- 用户目视确认：切页无残留、待机全亮纯白、新动画正常。

---

## [1.1.0] — 2026-09-23

**待机动画与开机交接动画的增强。** 需求条目没有变化，改的是"看起来像活的"这件事。

### Added
- **待机时的慢动作三层**（`idle_face`，全部只改已有对象属性：零新对象、零分配）：
  1. **自发表情**：每 13–34 s 随机演一个 320–1100 ms 的表情（HAPPY / SLEEPY / LISTENING /
     THINKING / SPEAKING），优先级 `眨眼 > 通知/AI 表情 > 自发表情 > 基础状态`，
     绝不超出自己的时长，也不会在注视/扫视飞行途中启动；
  2. **困倦度** 0→1：无人交互约 2.5 分钟攒满 —— 眨眼更密（间隔 ×0.65）更慢（时长 ×1.6）、
     眼睛矮 10%、视线下垂 5 px；任何真实交互（通知/AI 表情、唤醒）立刻清零，
     **自发表情不清零**（那只是发呆；第一版每次发呆都清零，实测 `drowsy` 永远在 0–3%）；
  3. **瞳孔缩放**（5–11 s 重抽 0.91–1.14 的缓慢随机游走，LISTENING 再放大 6%）与
     **整脸 ±3/±2 px 缓慢漂移**（两条不相干频率正弦合成；表情占用时缓动归零，
     保证 ERROR 的 X 线与眼睛始终对齐）。
- 眨眼/注视的多样性：28% 的眨眼只眯到 40–62%、9% 是 240–380 ms 的慢眨、
  22% 的注视结束后立刻向另一侧再看一眼（幅度 55–80%）。
- **切页改成交叉淡入**（`ui_core`）：新页面 `translate_x 28→0` + 淡入（220 ms ease-out），
  旧页面 `translate_y 0→-16` + 淡出（240 ms ease-in），**动画结束才加 `HIDDEN`**。
  开机日志 → 主界面因此不再是一瞬间的硬切；页面也第一次有了"离场动画窗口"。
- 开机页状态行加**动画省略号**（每 420 ms 多一个点），启动过程不再像卡死。

### Fixed
- **`idle_face_standby_exit()` 是死代码**：它要求"当前处于 SLEEPY 姿态"，而
  `standby_enter()` 早已改成不闭眼，于是恒返回 `ESP_ERR_INVALID_STATE`，那段睁眼过场
  从未执行过。现在只要求没有**仍然有效**的表情占用。
- **首次进待机被静默拒绝**：动画器定时器是待机页**创建时**才启动的，所以页面创建那一刻
  可能还挂着一个几分钟前就该过期的临时表情（实测：t=7.7 s 的 2.5 s `wifi_connected`
  表情在 t=82 s 仍被当成"有效"）。现在 `standby_enter/exit` 都先调 `override_expire_due()`
  把已过期的清掉。
- 开机页显示的固件版本一直是 **`0.1.0`**：它读 `CONFIG_APP_PROJECT_VER`，而该符号只在
  `CONFIG_APP_PROJECT_VER_FROM_CONFIG` 打开时才存在。现在与设置页一致，用
  `esp_app_get_description()->version`（即 `version.txt`）。

### Verified（真机 COM34，插卡 `root=/sdcard`）
- 冷启动：0 panic、9 个模块全部 ready、`device/info` 的 `version` = `1.1.0`、
  内部 RAM `int-low 55 KB`（新动画没有增加内部 RAM 压力）。
- 200 s 静置：`idle timeout reached` → `standby enter (face stays awake)`（**不再被拒绝**）→
  自发表情实测 4 次，类型与时长各不相同（SPEAKING 353 ms、HAPPY 416 ms、LISTENING 828 ms、
  SLEEPY 633 ms），间隔 19.8–29.3 s（设计区间 13–34 s）；困倦度 15% → 29% → 42% → 61% 单调上升。
- **主观观感已由用户目视确认（2026-09-23，"可以了"）**：三种慢动作自然、退出待机时的睁眼
  可见、开机日志 → 主界面的淡入符合预期，无需再调参。

---

## [1.0.0] — 2026-09-23

**首个编号版本。** 第二轮 8 项需求全部完成，两个阻塞性缺陷定位到真实根因并修复，
真机（ESP32-S31-Korvo，COM34，插卡 `root=/sdcard`）验证通过；四项只能靠人眼确认的
体验项也已由用户确认正常。

### Added
- `version.txt`（= `1.0.0`）：固件版本从此可追踪，并出现在设备「设置」页顶部
  （`固件 1.0.0 · IDF v6.1`）、`GET /api/v1/device/info` 的 `version` 与 app descriptor 里。
- `components/sys_utils/src/sys_json.c`：`sys_json_use_psram()` 把 cJSON 的分配改成
  **先 PSRAM、失败回退默认堆**（`cJSON_InitHooks`）。这是插卡启动崩溃的修复本体。
- `sys_heap_log()` 新增 **`int-low`** 列（内部 RAM 历史最低水位），替代原来被 12 MB PSRAM
  主导、永远不动的 `min` 列 —— 这一类"内部 RAM 被瞬时抽干"的 bug 从此一眼可见。
- 单词书解析诊断：`book tree alive: internal N KB free`、`loaded 833 words from '...' (120311 B)`。
- SSE 每个订阅者一个流式任务（`sync_server.c` 的 `sse_client_task`），
  以及"挂着流时普通请求必须仍然可用"的回归测试步骤。

### Fixed
- **插 SD 卡即崩溃重启循环**（阻塞级）。真因不是此前记录的"crypto 锁惰性初始化竞态"，
  而是：`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=4096` 让 ≤4 KB 的分配优先落在内部 RAM，
  而解析 546 KB / 833 词 / 约 7000 个 cJSON 节点的词库把 ~107 KB 内部空闲抽到接近 0；
  同时刻正在连网的 WiFi 驱动调用 `esp_timer_create()`（`MALLOC_CAP_INTERNAL`，**不许回退
  PSRAM**）拿到 `ESP_ERR_NO_MEM`，外面包着 `ESP_ERROR_CHECK` → abort。拔卡时解析的是内置
  32 词小词库，故"只有插卡才崩"。
  验证：插卡冷启动 ×3，`abort=0/3`、`TH:app: ready 3/3`、词库 3/3 加载成功。
- **SSE 长连接冻住整个 HTTP 服务器**（用户实测：页面显示"推送：实时推送中"却"设备不可达/
  读取失败"）。`esp_http_server` 的 URI handler 在唯一 httpd 任务里串行执行，而
  `/api/v1/events` 是"不返回"的循环，于是挂上 1 个订阅者后 `accept()` 都不再执行
  （ping 通、TCP 全超时）。改为 `httpd_req_async_handler_begin()` + 每客户端任务。
  验证：挂 3 条流时 `GET /` 仍 200/42 ms、第 4 条流 503、`POST /api/v1/todos` 后流内收到
  `event: todo_changed`、客户端退出后 `sse_clients` 归 0。

### Changed
- SSE 并发上限 **4 → 3**（`SYNC_SSE_MAX_CLIENTS`）：每个订阅者占 1 个 httpd 会话槽（共 5）
  加 1 个 3 KB 任务，必须给页面与 REST 留槽；网页相应文案同步更新，超限仍优雅降级到 15 s 轮询。
- 删除 `main/app_main.c` 里"启动期预初始化 crypto 锁"的代码 —— 它出自被推翻的归因、实测无效，
  留着只会误导后来人。
- `word_service` 的 `items[]` / `progress[]` 改为显式
  `heap_caps_*_prefer(..., MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT)`。
- 文档全量回改：根 `README.md` 由上游 factory_demo 说明改写为 ToDoHelper 说明；
  `AGENT.md §9.0.1` 从"三个自伤 bug"扩为四个（新增 HTTP 长连接 handler）；
  `AGENT.md §9.0.5` 重写为实测根因并保留两处误读作为教训；`AGENT.md §8` 基线表更新为本机实测值；
  `docs/HANDOVER.md`、`docs/API.md`、`docs/TODOHELPER_FRAMEWORK.md`、
  `docs/TODOHELPER_REQUIREMENTS.md` 与相关组件 README 同步。

### Verified（真机）
- 插卡冷启动 ×3：0 panic、9 模块 ready、`TH:app: ready (storage=/sdcard)`、词库 833 词。
- 启动结束内部 RAM：`internal 67 KB / largest 24 KB / int-low 55 KB`。
- 端到端：`GET /api/v1/words/stats` → `book=cet6 total=833`；`GET /api/v1/wifi/status` → connected；
  `POST+GET /api/v1/wifi/scan` → 22 个 AP 且设备存活；网页 `GET /` 200/65 ms。
- 人眼确认（用户）：待机小眼睛保持睁眼并按时眨眼/扫视；开机 3 秒滚动日志顺畅；
  待办页勾选/删除按钮可用且不误触；网页刷新后状态与列表正常、推送与页面共存。

### Known gaps
- `/api/v1/ai/chat/stream` 与阻塞版 `/api/v1/ai/chat` 仍是同步 handler：一次 AI 回复期间
  整台设备的 HTTP 会不可用（网页不用这两个接口，所以不影响上位机）。**用户决定本轮先不动**，
  修法记录在 `AGENT.md §9.0.1` 与 `docs/HANDOVER.md §7`。
- 网页 WiFi 配置面板未做（设备端 7 条 `/api/v1/wifi/*` 路由已就绪）。
- 语音 ASR/TTS 端点选型未定（录音回放本身可用）。
- CET-6 词库是 833 条自编精选子集，不是官方约 2000 词表。

---

## 无版本号阶段（0.1.0 … 0.9.0，按提交顺序）

编号版本之前的工作，按时间顺序（提交见 `docs/HANDOVER.md §6`）：

1. **需求书全量实现 + 文档回改**：`docs/TODOHELPER_REQUIREMENTS.md` v0.5，含 15 处实现偏差记录。
2. **硬件 bring-up 与内存优化**：大量数据改放 SD 卡；UI 参考官方工程；待机动画参考 esp-vocat；
   字体放 SD 解决"中文方框"；烧录提速。
3. **一批现场 bug**：WiFi 扫描崩溃、连接崩溃、日志可读性、键盘样式统一、日历排版、
   天气页显示 "Text"、待机/唤醒行为、待机后设备失联。
4. **天气纯 IP 定位**：去掉手输城市、修 `lat/lon=0` 解析、默认城市设为南昌。
5. **性能与体验**：烧录 147.9 s → 31.6 s（4.7×）；丰富待机动画；单词书 CET-4 → CET-6。
6. **第二轮收尾 8 项**（`561a591`）：待办同步排查、待机眼睛动画、cet6 词库、SD 卡资源、
   设备端待办保留勾选/删除、网页上位机重写、开机屏幕滚动日志、子 agent 分工与文档同步。
7. **字库移出 app**（`162ba2d`）：镜像 4.16 MB → 2.94 MB，烧录 43.6 s → 31.6 s；
   字库改为只从 `<storage>/todohelper/fonts/ui_cjk.ttf` 加载。
8. **交接与两次根因更正**（`0936a27` → `b4d7683` → `86ba312`）：
   交接文档重写；把插卡崩溃从"crypto 锁竞态"更正为"JSON 解析抽干内部 RAM"并修复；
   把 SSE 冻住服务器的问题修复（详见 1.0.0 的 Fixed）。
