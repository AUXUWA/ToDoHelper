# ToDoHelper Mobile (Flutter + Prism UI Optical Liquid Glass)

基于 **Flutter 3.50+ / Impeller** 与 **[prism_ui](https://pub.dev/packages/prism_ui)**（`concord-net/FlClash` 与 `Nyzeep/Orchestella-Studio` 同款光学液态玻璃引擎）重构的独立手机客户端。

## 液态玻璃架构亮点

- **真实 GPU 光学斜边折射与 RGB 色散**（`prism_ui/shaders/liquid_glass.frag`）：
  - 底部悬浮胶囊导航栏（`NavigationDock`）：按住或横向拖动时凸透镜弹起、果冻弹簧形变，实时放大并弯曲折射下方图标与文字。
  - 顶部悬浮控制栏（`LiquidGlass` + `GooSurface` + `TonalButtonGroup`）：设备切换胶囊与右侧水滴融合按钮组。
  - 滑动分段控制器（`SegmentedControl`）与开关（`Switch`）：拖动滑块/长按开关时抬起透明光学玻璃透镜。
  - 单 Pass 共享背板图集（`LiquidGlassHost`）+ 通知横幅（`BannerHost`）+ 堆叠缩放底部抽屉（`showSheet`）。
- **帧率护栏自动降档**（`lib/core/glass/optical_glass_frame_gate.dart`，借鉴 Orchestella Studio）：
  - 实时监测构建/光栅帧耗时（p90 + 掉帧率），连续 3 个窗口超预算自动由「极光折射 (Ultra)」降档至「标准折射 (Standard)」，也可在「设备 → 液态玻璃与外观」手动切换或重置。
- **FlClash 表面层级系统**（`SurfaceScope` + `seededColorScheme`）：
  - 页面/卡片/子块靠亮度阶梯自然分层（无多余边框），支持跟随系统 / 深色 / 浅色 / 纯黑 OLED、4 种色彩风格（鲜明 / 微醺 / 柔和 / 单色）与 6 组动态种子色。

## 完整功能对等

- **多设备管理 + 串行 FIFO 请求队列 + SSE 实时推送**：严格遵守 ESP32-S31 5-socket 预算，快队列（控制/待办/状态）与慢队列（AI/TTS）隔离。
- **遥控（Remote）**：程序化矢量待机小眼睛（`IdleEyes`）、非对称双栏天气/今日概览 Bento、Control Center 液态亮度滑条、番茄专注倒计时圆环、9 宫格画面直切、8 种待机眼神表情、温度区间预报条与站点动态（GitHub 热力图 + 博客）。
- **日程与课表（Todos & Schedule）**：周/月可折叠日历与 Inset-Grouped 待办列表、课程表周览/今日视图，底部弹窗支持粘贴导入 WakeUp（`.wakeup_schedule`）、iCalendar（`.ics`）与 JSON。
- **词库（Words）**：SSP-MMC 闪卡复习（流畅揭晓动效 + 离线缓存自动回传）、词书切换、生词本管理、桌面推词朗读、每日配额设置。
- **AI & 语音（AI / Voice）**：DeepSeek 对话（悬浮玻璃输入胶囊、复制、清空）与 8 语气远程 TTS 播报。
- **设备（Device）**：含交互式实时折射透镜预览（`GlassPreviewStrip`）的液态玻璃控制台、硬件遥测、NTP 校时、夜间护眼开关、WiFi 扫描配网与安全二次确认重启。

## 开发与打包 APK

```powershell
# 如需国内镜像可按需配置 PUB_HOSTED_URL / FLUTTER_STORAGE_BASE_URL
cd mobile_app
flutter pub get
flutter analyze
flutter test
flutter build apk --release
```

## 开源许可说明

本独立移动端依赖 `prism_ui`（GPL-3.0），详情见 [NOTICE-prism-ui.md](NOTICE-prism-ui.md)。ESP32 固件侧代码保持独立。
