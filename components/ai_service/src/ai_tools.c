/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "ai_tools.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_heap_caps.h"
#include "focus_service.h"
#include "idle_face.h"
#include "schedule_service.h"
#include "sys_utils.h"
#include "th_bsp.h"
#include "todo_manager.h"
#include "ui_core.h"
#include "weather_service.h"
#include "word_service.h"

static const char *TAG = "ai_tools";

/* ------------------------------------------------------------------------ */
/* Live context builder                                                      */
/* ------------------------------------------------------------------------ */

static void appendf(char *buf, size_t cap, size_t *pos, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));

static void appendf(char *buf, size_t cap, size_t *pos, const char *fmt, ...)
{
    if (*pos + 1 >= cap) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(buf + *pos, cap - *pos, fmt, ap);
    va_end(ap);
    if (n > 0) {
        const size_t avail = cap - 1 - *pos;
        *pos += ((size_t)n < avail) ? (size_t)n : avail;
    }
}

void ai_tools_build_context(char *out, size_t len)
{
    if (out == NULL || len == 0) {
        return;
    }
    out[0] = '\0';
    size_t pos = 0;

    appendf(out, len, &pos, "\n\n[实时设备状态]\n");

    /* 1. Local time */
    if (sys_time_synced()) {
        const time_t now = (time_t)sys_time_ts();
        struct tm lt;
        if (localtime_r(&now, &lt) != NULL) {
            static const char *const wds[] = { "日", "一", "二", "三", "四", "五", "六" };
            const char *wd = (lt.tm_wday >= 0 && lt.tm_wday < 7) ? wds[lt.tm_wday] : "?";
            appendf(out, len, &pos, "时间: %04d-%02d-%02d %02d:%02d 星期%s\n",
                    lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday,
                    lt.tm_hour, lt.tm_min, wd);
        }
    } else {
        appendf(out, len, &pos, "时间: 未同步\n");
    }

    /* 2. Weather */
    weather_data_t w;
    if (weather_get(&w) == ESP_OK && w.valid) {
        appendf(out, len, &pos, "天气: %s %.0f°C(体感%.0f°C) %s 湿度%d%%\n",
                w.city[0] ? w.city : "本地", (double)w.temp, (double)w.feels_like,
                w.condition, w.humidity);
    }

    /* 3. Focus timer */
    focus_snapshot_t fc;
    if (focus_get_snapshot(&fc) == ESP_OK) {
        const char *st = (fc.state == FOCUS_STATE_RUNNING) ? "运行中"
                         : (fc.state == FOCUS_STATE_PAUSED) ? "已暂停" : "空闲";
        appendf(out, len, &pos, "番茄钟: %s(剩余%u:%02u) 今日完成%u次(%u分钟)\n",
                st, (unsigned)(fc.remaining_sec / 60), (unsigned)(fc.remaining_sec % 60),
                (unsigned)fc.today_sessions, (unsigned)fc.today_minutes);
    }

    /* 4. Word progress */
    appendf(out, len, &pos, "背单词: 词书《%s》 今日已学%u/%u 连续打卡%u天 生词本%u词\n",
            word_get_book_title(),
            (unsigned)word_get_today_reviewed(),
            (unsigned)word_get_daily_count(),
            (unsigned)word_get_streak_days(),
            (unsigned)word_notebook_count());

    /* 5. Brightness */
    appendf(out, len, &pos, "屏幕亮度: %u%%\n", (unsigned)th_bsp_get_brightness());

    /* 5.5 Today's timetable summary */
    schedule_today_summary_t ss;
    if (schedule_get_today_summary(&ss) == ESP_OK && ss.current_week > 0) {
        if (ss.today_count > 0) {
            if (ss.has_current) {
                appendf(out, len, &pos, "课表: 第%d周 今日%u节课(当前:%s 至%02u:%02u)\n",
                        ss.current_week, (unsigned)ss.today_count, ss.current_name,
                        (unsigned)(ss.current_end_min / 60u),
                        (unsigned)(ss.current_end_min % 60u));
            } else if (ss.has_next) {
                appendf(out, len, &pos, "课表: 第%d周 今日%u节课(下节:%02u:%02u %s)\n",
                        ss.current_week, (unsigned)ss.today_count,
                        (unsigned)(ss.next_start_min / 60u),
                        (unsigned)(ss.next_start_min % 60u), ss.next_name);
            } else {
                appendf(out, len, &pos, "课表: 第%d周 今日%u节课(已结束)\n",
                        ss.current_week, (unsigned)ss.today_count);
            }
        } else {
            appendf(out, len, &pos, "课表: 第%d周 今日无课\n", ss.current_week);
        }
    }

    /* 6. Open todos (up to 8) */
    todo_item_t *items = NULL;
    size_t count = 0;
    if (todo_list_filtered(TODO_FILTER_OPEN, &items, &count) == ESP_OK) {
        appendf(out, len, &pos, "未完成待办(%u条):", (unsigned)count);
        const size_t shown = (count > 8) ? 8 : count;
        for (size_t i = 0; i < shown; i++) {
            const todo_item_t *it = &items[i];
            const char *pri = (it->priority == 2) ? "[紧急]" : (it->priority == 1) ? "[重要]" : "";
            appendf(out, len, &pos, " #%lu%s%s;", (unsigned long)it->id, pri, it->title);
        }
        appendf(out, len, &pos, "\n");
        todo_free_list(items);
    }

    appendf(out, len, &pos,
            "当用户要求添加/完成/删除待办、把单词加入生词本、调节亮度、切换页面、触发待机表情或控制番茄钟时，请调用对应工具并简短确认。");
}

/* ------------------------------------------------------------------------ */
/* Tool schema                                                               */
/* ------------------------------------------------------------------------ */

static cJSON *add_prop(cJSON *props, const char *name, const char *type, const char *desc)
{
    cJSON *p = cJSON_CreateObject();
    cJSON_AddStringToObject(p, "type", type);
    cJSON_AddStringToObject(p, "description", desc);
    cJSON_AddItemToObject(props, name, p);
    return p;
}

static cJSON *make_tool(const char *name, const char *desc, cJSON *props,
                        const char *const *req_fields, size_t req_count)
{
    cJSON *tool = cJSON_CreateObject();
    cJSON *fn = cJSON_CreateObject();
    cJSON *params = cJSON_CreateObject();
    cJSON_AddStringToObject(tool, "type", "function");
    cJSON_AddStringToObject(fn, "name", name);
    cJSON_AddStringToObject(fn, "description", desc);
    cJSON_AddStringToObject(params, "type", "object");
    cJSON_AddItemToObject(params, "properties", props);
    if (req_count > 0 && req_fields != NULL) {
        cJSON *req = cJSON_CreateArray();
        for (size_t i = 0; i < req_count; i++) {
            cJSON_AddItemToArray(req, cJSON_CreateString(req_fields[i]));
        }
        cJSON_AddItemToObject(params, "required", req);
    }
    cJSON_AddItemToObject(fn, "parameters", params);
    cJSON_AddItemToObject(tool, "function", fn);
    return tool;
}

cJSON *ai_tools_schema(void)
{
    cJSON *arr = cJSON_CreateArray();
    if (arr == NULL) {
        return NULL;
    }

    /* 1. add_todo */
    {
        cJSON *props = cJSON_CreateObject();
        add_prop(props, "title", "string", "待办标题");
        add_prop(props, "desc", "string", "可选备注");
        add_prop(props, "priority", "integer", "优先级 0普通 1重要 2紧急");
        add_prop(props, "due_in_minutes", "integer", "多少分钟后到期提醒，0表示无截止");
        add_prop(props, "repeat", "string", "重复周期: none/daily/weekdays/weekly");
        const char *req[] = { "title" };
        cJSON_AddItemToArray(arr, make_tool("add_todo", "新增一条待办事项", props, req, 1));
    }

    /* 2. complete_todo */
    {
        cJSON *props = cJSON_CreateObject();
        add_prop(props, "id", "integer", "待办编号(上下文中的#id)");
        const char *req[] = { "id" };
        cJSON_AddItemToArray(arr, make_tool("complete_todo", "将指定编号的待办标记为已完成", props, req, 1));
    }

    /* 3. delete_todo */
    {
        cJSON *props = cJSON_CreateObject();
        add_prop(props, "id", "integer", "待办编号(上下文中的#id)");
        const char *req[] = { "id" };
        cJSON_AddItemToArray(arr, make_tool("delete_todo", "删除指定编号的待办", props, req, 1));
    }

    /* 4. control_device */
    {
        cJSON *props = cJSON_CreateObject();
        add_prop(props, "page", "string", "切换页面: home/todo/weather/calendar/word/ai/wifi/settings/focus/site/idle (site为博客与GitHub热力图页面)");
        add_prop(props, "brightness", "integer", "屏幕亮度 5-100");
        add_prop(props, "idle", "boolean", "true进入待机眼神, false唤醒屏幕");
        add_prop(props, "expression", "string", "待机表情: happy/sleepy/listening/thinking/speaking/syncing/error/normal");
        cJSON_AddItemToArray(arr, make_tool("control_device", "控制桌面设备的亮度、画面页面、待机状态或眼神表情", props, NULL, 0));
    }

    /* 5. control_focus */
    {
        cJSON *props = cJSON_CreateObject();
        add_prop(props, "action", "string", "动作: start/pause/stop/skip");
        add_prop(props, "minutes", "integer", "专注分钟数(默认25)");
        add_prop(props, "todo_id", "integer", "可选关联待办编号");
        add_prop(props, "label", "string", "可选专注任务名");
        const char *req[] = { "action" };
        cJSON_AddItemToArray(arr, make_tool("control_focus", "启动、暂停、跳过或停止番茄专注计时器", props, req, 1));
    }

    /* 6. add_vocab_word */
    {
        cJSON *props = cJSON_CreateObject();
        add_prop(props, "spelling", "string", "英文单词拼写");
        add_prop(props, "phonetic", "string", "音标，例如 /rɪˈzɪliənt/");
        add_prop(props, "meaning", "string", "中文释义（含词性）");
        add_prop(props, "example", "string", "简洁英文例句");
        add_prop(props, "example_cn", "string", "例句中文翻译");
        add_prop(props, "note", "string", "可选助记或词根笔记");
        const char *req[] = { "spelling", "meaning" };
        cJSON_AddItemToArray(arr, make_tool("add_vocab_word", "将单词及其音标、释义与例句保存到设备的个人生词本", props, req, 2));
    }

    /* 7. query_schedule */
    {
        cJSON *props = cJSON_CreateObject();
        add_prop(props, "day", "integer", "星期几 1=周一 .. 7=周日，省略则为今天");
        add_prop(props, "week", "integer", "查询周次 1..30，省略则为本周");
        cJSON_AddItemToArray(arr, make_tool("query_schedule", "查询指定星期和周次的课程表安排（课程名称、节次、上下课时间、教室、教师）", props, NULL, 0));
    }

    return arr;
}

/* ------------------------------------------------------------------------ */
/* Tool execution                                                            */
/* ------------------------------------------------------------------------ */

static bool map_page(const char *p, ui_page_id_t *out)
{
    if (p == NULL) return false;
    if (strcmp(p, "home") == 0)     { *out = UI_PAGE_HOME; return true; }
    if (strcmp(p, "todo") == 0)     { *out = UI_PAGE_TODO; return true; }
    if (strcmp(p, "weather") == 0)  { *out = UI_PAGE_WEATHER; return true; }
    if (strcmp(p, "calendar") == 0) { *out = UI_PAGE_CALENDAR; return true; }
    if (strcmp(p, "word") == 0)     { *out = UI_PAGE_WORD; return true; }
    if (strcmp(p, "ai") == 0)       { *out = UI_PAGE_AI_CHAT; return true; }
    if (strcmp(p, "wifi") == 0)     { *out = UI_PAGE_WIFI; return true; }
    if (strcmp(p, "settings") == 0) { *out = UI_PAGE_SETTINGS; return true; }
    if (strcmp(p, "focus") == 0)    { *out = UI_PAGE_FOCUS; return true; }
    if (strcmp(p, "site") == 0)     { *out = UI_PAGE_SITE; return true; }
    if (strcmp(p, "idle") == 0)     { *out = UI_PAGE_IDLE_FACE; return true; }
    return false;
}

void ai_tools_execute(const char *name, const char *args_json,
                      char *result_out, size_t result_len)
{
    if (name == NULL || result_out == NULL || result_len == 0) {
        return;
    }

    cJSON *args = (args_json != NULL && args_json[0] != '\0')
                      ? sys_json_parse(args_json, 12)
                      : cJSON_CreateObject();
    if (args == NULL) {
        snprintf(result_out, result_len, "{\"ok\":false,\"error\":\"invalid arguments\"}");
        return;
    }

    SYS_LOGI(TAG, "exec tool '%s'", name);

    if (strcmp(name, "add_todo") == 0) {
        const cJSON *j_title = cJSON_GetObjectItemCaseSensitive(args, "title");
        if (!cJSON_IsString(j_title) || j_title->valuestring[0] == '\0') {
            snprintf(result_out, result_len, "{\"ok\":false,\"error\":\"title required\"}");
        } else {
            todo_item_t item;
            memset(&item, 0, sizeof(item));
            strlcpy(item.title, j_title->valuestring, sizeof(item.title));
            const cJSON *j_desc = cJSON_GetObjectItemCaseSensitive(args, "desc");
            if (cJSON_IsString(j_desc)) {
                strlcpy(item.desc, j_desc->valuestring, sizeof(item.desc));
            }
            const cJSON *j_pri = cJSON_GetObjectItemCaseSensitive(args, "priority");
            if (cJSON_IsNumber(j_pri) && j_pri->valueint >= 0 && j_pri->valueint <= 2) {
                item.priority = (uint8_t)j_pri->valueint;
            }
            const cJSON *j_due = cJSON_GetObjectItemCaseSensitive(args, "due_in_minutes");
            if (cJSON_IsNumber(j_due) && j_due->valueint > 0 && sys_time_synced()) {
                item.due_ts = sys_time_ts() + (int64_t)j_due->valueint * 60;
            }
            const cJSON *j_rep = cJSON_GetObjectItemCaseSensitive(args, "repeat");
            if (cJSON_IsString(j_rep)) {
                item.repeat = todo_repeat_from_name(j_rep->valuestring);
            }
            uint32_t new_id = 0;
            const esp_err_t err = todo_add(&item, &new_id);
            if (err == ESP_OK) {
                snprintf(result_out, result_len, "{\"ok\":true,\"id\":%lu,\"title\":\"%s\"}",
                         (unsigned long)new_id, item.title);
            } else {
                snprintf(result_out, result_len, "{\"ok\":false,\"error\":\"%s\"}",
                         esp_err_to_name(err));
            }
        }
    } else if (strcmp(name, "complete_todo") == 0) {
        const cJSON *j_id = cJSON_GetObjectItemCaseSensitive(args, "id");
        if (!cJSON_IsNumber(j_id) || j_id->valueint <= 0) {
            snprintf(result_out, result_len, "{\"ok\":false,\"error\":\"invalid id\"}");
        } else {
            const esp_err_t err = todo_set_done((uint32_t)j_id->valueint, true);
            snprintf(result_out, result_len, "{\"ok\":%s,\"id\":%d}",
                     (err == ESP_OK) ? "true" : "false", j_id->valueint);
        }
    } else if (strcmp(name, "delete_todo") == 0) {
        const cJSON *j_id = cJSON_GetObjectItemCaseSensitive(args, "id");
        if (!cJSON_IsNumber(j_id) || j_id->valueint <= 0) {
            snprintf(result_out, result_len, "{\"ok\":false,\"error\":\"invalid id\"}");
        } else {
            const esp_err_t err = todo_delete((uint32_t)j_id->valueint);
            snprintf(result_out, result_len, "{\"ok\":%s,\"id\":%d}",
                     (err == ESP_OK) ? "true" : "false", j_id->valueint);
        }
    } else if (strcmp(name, "control_device") == 0) {
        const cJSON *j_brt = cJSON_GetObjectItemCaseSensitive(args, "brightness");
        if (cJSON_IsNumber(j_brt)) {
            int b = j_brt->valueint;
            if (b < 5) b = 5;
            if (b > 100) b = 100;
            ui_night_mode_note_manual_brightness();
            (void)sys_config_set_i32(SYS_KEY_BRIGHTNESS, b);
            (void)th_bsp_set_brightness((uint8_t)b);
        }
        const cJSON *j_idle = cJSON_GetObjectItemCaseSensitive(args, "idle");
        if (cJSON_IsBool(j_idle)) {
            if (cJSON_IsTrue(j_idle)) {
                (void)sys_events_post(SYS_EVENT_IDLE_TIMEOUT, NULL, 0);
            } else {
                th_bsp_report_activity();
                (void)sys_events_post(SYS_EVENT_WAKEUP, NULL, 0);
            }
        }
        const cJSON *j_page = cJSON_GetObjectItemCaseSensitive(args, "page");
        if (cJSON_IsString(j_page)) {
            ui_page_id_t pid = UI_PAGE_HOME;
            if (map_page(j_page->valuestring, &pid)) {
                if (pid == UI_PAGE_IDLE_FACE) {
                    (void)sys_events_post(SYS_EVENT_IDLE_TIMEOUT, NULL, 0);
                } else {
                    (void)ui_page_switch(pid);
                    th_bsp_report_activity();
                }
            }
        }
        const cJSON *j_expr = cJSON_GetObjectItemCaseSensitive(args, "expression");
        if (cJSON_IsString(j_expr) && j_expr->valuestring != NULL) {
            char note[32];
            snprintf(note, sizeof(note), "face_%s", j_expr->valuestring);
            (void)sys_notify(note, NULL);
        }
        snprintf(result_out, result_len, "{\"ok\":true,\"brightness\":%u}",
                 (unsigned)th_bsp_get_brightness());
    } else if (strcmp(name, "control_focus") == 0) {
        const cJSON *j_act = cJSON_GetObjectItemCaseSensitive(args, "action");
        const char *act = cJSON_IsString(j_act) ? j_act->valuestring : "start";
        if (strcmp(act, "pause") == 0) {
            (void)focus_pause_toggle();
        } else if (strcmp(act, "stop") == 0) {
            (void)focus_stop();
        } else if (strcmp(act, "skip") == 0) {
            (void)focus_skip();
        } else {
            const cJSON *j_min = cJSON_GetObjectItemCaseSensitive(args, "minutes");
            const cJSON *j_tid = cJSON_GetObjectItemCaseSensitive(args, "todo_id");
            const cJSON *j_lbl = cJSON_GetObjectItemCaseSensitive(args, "label");
            const uint32_t mins = (cJSON_IsNumber(j_min) && j_min->valueint > 0)
                                      ? (uint32_t)j_min->valueint : 0;
            const uint32_t tid = (cJSON_IsNumber(j_tid) && j_tid->valueint > 0)
                                     ? (uint32_t)j_tid->valueint : 0;
            const char *lbl = cJSON_IsString(j_lbl) ? j_lbl->valuestring : NULL;
            (void)focus_start(mins, FOCUS_PHASE_WORK, tid, lbl);
            (void)ui_page_switch(UI_PAGE_FOCUS);
        }
        focus_snapshot_t snap;
        (void)focus_get_snapshot(&snap);
        snprintf(result_out, result_len, "{\"ok\":true,\"remaining_min\":%u}",
                 (unsigned)((snap.remaining_sec + 59) / 60));
    } else if (strcmp(name, "add_vocab_word") == 0) {
        const cJSON *j_sp = cJSON_GetObjectItemCaseSensitive(args, "spelling");
        const cJSON *j_mn = cJSON_GetObjectItemCaseSensitive(args, "meaning");
        if (!cJSON_IsString(j_sp) || j_sp->valuestring[0] == '\0' ||
            !cJSON_IsString(j_mn) || j_mn->valuestring[0] == '\0') {
            snprintf(result_out, result_len, "{\"ok\":false,\"error\":\"spelling and meaning required\"}");
        } else {
            word_item_t *item = calloc(1, sizeof(word_item_t));
            if (item == NULL) {
                snprintf(result_out, result_len, "{\"ok\":false,\"error\":\"no mem\"}");
            } else {
                strlcpy(item->spelling, j_sp->valuestring, sizeof(item->spelling));
                strlcpy(item->meaning, j_mn->valuestring, sizeof(item->meaning));
                const cJSON *f;
                if ((f = cJSON_GetObjectItemCaseSensitive(args, "phonetic")) && cJSON_IsString(f))
                    strlcpy(item->phonetic, f->valuestring, sizeof(item->phonetic));
                if ((f = cJSON_GetObjectItemCaseSensitive(args, "example")) && cJSON_IsString(f))
                    strlcpy(item->example, f->valuestring, sizeof(item->example));
                if ((f = cJSON_GetObjectItemCaseSensitive(args, "example_cn")) && cJSON_IsString(f))
                    strlcpy(item->example_cn, f->valuestring, sizeof(item->example_cn));
                if ((f = cJSON_GetObjectItemCaseSensitive(args, "note")) && cJSON_IsString(f))
                    strlcpy(item->note, f->valuestring, sizeof(item->note));
                const esp_err_t err = word_notebook_upsert(item);
                if (err == ESP_OK) {
                    snprintf(result_out, result_len, "{\"ok\":true,\"spelling\":\"%s\",\"notebook_count\":%u}",
                             item->spelling, (unsigned)word_notebook_count());
                } else {
                    snprintf(result_out, result_len, "{\"ok\":false,\"error\":\"%s\"}",
                             esp_err_to_name(err));
                }
                free(item);
            }
        }
    } else if (strcmp(name, "query_schedule") == 0) {
        schedule_data_t *sd = heap_caps_malloc_prefer(sizeof(schedule_data_t), 2,
                                                      MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
        if (sd == NULL) {
            snprintf(result_out, result_len, "{\"ok\":false,\"error\":\"no mem\"}");
        } else if (schedule_get(sd) != ESP_OK || !sd->valid) {
            heap_caps_free(sd);
            snprintf(result_out, result_len,
                     "{\"ok\":true,\"valid\":false,\"message\":\"尚未导入课程表\"}");
        } else {
            int qweek = schedule_current_week();
            const cJSON *j_wk = cJSON_GetObjectItemCaseSensitive(args, "week");
            if (cJSON_IsNumber(j_wk) && j_wk->valueint >= 1 && j_wk->valueint <= 30) {
                qweek = j_wk->valueint;
            } else if (qweek <= 0) {
                qweek = 1;
            }

            int qday = 1;
            if (sys_time_synced()) {
                const time_t now_ts = (time_t)sys_time_ts();
                struct tm lt;
                if (localtime_r(&now_ts, &lt) != NULL) {
                    qday = (lt.tm_wday == 0) ? 7 : lt.tm_wday;
                }
            }
            const cJSON *j_day = cJSON_GetObjectItemCaseSensitive(args, "day");
            if (cJSON_IsNumber(j_day) && j_day->valueint >= 1 && j_day->valueint <= 7) {
                qday = j_day->valueint;
            }

            uint16_t matched[SCHEDULE_MAX_ITEMS];
            size_t mcount = 0;
            for (uint16_t i = 0; i < sd->item_count && i < SCHEDULE_MAX_ITEMS; i++) {
                const schedule_item_t *it = &sd->items[i];
                if (it->day == (uint8_t)qday && schedule_item_active_in_week(it, qweek)) {
                    matched[mcount++] = i;
                }
            }
            for (size_t i = 1; i < mcount; i++) {
                const uint16_t key = matched[i];
                size_t j = i;
                while (j > 0 && sd->items[matched[j - 1]].start_node >
                                    sd->items[key].start_node) {
                    matched[j] = matched[j - 1];
                    j--;
                }
                matched[j] = key;
            }

            cJSON *res = cJSON_CreateObject();
            cJSON_AddBoolToObject(res, "ok", true);
            cJSON_AddStringToObject(res, "term_name", sd->term_name);
            cJSON_AddNumberToObject(res, "week", qweek);
            cJSON_AddNumberToObject(res, "day", qday);
            cJSON_AddNumberToObject(res, "count", (double)mcount);
            cJSON *cls = cJSON_AddArrayToObject(res, "classes");
            if (cls != NULL) {
                char tbuf[16];
                for (size_t i = 0; i < mcount; i++) {
                    const schedule_item_t *it = &sd->items[matched[i]];
                    uint16_t sm = 0, em = 0;
                    schedule_item_time_range(sd, it, &sm, &em);
                    snprintf(tbuf, sizeof(tbuf), "%02u:%02u-%02u:%02u",
                             (unsigned)(sm / 60u), (unsigned)(sm % 60u),
                             (unsigned)(em / 60u), (unsigned)(em % 60u));
                    cJSON *obj = cJSON_CreateObject();
                    cJSON_AddStringToObject(obj, "name", it->name);
                    cJSON_AddStringToObject(obj, "time", tbuf);
                    cJSON_AddNumberToObject(obj, "start_node", it->start_node);
                    cJSON_AddNumberToObject(obj, "step", it->step);
                    if (it->room[0]) cJSON_AddStringToObject(obj, "room", it->room);
                    if (it->teacher[0]) cJSON_AddStringToObject(obj, "teacher", it->teacher);
                    cJSON_AddItemToArray(cls, obj);
                }
            }
            char *out_json = cJSON_PrintUnformatted(res);
            cJSON_Delete(res);
            heap_caps_free(sd);
            if (out_json != NULL) {
                strlcpy(result_out, out_json, result_len);
                cJSON_free(out_json);
            } else {
                snprintf(result_out, result_len, "{\"ok\":false,\"error\":\"no mem\"}");
            }
        }
    } else {
        snprintf(result_out, result_len, "{\"ok\":false,\"error\":\"unknown tool\"}");
    }

    cJSON_Delete(args);
}
