# AGENTS.md

本仓库（**ToDoHelper**）面向 AI 与开发者的工作手册：当前架构、构建与烧录命令、必须保留的补丁与约束、工程红线及排错速查。

> 优先级：**代码实际行为 > 本文件 > `docs/` 设计文档**。
> 当前版本见根目录 `version.txt`（`2.6.0`），变更历史见 `CHANGELOG.md`，接口细节见 `docs/API.md`。

---

## 1. 项目概览

- **硬件**：ESP32-S31-Korvo（RISC-V 双核，800×480 RGB 触屏，~310 KB 内部 RAM / ~12.4 MB PSRAM / 16 MB Flash）。
- **框架**：ESP-IDF **v6.1.0** + LVGL **9.5.0** + `espressif__esp_lvgl_adapter` **0.5.3**（已打本地补丁，见 §4）。
- **外部 BSP**：`..\common_components\esp32_s31_korvo`（**只读，禁止修改**；覆盖配置需抢先调用 `esp_lv_adapter_init()`）。
- **核心能力**：
  - 暗黑画廊 Bento UI（首页 / 双栏待办常显看板 / 天气 / 双栏日历 / 番茄专注 / 单词 SSP-MMC / AI 对话 / 左右滑双页站点动态（博客 & GitHub 热力图）/ 双栏设置中心 / 可定制待机程序化小眼睛）。
  - 顶部状态栏含 Wi-Fi、存储、系统遥测（内部 RAM / CPU / FPS）、居中时钟、天气与同步状态。
  - 局域网 HTTP + mDNS（`todohelper.local`）+ SSE 推送 + 内嵌 Web 控制台 + 公网 WSS 中转（`cloud_relay`）+ `mobile_app/` 配套移动端。
  - AI 对话（DeepSeek，支持 `deepseek-chat` Function Calling 控制待办/番茄钟/设备/生词本）。
  - 语音：本地离线唤醒词「你好小智」（`esp-sr` WakeNet10，可在设置页开关释放内存）、DeepSeek 原生 ASR 直连（60 s 上限 + 2.5 s 静音自动截断，兼容自定义 `asr_url`）、可配置 HTTP TTS 端点（DeepSeek 原生 TTS 待办）。
  - 设置页支持永不休眠（`idle_timeout=0`）、夜间护眼、唤醒词开关、OTA 升级等。

---

## 2. 组件结构与分层依赖

```text
L5  ai_service, voice_service, cloud_relay
L4  sync_server, idle_face, ui_pages, ota_service, debug_shell
L3  wifi_manager, todo_manager, focus_service, weather_service, calendar_service, word_service, site_service
L2  ui_assets, ui_core
L1  http_router, storage_manager, bsp
L0  sys_utils
--------------------------------------------------> 依赖只能向下
```

- L3 业务组件之间**不得**互相 `REQUIRES`，统一通过 `sys_utils` 事件循环或 `sys_notify()` 通信。
- HTTP 路由由各业务组件向 L1 `http_router` 反向注册，`sync_server` 只负责生命周期与鉴权。
- `ui_pages` 为组合层，可依赖任意非 UI 组件；业务组件不得依赖 `ui_core` / `ui_assets` / `idle_face`。
- `components/esp_cam_sensor` 为 Korvo BSP 所需的本地覆盖组件；`mobile_app/` 为独立 Flutter + `prism_ui` 移动端工程。

---

## 3. 本机环境与常用命令

| 项 | 值 |
|---|---|
| IDF 路径 | `D:\ESP-IDF\v6.1\esp-idf`（v6.1.0） |
| PowerShell Profile | `C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1` |
| Python Venv | `C:\Espressif\tools\python\v6.1\venv\Scripts\python.exe` |
| 开发板串口 | **COM34**（CP210x；COM26 非本板） |

### 3.1 构建

```powershell
# PowerShell（推荐，封装了 MSYS 环境清理与日志重定向，退出码准确）
.\tools\build.ps1 build

# Git Bash
bash tools/build.sh build
```

- 改动 `assets/ui/`、增删组件或修改 `idf_component.yml` 后需执行 `.\tools\build.ps1 reconfigure`。
- 编译标准：`Project build complete.` 且 0 警告（`-Werror` 开启）。

### 3.2 烧录（**必须用 `tools/flash.ps1`，勿用 `idf.py flash`**）

> `idf.py flash` 对 `esp32s31` 硬编码 `--no-stub`，在当前 esptool v5.4 + S31 组合下会误报芯片型号失败且速度慢 3 倍。

```powershell
. 'C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1' | Out-Null
.\tools\flash.ps1 -NoBuild        # 921600 + stub 压缩烧录（读取 build/flash_args）
.\tools\flash.ps1 -Monitor        # 构建 + 烧录 + 打开监视器
```

### 3.3 调试与工具

```powershell
# 复位并抓取串口日志（脚本化替代 idf.py monitor）
& 'C:\Espressif\tools\python\v6.1\venv\Scripts\python.exe' tools\monitor_capture.py --port COM34 --seconds 30 --out build\boot.log

# 远程 UI / 设备调试 shell（需开启 debug_shell）
bash tools/dsh.sh page settings

# 重新生成 CJK 子集字库（默认 GB2312 一级 3755 字 + IPA，自带 validate_font 校验）
& 'C:\Espressif\tools\python\v6.1\venv\Scripts\python.exe' tools\gen_cjk_font.py
```

---

## 4. 必须保留的补丁与依赖约束

1. **`patches/esp_lvgl_adapter_idf61_support.patch`**
   - `esp_lvgl_adapter 0.5.3` 在 IDF < 6.2 时引用已删除的 `esp_async_fbcpy.h`，而 IDF v6.1 已改用 `esp_async_color_convert.h`。
   - 若 `managed_components/espressif__esp_lvgl_adapter` 被重新拉取，必须重新应用：
     ```bash
     git apply -p1 patches/esp_lvgl_adapter_idf61_support.patch
     ```
2. **依赖版本锁定（`main/idf_component.yml`）**
   - `espressif/esp-sr: "==2.6.0"` 与 `espressif/esp-dl: "==3.3.15"` 必须配套锁定（`esp-dl 3.3.16` 移除了 `cmake/compile_register.cmake`，会导致 `esp-sr 2.6.0` 构建失败）。
   - ESP-IDF v6.1 无内置 `json` 组件，一律依赖 `espressif/cjson`（组件名 `cjson`）。

---

## 5. 分区布局与发版规范

### 5.1 16 MB Flash 分区表（`partitions.csv`）

| 分区 | 偏移 | 大小 | 说明 |
|---|---|---|---|
| `ota_0` / `ota_1` | `0x20000` / `0x400000` | `0x3E0000` / `0x410000` | 双 OTA 槽位，app 上限受较小槽位 **3.875 MB** 约束（当前 ~3.33 MB，余量 ~14%） |
| `storage` | `0x810000` | `0x200000` (2 MB) | 片内 LittleFS（无 SD 卡时的回退存储） |
| `model` | `0xA10000` | `0x400000` (4 MB) | `esp-sr` 唤醒模型分区（`srmodels.bin`） |
| `assets` | `0xE10000` | `0x1F0000` (~1.9 MB) | `esp_mmap_assets` 打包的 PNG 图标 + 零拷贝 mmap 中文字体 `ui_cjk.ttf` |

### 5.2 版本号与公网脱敏

- 固件版本唯一来源为 `version.txt`（三段式：破坏性/存储/API 变更升 MAJOR；新增用户功能升 MINOR；修 bug/优化升 PATCH）。
- 推送到公网仓库前确保无真实凭据、无真实热点 SSID/网段/未打码 MAC、无跟踪的 `.log`/`.bin`/`.elf`。

---

## 6. 工程红线与避坑铁律

### 6.1 内存与任务栈（本板最紧张的资源是 ~310 KB 内部 RAM）
- **`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=4096`**（不可删）：防止 Wi-Fi 小分配抽干内部 RAM 导致 mDNS/I2S/SD DMA `ESP_ERR_NO_MEM`。
- **LVGL 缓冲走 `ESP_LV_ADAPTER_TEAR_AVOID_MODE_TRIPLE_FULL`**：复用 PSRAM 帧缓冲，内部 RAM 占用为 0。
- **凡可能写 Flash / NVS 的任务，栈必须在内部 RAM**（`stack_in_psram=false`）：写 Flash 时会关 cache，PSRAM 栈会立刻触发 `esp_task_stack_is_sane_cache_disabled()` 崩溃。LVGL 渲染任务栈需 ≥ **32 KB**（FreeType 光栅化需求）。
- **后台工作线程默认按需创建 + 空闲自删（`vTaskDelete(NULL)`）**：避免长期闲置占用内部 RAM（`todo_manager` / `word_service` / `focus_service` / `calendar_service` / `wifi_manager` / `page_word` 均已遵循）。
- **大缓冲与批量 JSON 走 PSRAM**：外部 JSON 解析一律调用 `sys_json_parse(json, max_depth)`（避免深层嵌套爆栈），且启动期已通过 `sys_json_use_psram()` 将 cJSON 挂钩到 PSRAM。

### 6.2 UI 与 HTTP 并发规则
- **LVGL 线程安全**：任何 LVGL API 必须在 LVGL 任务内或持有 `ui_lock()` 时调用；跨线程更新走 `ui_run_async()` / `ui_event_bind()`。
- **禁止在 LVGL 回调里做阻塞操作**（写 NVS/SD、网络请求、打开/关闭音频或 WakeNet 均须交给独立后台任务）。
- **严格脏检查**：所有定时刷新（状态栏、时钟、卡片）写文本/样式前先对比缓存，未变化不触发重绘。
- **重型页面 `on_hide()` 释放动态内容**，保留轻量外壳，`on_show()` 从内存缓存重建。
- **`esp_http_server` 长耗时/流式 handler 必须异步化**：使用 `httpd_req_async_handler_begin()` 交由独立任务处理，结束必调 `httpd_req_async_handler_complete()`，否则阻塞整个 httpd。
- **HTTPS 任务栈 ≥ 8 KB**：`esp_http_client` 的 mbedTLS 握手直接消耗调用者栈。
- **`ui_dialog_confirm()` 回调里先做业务再 `lv_msgbox_close()`**：同步删除会中止同次点击的后续回调。

### 6.3 不可删的 `sdkconfig.defaults` 配置
1. `CONFIG_LOG_MAXIMUM_LEVEL_VERBOSE=y`（且 `LOG_MAXIMUM_EQUALS_DEFAULT=n`）：规避 esp32s31 + XIP PSRAM 下 `sections.ld` `.rodata_wlog_*` 链接报错 `cannot move location counter backwards`。
2. `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=4096`。
3. FreeType 配套项（`LV_USE_FREETYPE` / `ESP_LVGL_ADAPTER_ENABLE_FREETYPE` / `SMALL_RENDER_POOL` / `MINIMAL_BUILD`）与 32 KB 内部渲染栈。

### 6.4 硬件与存储约束
- **无 RTC**：断电不走时，SNTP 校时前 `sys_time_ts()` 返回 0，UI 需明确显示未同步。
- **无背光 PWM 脚（NC）**：软件调光通过 `lv_layer_top()` 非点击黑色遮罩实现。
- **SD 卡优先（`/sdcard/todohelper/`），拔卡回退片内 LittleFS**：FatFs `mkdir` 对已存在目录返回 `EINVAL`（非 `EEXIST`），`f_rename` 不覆盖已存在目标，原子写须走 `storage_manager` 接口。
- **GPIO20~25 与 SPI NAND 复用**：使用 SD 卡时不可同时启用 SPI NAND。
- **`assets/ui/` 必须保持扁平目录**（不可建子目录），天气图标前缀命名 `w_*.png`。

---

## 7. 高频排错速查

| 症状 | 原因与处理 |
|---|---|
| `fatal error: esp_async_fbcpy.h: No such file` | §4 补丁被覆盖，重新 `git apply -p1 patches/esp_lvgl_adapter_idf61_support.patch` |
| `compile_register.cmake` not found (`esp-sr`) | `esp-dl` 漂移到 3.3.16+，确保 `main/idf_component.yml` 锁定 `espressif/esp-dl ==3.3.15` |
| `sections.ld: cannot move location counter backwards` | `sdkconfig.defaults` 中 `LOG_MAXIMUM_LEVEL_VERBOSE` 丢失，见 §6.3 |
| `idf.py flash` 报 `This chip is ESP32-S3, not ESP32-S31` | `idf.py` 硬编码了 `--no-stub`，改用 `.\tools\flash.ps1 -NoBuild` |
| `ESP_ERR_NO_MEM` 但总空闲有数 MB | 看的是 PSRAM；实际是内部 RAM 碎片化，检查 `SPIRAM_MALLOC_ALWAYSINTERNAL=4096` 与最大连续块 |
| 崩溃日志 `esp_task_stack_is_sane_cache_disabled()` | 在 PSRAM 栈任务里触发了 NVS/Flash 写，将任务栈改回内部 RAM |
| 网页无法打开但 `ping` 通 | 某个阻塞/SSE handler 占住了单线程 httpd，改用 `httpd_req_async_handler_begin()` |
| 随机 panic（Load access fault / Stack protection） | LVGL/HTTPS 任务栈过小（LVGL 需 32 KB，HTTPS 需 ≥ 8 KB） |
| 部分汉字显示方框 / 音标空白 | 字库未加载或未合并 IPA；确认 `assets` 分区已烧录或运行 `tools/gen_cjk_font.py` |
| `tools/build.sh` 日志为空但退出码 0 | MSYS 环境变量污染或把原生 exe 接进 PowerShell 管道，改用 `.\tools\build.ps1` |
