# ToDoHelper Mobile Control App

与设备端和上位机完全统一的 **极简暗色画廊（Zinc Obsidian + 1px Hairline + Bento）** 风格独立手机控制 App，基于 **Vite + React + TypeScript + Capacitor** 构建，可直接运行在手机浏览器，也可打包为原生 Android APK / iOS IPA。

## 核心能力

- **多设备局域网管理**：保存多台设备地址（`http://todohelper.local` 或局域网 IP）与 `X-Auth-Token`，内置串行请求队列严格遵守 ESP32 5-socket 预算。
- **遥控（Remote）**：
  - 实时画面状态 + 一键进入待机眼神 / 唤醒屏幕
  - 屏幕亮度滑动条（5%–100%，实时调节并持久化到 NVS）
  - 8 宫格画面直切（首页 / 待办 / 天气 / 日历 / 单词 / AI / WiFi / 设置）
  - 8 种待机眼神表情触发（开心 / 犯困 / 聆听 / 思考 / 说话 / 同步 / 晕眩 / 正常）
  - 实时天气展示 + 一键 IP 定位 / 刷新
- **待办（Todos）**：新增（含备注与优先级）、筛选、搜索、一键勾选、编辑与二次确认删除，支持 SSE 实时同步。
- **AI & 语音（AI / Voice）**：
  - 远程 TTS 播报台（8 种语气 + 多语种，直接驱动桌面设备喇叭发声）
  - 设备端 DeepSeek 对话与历史同步
- **设备（Device）**：硬件遥测（IP / MAC / PSRAM / 存储 / 鉴权）、NTP 校时、单词进度查询、WiFi 扫描配网、安全二次确认重启。

## 开发与手机预览

```bash
cd mobile_app
npm install
npm run dev
```

启动后终端会打印局域网地址（例如 `http://192.168.x.x:5173`），手机和电脑/ESP32 在同一 WiFi 下打开即可直接遥控设备。

## 打包 Android APK / iOS IPA（Capacitor）

```bash
# 1. 构建前端产物
npm run build

# 2. 添加原生平台（首次）
npm install @capacitor/android   # 或 @capacitor/ios
npx cap add android              # 或 npx cap add ios

# 3. 同步产物并打开原生 IDE 签名打包
npx cap sync
npx cap open android             # Android Studio -> Build APK
```

> **提示**：如果你不想装任何 App，也可以直接在手机浏览器打开设备的 `http://<设备IP>/app`，点浏览器菜单「添加到主屏幕」，固件内嵌的 PWA 版本同样具备暗色画廊底部 Tab 栏与全部遥控功能。
