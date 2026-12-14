# 待机界面（idle_face）全面升级实施计划

> 目标：将 ToDoHelper 的待机界面从“纯屏保动画”全面升级为**可互动、具桌面信息价值、多模态语音联动、感知时空环境、可自定义皮肤且低功耗节流**的桌面陪伴界面。
>
> 适用仓库：`ToDoHelper`（ESP-IDF v6.1.0 + LVGL 9.5.0 + ESP32-S31-Korvo 800×480）

---

## 0. 必须严格遵守的工程红线（来自 `AGENTS.md`）

1. **架构分层单向向下（严禁循环依赖）**：
   - `L5`: `ai_service`, `voice_service`, `cloud_relay`
   - `L4`: `sync_server`, `idle_face`, `ui_pages`, `ota_service`, `debug_shell`
   - `L3`: `wifi_manager`, `todo_manager`, `focus_service`, `weather_service`, `calendar_service`, `word_service`
   - `L2`: `ui_assets`, `ui_core`
   - `L1`: `http_router`, `storage_manager`, `bsp`
   - `L0`: `sys_utils`
   - `idle_face`（L4）可以向下依赖 `L3`（`focus_service`、`weather_service`、`todo_manager`）获取只读快照；**严禁**依赖 `L5`（`ai_service`、`voice_service`）。
   - `L5`（`voice_service`、`ai_service`）反向调用 `idle_face.h` 暴露的推送 setter API 传递音频 RMS 能量与语音浮层文本。
2. **纯程序化、零运行期分配、严格脏检查**：
   - 所有 LVGL 对象在 `idle_face_attach()` 一次性预创建，不用时 `LV_OBJ_FLAG_HIDDEN`，切换状态/皮肤/信息层绝不动态 `malloc` 或 `lv_obj_create/del`。
   - 任何属性/文本/坐标写入前均做缓存对比，未变化不触发 LVGL 重绘。
   - 不引入位图/PNG 资源，保持纯程序化绘制，保护内部 RAM（~310 KB）与 Flash `ota_0` 槽位（上限 `0x3E0000` = 4,063,232 bytes，当前 `todohelper.bin` 约 3.44 MB，余量约 600 KB）。
3. **线程安全与不阻塞 LVGL**：
   - LVGL API 只能在 LVGL 任务或持有 `ui_lock()` 时调用；跨线程状态同步仅写原子/加锁静态缓冲，在 33ms tick 中消费。
   - 设置页保存 NVS 必须延续 `page_settings.c` 现有的异步 worker 落盘机制，禁止在 LVGL 回调中同步写 NVS。
   - 严禁在 PSRAM 栈任务中触发 NVS/Flash 写入。
4. **编译标准**：
   - 使用 `.\tools\build.ps1 build`（改动 `CMakeLists.txt` 增删源文件后先执行 `.\tools\build.ps1 reconfigure`）。
   - 必须达到 `Project build complete.` 且 **0 警告**（`-Werror` 已开启）。

---

## 1. 组件内部结构重构（前置规划）

当前 `components/idle_face/src/idle_face.c` 已超过 2700 行。为保持清晰可维护，将 `components/idle_face/src/` 拆分为以下模块（全部注册到 `components/idle_face/CMakeLists.txt`）：

| 文件 | 职责 |
|---|---|
| `src/idle_face_priv.h` | 组件内部共享状态结构、配置缓存、跨模块辅助声明 |
| `src/idle_face.c` | 核心状态机、11 表情参数表与交叉淡入、10 小剧场、眼型/主题渲染管线、动态帧率节流、页面生命周期 |
| `src/idle_face_touch.c` | 互动待机触控系统（视线追手指、轻戳眼框、头顶摸摸头、连戳彩蛋、双击/底部上滑唤醒、120ms 唤醒确认过场、左右滑快捷切页） |
| `src/idle_face_ambient.c` | 极简氛围信息层（三档模式、番茄专注陪伴条+倒计时、角落时钟/天气/待办微信息、防烧屏微漂移、昼夜节律、纯线条天气彩蛋、待办情绪权重） |
| `src/idle_face_voice.c` | 待机原位语音联动（音频 RMS 包络接入、7 根纯白声波竖线、1~2 行极简滚动字幕气泡、超时自动淡出） |

`components/idle_face/CMakeLists.txt` 的 `REQUIRES` 更新为：
```cmake
REQUIRES sys_utils bsp ui_core lvgl focus_service weather_service todo_manager
```

---

## 2. 配置项与 NVS Key 设计（`sys_keys.h`）

在 `components/sys_utils/include/sys_keys.h` 新增以下 Key（全部 ≤ 15 字符）：

| 宏 | NVS Key | 类型 | 默认值 | 说明 |
|---|---|---|---|---|
| `SYS_KEY_IDLE_STYLE` | `"idle_style"` | i32 | `0` | 眼型：`0`=经典线框, `1`=实心胶囊眼, `2`=像素复古, `3`=猫眼竖瞳 |
| `SYS_KEY_IDLE_THEME` | `"idle_theme"` | i32 | `0` | 配色：`0`=纯白, `1`=冰蓝, `2`=暖琥珀, `3`=薄荷绿, `4`=状态语义随动 |
| `SYS_KEY_IDLE_INFO` | `"idle_info"` | i32 | `1` | 信息层：`0`=纯净眼睛, `1`=时钟+专注陪伴, `2`=极简仪表(时钟+天气+待办+专注) |
| `SYS_KEY_IDLE_TOUCH` | `"idle_touch"` | bool | `true` | 互动模式：`true`=可逗弄(追手指/摸摸头)+双击或上滑唤醒；`false`=一碰即醒 |
| `SYS_KEY_IDLE_MOOD` | `"idle_mood"` | i32 | `1` | 活跃度：`0`=安静办公, `1`=灵动默认, `2`=整活高频 |
| `SYS_KEY_IDLE_VOICE` | `"idle_voice"` | bool | `true` | 待机原位语音：`true`=待机页原地浮现声波与字幕；`false`=跳转 AI 页 |

在 `idle_face.h` 暴露热重载接口 `void idle_face_reload_config(void);`，设置页或 HTTP API 修改后通知 `idle_face` 立刻生效（标记 dirty，在下一帧 LVGL tick 中应用）。

---

## 3. 分阶段实施明细

### Phase 1：基础配置、眼型皮肤、动态帧率节流 & 唤醒过场底座

1. **NVS Key 与配置热更新**：
   - 更新 `components/sys_utils/include/sys_keys.h`。
   - 拆分 `idle_face_priv.h`，实现 `idle_face_reload_config()` 加载 6 个配置项到内存缓存（避免 tick 里读 NVS）。
2. **4 种纯程序化眼型皮肤（零位图、零运行期分配）**：
   - **经典线框 (`0`)**：保留现有空心圆边框 + 圆形瞳孔。
   - **实心胶囊眼 (`1`, Emo/Cozmo 风格)**：眼框改为实心填充圆角矩形（`bg_opa = LV_OPA_COVER`、`border_width = 0`、`radius = 28~42`），预创建 4 个纯黑遮罩对象（每眼上下各 1 个可旋转/平移的纯黑矩形 `lid_top[2]` / `lid_bot[2]`，利用 LVGL 9 `lv_obj_set_style_transform_rotation`），用来切出“认真斜切、委屈外垂、坏笑下弧、眯眼”等强情绪轮廓；开心态仍可切弧线或下黑遮罩切月牙。
   - **像素复古风 (`2`)**：眼框与瞳孔 `radius = 0`（方角），线宽微增并做 4px 网格量化坐标吸附，眉毛与星芒保留硬朗折线感。
   - **猫眼竖瞳 (`3`)**：瞳孔宽度随 `dilate` 与光照/专注状态在 `0.26× ~ 0.65×` 眼宽之间拉窄为竖椭圆，眼框外角略微上扬。
3. **5 种配色主题 + 夜间护眼联动**：
   - 定义主题前景色表：
     - `white`: `#FFFFFF`
     - `ice`: `#7AD7FF`
     - `amber`: `#FFB35C`
     - `mint`: `#6EE7B7`
     - `semantic`: 随状态平滑切色（默认柔白、专注运行微紫 `#B794F4`、番茄休息薄荷绿 `#6EE7B7`、临期/逾期提醒暖琥珀 `#FFB35C`、AI 聆听/思考/说话冰蓝 `#7AD7FF`、错误珊瑚红 `#FF6B6B`）。
   - **夜间护眼覆盖**：当 `ui_night_mode_is_quiet()` 为 `true` 时，自动柔和压暗前景或向暖琥珀 `#E8A860` 偏色，保护暗环境视力。
   - 统一通过 `apply_fg_color(lv_color_t)` 批量脏检查更新眼框、瞳孔、眉毛、星芒、Zzz、光点、声波与信息层主色。
4. **性格活跃度档位 (`idle_mood`)**：
   - `calm`（安静办公）：小剧场触发间隔 ×2.6，屏蔽夸张整活剧场（`SKIT_SNEEZE` / `SKIT_EYE_ROLL` / `SKIT_GIGGLE`），缩小漂移与弹跳幅度。
   - `normal`（默认）：维持现有节奏。
   - `lively`（整活高频）：小剧场间隔 ×0.6，提高俏皮剧场权重。
5. **动态帧率节流**：
   - 在 `idle_face_tick()` 末尾根据当前活跃状态动态调整 `lv_timer_set_period(s_face.timer, period)`：
     - 有外部表情/交叉淡入/小剧场/触控交互/语音活跃/唤醒确认过场 → **`33 ms` (30 FPS)**；
     - 普通待机正常微动 → **`50 ms` (20 FPS)**；
     - 深度困倦（`s_drowsy >= 0.75` 且无眨眼/点头/扫视）→ **`80 ms` (~12.5 FPS)**。
   - 仅当目标 period 变化时调用 `lv_timer_set_period()`。

---

### Phase 2：触控互动化（`idle_face_touch.c` + `th_bsp_input.c` + `ui_core.c`）

1. **解耦“触摸即唤醒”机制**：
   - 在 `components/bsp/include/th_bsp.h` 与 `components/bsp/src/th_bsp_input.c` 新增：
     ```c
     void th_bsp_idle_set_touch_wake(bool enabled);
     bool th_bsp_idle_get_touch_wake(void);
     ```
   - 在 `idle_timer_cb()` 中：当 `s_idle == true` 且 `!s_touch_wake_enabled` 时，**不因** `lv_display_get_inactive_time(NULL)` 触发 `th_bsp_report_activity()`（硬件按键仍照常唤醒）。
   - `idle_face` 在 `idle_page_on_show()` 中根据 `SYS_KEY_IDLE_TOUCH` 调用 `th_bsp_idle_set_touch_wake(!touch_interactive)`；在 `idle_page_on_hide()` 中务必恢复 `th_bsp_idle_set_touch_wake(true)`，确保离开待机后永不锁死正常休眠计时。
   - 若用户设为 `idle_touch = false`，100% 保持原有“轻触任意处立刻唤醒”行为。
2. **互动待机手势与宠物反馈（`idle_face_touch.c`）**：
   - 在 `idle_face` 的全屏 `canvas` 上开启 `LV_OBJ_FLAG_CLICKABLE`（仅互动模式或统一挂事件回调并在非互动模式下忽略），处理 `LV_EVENT_PRESSED`、`LV_EVENT_PRESSING`、`LV_EVENT_RELEASED`：
     - **视线追随手指（Look-at Touch）**：手指按下并移动（位移 > 8 px）超过 120 ms，持续将触点 `(x, y)` 喂给与 `SKIT_CHASE_FLY` 同源的双目立体瞄准解算器（靠近两眼中间时自然产生斗鸡眼），同时轻微清零困倦度；松手后平滑回中。
     - **头顶摸摸头（Head Pat）**：在屏幕上方区域（`y < 145`，两眼眉骨上方）横向往返或平滑滑动累计 > 90 px → 触发 `IDLE_FACE_HAPPY` 弯眼 + 星芒闪烁 + 轻柔上下微晃。
     - **轻戳眼框彩蛋**：短按命中左眼或右眼区域 → 对应侧单眼快速眯起 + 整脸微偏躲闪；3 秒内连续戳中 ≥ 3 次 → 触发 `SKIT_EYE_ROLL` 或 `SKIT_SNEEZE` 抗议彩蛋！
     - **唤醒与快捷手势**：
       - **双击屏幕任意空白处**（两次短按间隔 < 380 ms、距离 < 80 px）或 **底部向上滑**（起始 `y > 380`，上滑 `dy < -75 px`）→ 触发 **120 ms 唤醒确认过场**（`wake_env()` 猛然睁眼回弹可见！），120 ms 结束后执行 `th_bsp_report_activity()` + `sys_events_post(SYS_EVENT_WAKEUP, ...)` 回到待机前页面。
       - **屏幕左边缘/右边缘大幅横滑**（起始 `y > 160` 避开摸头区，水平滑动 `|dx| > 160 px` 且 `|dx| > 2*|dy|`）：左滑直达 `UI_PAGE_TODO`，右滑直达 `UI_PAGE_FOCUS`（先唤醒再切页）。
   - 在底部极淡显示一行可自动隐去的提示（首次进入互动待机显示 3.5 秒后渐隐，例如 `"双击或上滑唤醒"`，用预创建 label + 极低透明度，不破坏极简黑底）。

---

### Phase 3：极简氛围信息层 + 环境/业务感知（`idle_face_ambient.c`）

1. **极简氛围信息层（全部预创建对象 + 1 Hz 脏检查刷新 + 防烧屏漂移）**：
   - **视觉布局（800×480）**：
     - 当 `idle_info == 0`（纯净）且无运行中的番茄钟时：所有信息控件保持 `LV_OBJ_FLAG_HIDDEN`，与原版 100% 一致；双眼居中 `y_offset = 0`。
     - 当显示信息层或番茄运行中时：双眼整体平滑上移 `~28~36 px` 给底部留出呼吸空间，保持画廊留白感。
   - **番茄专注陪伴层（只要 `focus_is_active()` 为真，无论 `idle_info` 档位如何都自动呈现）**：
     - 眼睛下方展示极细进度条（宽 360 px，高 4 px，圆角，深灰底 `#262626` + 前景呼吸色）+ 居中弱光倒计时标签（如 `专注 24:15` 或 `休息 04:30`，以及关联任务标题截断展示）。
     - 专注运行期：自动抑制搞怪剧场、降低大幅左右张望，呈现沉稳专注的呼吸与微扫视；进入休息阶段切换轻松愉悦权重。
   - **时钟与极简仪表层**：
     - `idle_info >= 1`（时钟模式）：左上或底部居中弱光显示 `HH:MM`（已校时）+ 简短日期星期（如 `12月09日 周三`），未校时显示 `--:--`。
     - `idle_info == 2`（极简仪表）：在底部左右两侧分别以极低存在感灰白（`#8C929C` / 夜间更低）展示：
       - 左侧：天气温度 + 简短天气文字（如 `北京 18° 多云`，来自 `weather_get()`）；
       - 右侧：待办概况（如 `剩余 3 项 · 逾期 1` 或下一条未完成/临期待办的简短标题，来自 `todo_stats()` + `todo_list_filtered(TODO_FILTER_OPEN)`——注意查询只在 `todo_version()` 变化或 `on_show` 时缓存一次，绝不在 33ms tick 中分配列表！）。
   - **防烧屏有机微漂移**：每 60 秒给信息层容器施加 `(-6..+6 px, -4..+4 px)` 的周期平滑微偏移。
2. **时空与业务感知（行为权重与纯线条彩蛋）**：
   - **昼夜节律**：
     - 校时后读取本地小时：夜间时段（`ui_night_mode_is_quiet()` 或 `23:00~06:30`）默认基础困倦度抬高 `0.35`，提高 `SKIT_DOZE_JOLT` 权重，降低剧烈弹跳。
     - 清晨首次唤醒（`06:30~09:30` 且当天首次离开待机/进入待机）演绎一次轻柔的“半眯眼→睁大提神”清晨唤醒态。
   - **纯线条天气彩蛋**：
     - 缓存 `weather_data_t.weather_code`（Open-Meteo WMO code）：
       - 雨天（code 51~67, 80~82, 95~99）：新增预创建 4 条极细斜雨丝 `lv_line`（`rain[4]`），待机空闲时周期轻柔飘落，双眼偶尔抬头追看雨滴；雷暴（95~99）偶发一次受惊注意力提振 `perk`。
       - 雪天（code 71~77, 85~86）：复用 `mote[3]` 飘落慢速雪花微光点。
       - 晴天（code 0~1）：偶发暖阳慵懒眯眼。
   - **待办压力/成就感感知**：
     - 缓存待办状态（`open_count`、`overdue_count`、`all_done_today`）：
       - 今日待办全清（`total > 0 && open == 0`）：提高 `HAPPY` 与星芒小剧场权重；
       - 有逾期或临期任务：偶发轻微皱眉并朝待办角标方向（右下）偷瞄一次提醒。

---

### Phase 4：语音音频包络联动 & 待机原位语音浮层（`idle_face_voice.c` + `voice_service` + `ai_service` + `page_ai_chat`）

1. **音频能量 RMS 实时联动（L5 → L4 单向推送）**：
   - 在 `idle_face.h` 新增：
     ```c
     void idle_face_set_audio_level(uint8_t level_0_100);
     void idle_face_set_voice_overlay(bool active, const char *status, const char *text);
     ```
   - 在 `components/voice_service/src/voice_service.c` 的录音采帧循环与 PCM 播放写帧循环中，顺手计算当前块采样点的简易平均绝对幅值/RMS 映射到 `0..100`（无浮点重计算、无堆分配），限频（每 ~40~50 ms）调用 `idle_face_set_audio_level(level)`；录放结束后清零为 `0`。
   - 注意依赖检查：`components/voice_service/CMakeLists.txt` 的 `REQUIRES` 若尚无 `idle_face`，添加 `idle_face`（L5 依赖 L4 合法）。
   - 在 `idle_face.c` 的 `apply_params()` 中：
     - `LISTENING` 态：将平滑后的 `audio_level` 叠加到瞳孔放大与眼框呼吸弹性上；
     - `SPEAKING` 态：用真实 `audio_level` 主导弯眼弧度起伏与眉毛微动（若 `audio_level == 0` 例如无 TTS 纯文字流式回复时，平滑退回双谐波节奏动画）。
2. **待机原位语音浮层（不粗暴跳离待机页）**：
   - 在 `components/ui_pages/src/page_ai_chat.c` 的 `VOICE_EVENT_WAKE` 处理中：
     - 检查 `ui_page_current() == UI_PAGE_IDLE_FACE && sys_config_get_bool_or(SYS_KEY_IDLE_VOICE, true)`：
       - 若成立，**不切走页面**，仅让语音流程在后台正常录音→ASR→AI 对话→TTS 播报（确保原本由 `page_ai_chat` 触发的自动录音逻辑照常触发，不依赖页面必须切换！仔细检查 `page_ai_chat.c` 里 `VOICE_EVENT_WAKE` 的全部逻辑，别把录音触发吞掉了！）。
   - 在 `ai_service.c` / `voice_service.c` 状态流转时，同步调用 `idle_face_set_voice_overlay(...)`：
     - 唤醒聆听中：`status = "正在聆听..."` + 实时 7 根纯白声波竖线（预创建的 7 个圆角 `lv_obj`，高度由 `audio_level` + 相位差驱动）；
     - 识别中 / 思考中：`status = "思考中..."` + 识别到的用户文本 + 柔和呼吸波纹；
     - 回复中 / 播报中：`status = "小智"` + 流式/最终 AI 简短字幕（最多 2 行自动省略/滚动）+ 音频声波；
     - 完成后延迟 5 秒自动隐藏浮层回归纯净/氛围待机；用户在浮层显示期间点击浮层文字可直接跳转到完整 `UI_PAGE_AI_CHAT` 查看历史。
3. **板载 LED 呼吸协同**：
   - 检查 `th_bsp_led_*`：不破坏现有业务 LED 优先级（Focus / Reminder / AI / Error），仅确保待机情绪与夜静状态配合协调。

---

### Phase 5：设置页 UI、HTTP 控制接口、文档与全量验证

1. **设置页「显示与待机」升级（`components/ui_pages/src/page_settings.c`）**：
   - 在现有的亮度 / 待机亮度 / 待机超时 / 夜间护眼设置下方，新增简洁卡片行：
     - **眼型风格**：循环/分段选择（经典线框 / 胶囊眼 / 像素风 / 猫眼）
     - **眼睛配色**：循环/分段选择（纯白 / 冰蓝 / 暖琥珀 / 薄荷绿 / 智能随动）
     - **待机信息**：循环/分段选择（纯净眼睛 / 时钟专注 / 极简仪表）
     - **活跃性格**：循环/分段选择（安静 / 灵动 / 整活）
     - **触控互动模式**：开关（开启=追手指/摸头+双击上滑唤醒；关闭=轻触即醒）
     - **待机原位语音**：开关（开启=待机页原地浮现字幕与声波）
   - 所有保存走现有异步 NVS worker，保存后立即调用 `idle_face_reload_config()`；同时保留现有“预览待机”能力（或方便验证）。
2. **HTTP API 同步支持（`components/sync_server/src/sync_server.c`）**：
   - 在 `/api/v1/device/control`（GET 状态快照与 POST 修改）支持上述 6 个字段：`idle_style`, `idle_theme`, `idle_info`, `idle_touch`, `idle_mood`, `idle_voice`，修改后持久化 NVS 并调用 `idle_face_reload_config()`（注意检查 `json` 缓冲区大小，目前 `char json[288]` 需适当扩大至 `512` 防止截断！）。
3. **文档同步**：
   - 更新 `components/idle_face/README.md` 与 `docs/API.md` 中新增的 NVS key、API 字段与交互说明。
4. **构建与体积校验**：
   - 执行 `.\tools\build.ps1 reconfigure`（因 `idle_face/CMakeLists.txt` 新增了 `.c` 文件和依赖）。
   - 执行 `.\tools\build.ps1 build`，确保 `Project build complete.` 且 **0 警告**。
   - 检查 `build\todohelper.bin` 大小，确认安全低于 `ota_0` 上限（`4,063,232` bytes），并汇报确切字节数与增量。
   - 静态复查关键工程红线：无运行时 LVGL 对象创建/销毁、无 LVGL 回调阻塞写 NVS/SD、无 L4→L5 反向依赖、`on_hide` 必恢复 `th_bsp_idle_set_touch_wake(true)`。
