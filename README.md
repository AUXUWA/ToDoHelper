# ToDoHelper

**基于 ESP32-S31-Korvo 的智能桌面待办与学习助手**：集待办清单、番茄专注、天气、双栏日历、单词记忆（SSP-MMC）、AI 语音对话与待机小眼睛于一体，配备 800×480 暗黑画廊 Bento 触屏界面、内嵌浏览器控制台、公网 WSS 中继与配套移动端 App。

> **当前版本：`2.4.0`**（唯一版本来源为根目录 [`version.txt`](version.txt)，同时显示于开机页、「设置 → 设备信息」页、`GET /api/v1/device/info` 及固件 App Descriptor）。
> 架构约束与开发速查见 [`AGENTS.md`](AGENTS.md)，版本演进见 [`CHANGELOG.md`](CHANGELOG.md)，HTTP 与组件接口见 [`docs/API.md`](docs/API.md)。

---

## 核心特性

### 暗黑画廊 Bento 触屏 UI（800×480，LVGL 9.5 + FreeType 矢量中文字库）

| 模块 | 当前能力 |
|---|---|
| **顶部状态栏** | Wi-Fi 状态、存储图标、实时系统遥测胶囊（内部 RAM / CPU / FPS）、居中时钟、天气摘要与云同步状态 |
| **首页仪表盘** | 今日待办主卡 + AI 对话 / 单词 / 日历 / 站点动态 4 联功能卡与天气/专注/WiFi/设置导航磁贴 |
| **站点动态（博客 & GitHub）** | 基于 `lv_tileview` 左右滑双页：左页展示自动拉取解码的 `60×60` 圆形真实头像与单对象自绘超大 GitHub 热力图（近 6 月 `22×22` 大格 / 全年全景切换、月份刻度、点击查日）；右页展示个人博客最新文章列表与全文摘要弹窗（支持 JSON Feed + RSS 自动回退与 SD 离线缓存） |
| **待办清单** | 双栏常显看板，支持优先级/截止日展示、「未完成 / 今天到期 / 已完成」筛选、勾选与二次确认删除；网页端与移动端支持增删改查、批量操作与导入导出；落盘双槽原子写 + 断电恢复 |
| **番茄专注** | 独立专注/休息计时器、今日完成统计、支持通过 AI 语音/Function Calling 启动与控制 |
| **单词背诵** | 暗黑双栏 Bento 闪卡界面，内置 **SSP-MMC 间隔重复记忆引擎**，支持多词书（`.jsonl` / `.json`）与生词本、国际音标显示、助记与例句；可选对接墨墨背单词开放 API 云端队列与反向推词 |
| **AI 语音与对话** | 双栏 Bento 流式对话工作台，接入 **DeepSeek**（支持 `deepseek-chat` Function Calling 控制待办、番茄钟、生词本与设备设置，可切换 `deepseek-reasoner`）与待机小眼睛表情联动 |
| **离线唤醒与语音链路** | 本地离线唤醒词 **「你好小智」**（`esp-sr` WakeNet10，可在设置页随时开关以释放内存）；**DeepSeek 原生 ASR 直连**（最长 60 s 录音 + 2.5 s 静音自动截断，兼容自定义 `asr_url`）；可配置 HTTP TTS 播报端点 |
| **天气与双栏日历** | Open-Meteo 免 Key 实时天气 + 预报 + IP 定位 + 缓存降级；SNTP 自动校时（支持 POSIX 时区）+ 月历网格（含待办到期圆点与选中日详情） |
| **Wi-Fi 网络管理** | 双栏 Bento 布局：左侧实时连接状态、信号评级、IP/MAC/主机名、固定 IP 逃生「改回 DHCP」与断开操作；右侧 PSRAM 窗口化虚拟热点列表 + 按需弹出密码键盘浮层 |
| **双栏设置中心** | 按分类按需构建（显示与待机 / AI 与语音 / 时间与单词 / 网络与安全 / 设备信息），支持**永不休眠**（`idle_timeout=0`）、夜间护眼调光、唤醒词开关、HTTP 鉴权令牌与远程 OTA 升级 |
| **待机程序化小眼睛** | 11 种纯矢量程序化表情、4 种眼型 / 5 种配色 / 3 种信息层（纯净 / 时钟专注 / 极简仪表）、触控逗弄互动、原位语音浮层与隐藏时间开关 |

### 互联与远程管理

- **局域网 Web 控制台**：内置 HTTP Server + mDNS（`http://todohelper.local/`）+ SSE 实时推送，V2 单屏高密度 Bento 布局（左固定遥控/专注/遥测轨 + 右主舞台待办/配置/通栏 GitHub 热力图与博客），支持词书/待办管理、调试终端与固件 OTA（带开机回滚保护）。
- **公网中继与移动端**：支持 `cloud_relay` WSS 隧道远程访问；[`mobile_app/`](mobile_app/README.md) 提供独立前端与 Android（Capacitor）配套客户端。
- **存储与可靠性**：优先挂载 FAT32 SD 卡（`/sdcard/todohelper/`），无卡自动回退至片内 2 MB LittleFS；外部 JSON 统一限深解析并在 PSRAM 分配。

---

## 硬件与软件环境

| 项 | 说明 |
|---|---|
| **开发板** | **ESP32-S31-Korvo**（RISC-V 双核 320 MHz，800×480 RGB 触屏 + GT1151 触摸 + ES8389 音频 + SDMMC 4-bit） |
| **内存与闪存** | ~310 KB 内部 RAM / 16 MB PSRAM（~13 MB 可用堆）/ 16 MB Flash |
| **开发框架** | **ESP-IDF v6.1.0** + **LVGL 9.5.0** + `espressif__esp_lvgl_adapter 0.5.3` + `espressif/esp-sr 2.6.0` |
| **外部 BSP** | `..\common_components\esp32_s31_korvo`（**只读，禁止修改**） |
| **复用约束** | `GPIO20~25` 与 SPI NAND 复用，使用 SD 卡时不可启用 SPI NAND；无硬件 RTC 与背光 PWM（软件调光） |

### 16 MB Flash 分区布局（[`partitions.csv`](partitions.csv)）

| 分区 | 偏移 | 大小 | 用途 |
|---|---|---|---|
| `ota_0` / `ota_1` | `0x20000` / `0x400000` | `0x3E0000` / `0x410000` | 双 OTA 固件槽位（`-Os` 优化后当前固件 ~3.33 MB，余量 ~14%） |
| `storage` | `0x810000` | `0x200000` (2 MB) | 片内 LittleFS 回退存储 |
| `model` | `0xA10000` | `0x400000` (4 MB) | `esp-sr` 离线唤醒词模型分区（`srmodels.bin`） |
| `assets` | `0xE10000` | `0x1F0000` (~1.9 MB) | `esp_mmap_assets` 打包的 PNG 图标与零拷贝中文字库 `ui_cjk.ttf` |

---

## 快速开始

### 1. 构建固件

推荐使用仓库自带的封装脚本（自动隔离 MSYS 环境并保留完整日志与准确退出码）：

```powershell
# Windows PowerShell（推荐）
.\tools\build.ps1 build

# 改动 assets/ui/、增删组件或修改 idf_component.yml 后：
.\tools\build.ps1 reconfigure
```

```bash
# Git Bash
bash tools/build.sh build
```

> 若 `managed_components/espressif__esp_lvgl_adapter` 被重新拉取，需重新应用 IDF 6.1 兼容补丁：
> `git apply -p1 patches/esp_lvgl_adapter_idf61_support.patch`

### 2. 烧录固件

> **请勿直接使用 `idf.py flash`**：当前 ESP-IDF v6.1 对 `esp32s31` 硬编码了 `--no-stub`，在 esptool v5.4 下会误报芯片型号失败。请始终使用 `tools/flash.ps1`（921600 波特率 + stub 压缩烧录）。

```powershell
# 加载 ESP-IDF v6.1 PowerShell 环境后烧录（端口按实际修改，默认读取 scripts 配置）
. 'C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1' | Out-Null
.\tools\flash.ps1 -NoBuild        # 仅烧录已构建产物
.\tools\flash.ps1 -Monitor        # 构建 + 烧录 + 监视串口
```

### 3. 抓取串口日志与生成字库

```powershell
# 脚本化复位并抓取开机串口日志
python tools\monitor_capture.py --port <COMx> --seconds 30 --out build\boot.log

# 重新生成 CJK 子集字库（GB2312 一级常用字 + 国际音标 IPA，自带完整性校验）
python tools\gen_cjk_font.py
```

### 4. 访问上位机

设备连网后，在局域网浏览器访问 **`http://todohelper.local/`**，或使用设备「WiFi 网络 / 设置 → 设备信息」页展示的 IPv4 地址。

> **隐私与可选凭据**：DeepSeek API Key、墨墨背单词令牌、云中继令牌与 HTTP 鉴权密码均仅保存在设备 NVS 中（API 只写不回显、不记日志）；未配置时相关云端功能自动静默降级，本地待办/日历/天气/词书均可离线或免 Key 运行。

---

## 文档导航

| 文档 | 说明 |
|---|---|
| [`AGENTS.md`](AGENTS.md) | 开发者与 AI 工作手册：分层架构（L0–L5）、构建/烧录命令、必留补丁、内存与 LVGL 红线、排错速查 |
| [`CHANGELOG.md`](CHANGELOG.md) | 各版本详细变更记录 |
| [`docs/API.md`](docs/API.md) | 组件接口与全部 HTTP / SSE 路由规范 |
| [`docs/TODOHELPER_FRAMEWORK.md`](docs/TODOHELPER_FRAMEWORK.md) | 系统分层架构与事件/注册点设计 |
| [`docs/TODOHELPER_REQUIREMENTS.md`](docs/TODOHELPER_REQUIREMENTS.md) | 功能需求基线与实现说明 |
| [`docs/LOCAL_VOICE_PLAN.md`](docs/LOCAL_VOICE_PLAN.md) | 本地离线唤醒与语音链路设计 |
| [`docs/PERF_AUDIT_2.2.3.md`](docs/PERF_AUDIT_2.2.3.md) | 内存与性能实测审计记录 |
| [`mobile_app/README.md`](mobile_app/README.md) | 配套移动端工程构建说明 |

---

## 许可

应用层代码采用 SPDX `Apache-2.0` 许可（详见各源文件头）。第三方托管组件（`managed_components/`、`components/esp_cam_sensor`、外部 Korvo BSP）遵循其各自许可证；内嵌中文字库由 [`tools/gen_cjk_font.py`](tools/gen_cjk_font.py) 基于 NotoSansSC（OFL）构建。
