# ToDoHelper

运行在 **ESP32-S31-Korvo**（800×480 触屏）上的桌面待办与学习终端，配套内嵌局域网网页控制台、公网 WSS 中继和 Android 客户端（[`mobile_app/`](mobile_app/README.md)）。

当前版本：`2.6.0`（见 [`version.txt`](version.txt)）· 变更记录：[`CHANGELOG.md`](CHANGELOG.md) · 接口文档：[`docs/API.md`](docs/API.md)

## 功能

- **待办 & 番茄专注**：双栏看板、优先级/截止日筛选、专注计时器、双槽原子写防断电丢数据。
- **日历 & 课程表**：月历与课表左右滑动切换；课表支持周览/今日双视图、周次步进、单双周过滤、周末显示开关，网页与手机端可直接导入 WakeUp（`.wakeup_schedule` / `.ics`）和 JSON。
- **单词背诵**：内置 SSP-MMC 间隔重复记忆、多词书（`.jsonl`/`.json`）与生词本，可选对接墨墨背单词云端队列。
- **AI 与语音**：接入 DeepSeek（Function Calling 控制待办/课表/专注/生词本/设备），支持离线唤醒词「你好小智」（`esp-sr` WakeNet10，可随时在设置关闭释放内存）、ASR 语音识别与可配置 TTS 播报。
- **站点动态 & 天气**：左右滑查看 GitHub 贡献热力图（含头像）与个人博客文章；Open-Meteo 免 Key 实时天气与预报。
- **待机小眼睛 & 远程管理**：程序化矢量表情待机屏、夜间护眼、永不休眠；内置 `http://todohelper.local/` 网页控制台（支持 Wi-Fi OTA 升级与回滚保护）及基于 Flutter + `prism_ui` 的光学液态玻璃 Android 客户端（[`mobile_app/`](mobile_app/README.md)）。

## 硬件与环境

- **开发板**：ESP32-S31-Korvo（RISC-V 双核 320 MHz，800×480 RGB 触屏，~310 KB 内部 RAM / 16 MB PSRAM / 16 MB Flash）
- **依赖框架**：ESP-IDF v6.1.0 + LVGL 9.5.0 + `esp_lvgl_adapter 0.5.3` + `esp-sr 2.6.0`
- **存储**：优先挂载 FAT32 SD 卡（`/sdcard/todohelper/`），无卡自动回退片内 2 MB LittleFS
- **分区**：`ota_0` (3.875 MB) / `ota_1` (4.06 MB) / `storage` (2 MB) / `model` (4 MB) / `assets` (1.9 MB)，详见 [`partitions.csv`](partitions.csv)

## 构建与烧录

```powershell
# 构建固件（改动 assets/ui 或增删组件后先跑 reconfigure）
.\tools\build.ps1 build
.\tools\build.ps1 reconfigure

# 烧录（ESP32-S31 下勿用 idf.py flash，必须走 flash.ps1 的 stub 压缩模式）
. 'C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1' | Out-Null
.\tools\flash.ps1 -NoBuild
```

- 若重新拉取了 `managed_components/espressif__esp_lvgl_adapter`，需补打 IDF 6.1 补丁：
  `git apply -p1 patches/esp_lvgl_adapter_idf61_support.patch`
- 串口抓日志：`python tools\monitor_capture.py --port <COMx> --seconds 30 --out build\boot.log`
- 重建中文字库：`python tools\gen_cjk_font.py`
- 联网后在局域网浏览器打开 `http://todohelper.local/`（或设备设置页显示的 IP）即可管理数据与进行 Wi-Fi OTA。

## 文档与许可

- 开发规范、内存红线与排错速查：[`AGENTS.md`](AGENTS.md)
- 手机端构建与打包说明：[`mobile_app/README.md`](mobile_app/README.md)
- 应用层代码采用 **Apache-2.0** 许可；托管组件与外部 BSP 遵循各自许可证，中文字库基于 NotoSansSC（OFL）裁剪生成。
