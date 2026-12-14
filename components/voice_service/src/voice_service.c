/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "voice_service.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_codec_dev.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "bsp/esp32_s31_korvo.h"
#include "http_router.h"
#include "idle_face.h"
#include "storage_manager.h"
#include "th_bsp.h"
#include "voice_wake.h"

static const char *TAG = "voice";

ESP_EVENT_DEFINE_BASE(VOICE_EVENT);

#ifndef CONFIG_TODOHELPER_VOICE_HTTP_TIMEOUT_MS
#define CONFIG_TODOHELPER_VOICE_HTTP_TIMEOUT_MS 30000
#endif
#ifndef CONFIG_TODOHELPER_VOICE_SAVE_PCM
#define CONFIG_TODOHELPER_VOICE_SAVE_PCM 1
#endif

/** The BSP brings I2S up at this format, so the codec is opened to match. */
#define VOICE_CODEC_RATE 48000
#define VOICE_CODEC_BITS 16
#define VOICE_CODEC_CHANNELS 2
/** Decimation factor from the codec rate to VOICE_SAMPLE_RATE. */
#define VOICE_DECIMATE (VOICE_CODEC_RATE / VOICE_SAMPLE_RATE)
#define VOICE_READ_CHUNK (VOICE_CODEC_CHANNELS * 256)   /* frames*channels */
#define VOICE_MAX_SAMPLES ((VOICE_SAMPLE_RATE * VOICE_MAX_RECORD_MS) / 1000)

/** 等 codec 锁（录音/播放互斥）的上限：等不到就放弃这次录音（R16）。 */
#define VOICE_CODEC_LOCK_WAIT_MS 5000
/** 在 VOICE_MAX_RECORD_MS 之外再给打开/关闭 codec 的余量（墙钟硬上限，R16）。 */
#define VOICE_RECORD_DEADLINE_SLACK_MS 2000
/** 连续多少次读失败就认定 I2S/codec 异常并中止录音（R16）。 */
#define VOICE_READ_ERROR_MAX 50

/* ------------------------------------------------------------------------ */
/* State                                                                     */
/* ------------------------------------------------------------------------ */

static bool s_initialized;
static bool s_audio_ready;
static bool s_mic_ok;
static bool s_speaker_ok;
static volatile bool s_recording;
static volatile bool s_stop_requested;
static volatile bool s_playing;

/** Audio bring-up state (see voice_service_ensure_audio()). */
static volatile bool s_init_task_running;
static volatile bool s_init_done;
static volatile bool s_init_gave_up;
static volatile esp_err_t s_init_result;
/** Guards the *creation* of the bring-up task (so two callers cannot start
 * two of them). */
static SemaphoreHandle_t s_init_lock;

/** How long the codec gets to answer before we stop waiting for it. */
#define VOICE_INIT_TIMEOUT_MS 3000

/**
 * Stack for the tasks that talk to a cloud endpoint.
 *
 * They do HTTPS requests, and the mbedTLS handshake eats the caller's stack:
 * AGENT.md §9.0.1.4 records that a TLS task must not go below 6 KB (a smaller one
 * panics at random). 8192 is the size the AI service uses for the same kind of
 * request, verified on this board.
 */
#define VOICE_HTTP_TASK_STACK 8192

/**
 * The microphone and the speaker are **one** ES8389 chip behind two
 * esp_codec_dev handles, and opening either one rewrites the chip's register
 * configuration (the work mode, the gains). So recording and playing at the
 * same time would have the two paths fight over the chip.
 * This mutex makes them take turns.
 */
static SemaphoreHandle_t s_codec_lock;

/*
 * TTS 单飞闸门（R17）。
 *
 * voice_service_speak_async_ex() 每次都 xTaskCreate(th_tts, 8 KB)：AI 页的
 * 「朗读」、生词卡推送、debug shell 三处都可能同时触发，两个 TTS 任务会
 * 一起去抢 codec（同一颗 ES8389），结果是一段话被切碎、且 8 KB 栈 × N。
 * 这里用一个原子占位做单飞：拿不到立即返回 ESP_ERR_INVALID_STATE（HTTP 层
 * 会回 5xx，UI 有 toast），不清队列、不改并发模型。
 *
 * 置位/清位都在 taskENTER_CRITICAL 里做（只是翻转一个 bool，不阻塞）。
 */
static volatile bool s_speak_busy;
static portMUX_TYPE s_speak_mux = portMUX_INITIALIZER_UNLOCKED;

static int16_t *s_pcm;          /* VOICE_MAX_SAMPLES mono samples, in PSRAM */
static size_t s_pcm_count;
static uint32_t s_pcm_ms;
/** Peak absolute amplitude of the last capture (0 = silence, 32767 = full scale).
 *
 * The only way to tell a working microphone from a muted one on the device:
 * a capture that is all zeros means the codec is not delivering samples. */
static int32_t s_pcm_peak;

static char s_asr_url[192];
static char s_tts_url[192];
static voice_wake_mode_t s_wake_mode = VOICE_WAKE_BUTTON;

/** Playback scratch: mono 16 kHz expanded to stereo 48 kHz. */
#define VOICE_PLAY_CHUNK (VOICE_DECIMATE * VOICE_CODEC_CHANNELS * 256)
static int16_t s_play_buf[VOICE_PLAY_CHUNK];

/* ------------------------------------------------------------------------ */
/* Helpers                                                                   */
/* ------------------------------------------------------------------------ */

static void ensure_audio(void);
static void audio_init_task(void *arg);
static esp_err_t voice_service_speak_ex(const char *text, const char *extra_json);

bool voice_service_microphone_available(void)
{
    return s_mic_ok;
}

bool voice_service_speaker_available(void)
{
    return s_speaker_ok;
}

bool voice_service_microphone_capable(void)
{
    /* The board has a microphone (the BSP says so); whether the codec has been
     * started is a different question - see voice_service_audio_ready(). */
    return BSP_CAPS_AUDIO_MIC != 0;
}

bool voice_service_speaker_capable(void)
{
    return BSP_CAPS_AUDIO_SPEAKER != 0;
}

bool voice_service_audio_ready(void)
{
    return s_audio_ready;
}

esp_err_t voice_service_ensure_audio_async(void)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_audio_ready) {
        return (s_mic_ok || s_speaker_ok) ? ESP_OK : ESP_ERR_NOT_FOUND;
    }

    /*
     * Start the bring-up and return immediately.
     *
     * The LVGL callbacks must never wait for the hardware: the bring-up talks
     * to the codec over I2C and can take seconds, and the UI thread is frozen
     * for as long as it waits (the adapter holds the LVGL lock).
     *
     * s_init_lock only guards the *creation* of the task (so two callers
     * cannot start two of them); the completion is signalled by
     * s_init_done_sem. They must not be the same object - a mutex whose count
     * is given twice lets two tasks through.
     */
    if (s_init_lock == NULL) {
        s_init_lock = xSemaphoreCreateMutex();
        if (s_init_lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    if (!xSemaphoreTake(s_init_lock, pdMS_TO_TICKS(0))) {
        return ESP_OK; /* someone else is already starting it */
    }
    if (s_init_task_running) {
        xSemaphoreGive(s_init_lock);
        return ESP_OK; /* already on its way */
    }
    s_init_task_running = true;
    s_init_done = false;
    s_init_gave_up = false;
    s_init_result = ESP_FAIL;

    if (xTaskCreate(audio_init_task, "th_audio", VOICE_HTTP_TASK_STACK, NULL, 4, NULL) != pdPASS) {
        s_init_task_running = false;
        xSemaphoreGive(s_init_lock);
        return ESP_ERR_NO_MEM;
    }
    xSemaphoreGive(s_init_lock);
    return ESP_OK;
}

esp_err_t voice_service_ensure_audio(void)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_audio_ready) {
        return (s_mic_ok || s_speaker_ok) ? ESP_OK : ESP_ERR_NOT_FOUND;
    }

    /*
     * The bring-up runs in its own task with a timeout.
     *
     * It talks to the codec over I2C, and a codec that never answers would
     * block the caller forever - and the caller is often the HTTP handler,
     * so a wedged codec would take down the **whole HTTP server** with it.
     * (That is exactly what happened when the audio path was tried with a
     * mismatched MCLK setup: the device stayed alive but stopped answering
     * HTTP.) So: own task, bounded wait, and the caller moves on.
     */
    const esp_err_t started = voice_service_ensure_audio_async();
    if (started != ESP_OK) {
        return started;
    }

    /* Wait at most VOICE_INIT_TIMEOUT_MS for the codec to answer. */
    const int64_t deadline = esp_timer_get_time() + (int64_t)VOICE_INIT_TIMEOUT_MS * 1000;
    while (!s_init_done && esp_timer_get_time() < deadline) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (!s_init_done) {
        SYS_LOGW(TAG, "audio bring-up did not finish in %d ms; giving up on it",
                 (int)VOICE_INIT_TIMEOUT_MS);
        /* The task is still running and may succeed later. Mark it as given up
         * so its late result does not change the state behind the caller's
         * back (the caller already answered "no audio hardware"). */
        s_init_gave_up = true;
        s_init_task_running = false;
        return ESP_ERR_TIMEOUT;
    }

    s_init_task_running = false;
    return s_init_result;
}

int32_t voice_service_last_peak(void)
{
    return s_pcm_peak;
}

uint32_t voice_service_last_duration_ms(void)
{
    return s_pcm_ms;
}

bool voice_service_is_recording(void)
{
    return s_recording;
}

const char *voice_service_wake_mode_name(voice_wake_mode_t mode)
{
    switch (mode) {
    case VOICE_WAKE_BUTTON:
        return "button";
    case VOICE_WAKE_KEYWORD:
        return "keyword";
    case VOICE_WAKE_NONE:
    default:
        return "none";
    }
}

static esp_codec_dev_handle_t mic_handle(void)
{
    return (esp_codec_dev_handle_t)th_bsp_audio_mic();
}

static esp_codec_dev_handle_t speaker_handle(void)
{
    return (esp_codec_dev_handle_t)th_bsp_audio_speaker();
}

/* ---- Accessors the wake listener (voice_wake.c) shares ------------------- */
/* The wake listener runs the same capture path as record_task, so it must see
 * the codec lock, the busy flags and the audio state without owning either. */

esp_codec_dev_handle_t voice_wake_mic_handle(void)
{
    return mic_handle();
}

SemaphoreHandle_t voice_wake_codec_lock(void)
{
    return s_codec_lock;
}

bool voice_wake_codec_busy(void)
{
    /* Both flags are set at the *entry* of start_record / playback, so the
     * listener yields the moment either path wants the codec. */
    return s_recording || s_playing || !s_audio_ready || !s_mic_ok;
}

static void ensure_audio(void)
{
    if (s_audio_ready) {
        return;
    }

    if (th_bsp_audio_init() != ESP_OK) {
        /* Marked ready anyway, but with the flags left false: a caller that
         * asks now must get the truth ("no audio"), not a half-initialised
         * state. */
        s_audio_ready = true;
        SYS_LOGW(TAG, "audio hardware unavailable; voice features disabled");
        return;
    }

    s_mic_ok = (mic_handle() != NULL);
    s_speaker_ok = (speaker_handle() != NULL);
    s_audio_ready = true;

    if (!s_mic_ok) {
        SYS_LOGW(TAG, "no microphone; text input must be used instead (FR7 degradation)");
    }
    if (!s_speaker_ok) {
        SYS_LOGW(TAG, "no speaker; replies will be text only (FR7 degradation)");
    }
}

/**
 * The bring-up itself, in its own task (see voice_service_ensure_audio()).
 */
static void audio_init_task(void *arg)
{
    (void)arg;
    ensure_audio();
    if (s_init_gave_up) {
        /* The caller already gave up on us; do not change the state now. */
        SYS_LOGW(TAG, "audio bring-up finished after the caller gave up; ignored");
        s_init_task_running = false;
        vTaskDelete(NULL);
        return;
    }
    s_init_result = (s_mic_ok || s_speaker_ok) ? ESP_OK : ESP_ERR_NOT_FOUND;
    s_init_done = true;
    s_init_task_running = false;
    vTaskDelete(NULL);
}

/* ------------------------------------------------------------------------ */
/* Recording                                                                 */
/* ------------------------------------------------------------------------ */

/**
 * Keep the recordings on the card from piling up.
 *
 * Every recording is a raw PCM file of up to 320 KB. Without a policy the
 * card fills up (and every later write gets slower). Keep the newest
 * CONFIG_TODOHELPER_VOICE_KEEP_PCM files and delete the rest.
 */
static void prune_recordings(void)
{
#if CONFIG_TODOHELPER_VOICE_KEEP_PCM > 0
    char *listing = NULL;
    size_t len = 0;
    if (storage_list_dir("ai", &listing, &len) != ESP_OK || listing == NULL) {
        return;
    }

    /* The names are rec_<uptime_ms>.pcm - the number is the age, so sort by
     * it rather than by the string.
     *
     * These arrays are **static**: this runs on the record task, whose stack
     * is small (the capture buffer alone takes 1 KB of it), and 700 bytes of
     * locals there overflowed it - the device crashed with
     * "A stack overflow in task th_record has been detected".
     * Only the record task prunes, so no locking is needed. */
    static uint64_t stamps[CONFIG_TODOHELPER_VOICE_KEEP_PCM + 8];
    static char names[CONFIG_TODOHELPER_VOICE_KEEP_PCM + 8][48];
    size_t count = 0;
    const size_t cap = sizeof(stamps) / sizeof(stamps[0]);

    char *save = NULL;
    for (char *line = strtok_r(listing, "\n", &save); line != NULL;
         line = strtok_r(NULL, "\n", &save)) {
        if (strncmp(line, "rec_", 4) != 0) {
            continue;
        }
        const size_t nlen = strlen(line);
        if (nlen < 5 || nlen >= sizeof(names[0]) || count >= cap) {
            continue;
        }
        uint64_t stamp = 0;
        if (sscanf(line + 4, "%llu", (unsigned long long *)&stamp) != 1) {
            continue;
        }
        stamps[count] = stamp;
        memcpy(names[count], line, nlen + 1);
        count++;
    }
    free(listing);

    if (count <= (size_t)CONFIG_TODOHELPER_VOICE_KEEP_PCM) {
        return;
    }

    /* Sort by the timestamp: the oldest first. */
    for (size_t i = 1; i < count; i++) {
        const uint64_t stamp = stamps[i];
        char name[48];
        memcpy(name, names[i], sizeof(name));
        size_t j = i;
        while (j > 0 && stamps[j - 1] > stamp) {
            stamps[j] = stamps[j - 1];
            memcpy(names[j], names[j - 1], sizeof(names[j]));
            j--;
        }
        stamps[j] = stamp;
        memcpy(names[j], name, sizeof(name));
    }

    for (size_t i = 0; i + (size_t)CONFIG_TODOHELPER_VOICE_KEEP_PCM < count; i++) {
        char rel[96];
        snprintf(rel, sizeof(rel), "ai/%.48s", names[i]);
        (void)storage_delete_file(rel);
        SYS_LOGD(TAG, "pruned the oldest recording %s", rel);
    }
#endif
}

static void record_task(void *arg)
{
    (void)arg;

    esp_codec_dev_handle_t mic = mic_handle();
    /* esp_codec_dev_open() takes a non-const pointer. */
    esp_codec_dev_sample_info_t fs = {
        .sample_rate = VOICE_CODEC_RATE,
        .channel = VOICE_CODEC_CHANNELS,
        .bits_per_sample = VOICE_CODEC_BITS,
    };

    /*
     * One chip, two paths: take turns with the player.
     *
     * The result **must** be checked (R16): the old code ignored it and then
     * gave the semaphore back unconditionally, so a recording that never got
     * the lock still called esp_codec_dev_open() (fighting the player for the
     * ES8389 registers) and released a mutex it did not own. With a recursive
     * mutex that even "works" silently; with the plain mutex it corrupts the
     * count. `locked` records what we actually own, and the exit gives once.
     */
    bool locked = false;
    if (s_codec_lock != NULL) {
        locked = (xSemaphoreTake(s_codec_lock, pdMS_TO_TICKS(VOICE_CODEC_LOCK_WAIT_MS)) == pdTRUE);
        if (!locked) {
            SYS_LOGW(TAG, "codec stayed busy for %d ms; dropping this capture",
                     VOICE_CODEC_LOCK_WAIT_MS);
            s_recording = false;
            vTaskDelete(NULL);
            return;
        }
    }

    if (esp_codec_dev_open(mic, &fs) != ESP_OK) {
        SYS_LOGE(TAG, "codec open for capture failed");
        s_recording = false;
        if (locked) {
            xSemaphoreGive(s_codec_lock);
        }
        vTaskDelete(NULL);
        return;
    }

    int16_t chunk[VOICE_READ_CHUNK];
    size_t produced = 0;
    uint32_t frames_since_decimate = 0;
    int32_t acc[VOICE_DECIMATE] = { 0 };
    size_t acc_index = 0;
    int32_t peak = 0;
    int read_error_logged = 0;
    int consecutive_read_errors = 0;
    bool capture_failed = false;

    /*
     * Wall-clock deadline (R16). The sample counter alone is not a bound: if
     * the I2S/decimation path stops producing samples (codec wedged, DMA
     * stall) `produced` stops growing but the loop keeps running, holding the
     * codec lock forever. Give the capture VOICE_MAX_RECORD_MS plus a generous
     * slack for open/close.
     */
    const int64_t deadline_us =
        esp_timer_get_time() + (int64_t)(VOICE_MAX_RECORD_MS + VOICE_RECORD_DEADLINE_SLACK_MS) * 1000;

    /*
     * Silence truncation (v2.0.0): the button path ends on the second press,
     * but the *wake-word* path has no second press - the recording must end
     * by itself or the user waits out the full 10 s before the reply starts.
     * The timer only starts after speech was actually heard, so leading
     * silence never truncates anything, and a threshold of 800 (out of 32767)
     * is far below speech but above the idle mic noise floor measured by the
     * audio probe (peak readings in the thousands when spoken to).
     */
    const int32_t silence_threshold = 800;
    const size_t silence_limit = (size_t)VOICE_SAMPLE_RATE * 2500 / 1000;
    size_t silence_samples = 0;
    bool heard_speech = false;

    int64_t last_rms_us = 0;
    while (!s_stop_requested && produced < VOICE_MAX_SAMPLES) {
        /* Hard wall-clock bound (see the deadline comment above). */
        if (esp_timer_get_time() >= deadline_us) {
            SYS_LOGW(TAG, "capture hit the %d ms deadline; stopping",
                     VOICE_MAX_RECORD_MS + VOICE_RECORD_DEADLINE_SLACK_MS);
            capture_failed = (produced == 0);
            break;
        }

        /*
         * esp_codec_dev_read() returns an **error code**, not a byte count:
         * 0 (ESP_CODEC_DEV_OK) means the read succeeded, negative means it
         * failed (no data yet / timeout). The byte count is not exposed by
         * that API - the data interface blocks until the buffer is full or the
         * timeout expires, so a successful read means the whole chunk is
         * valid.
         *
         * (The first version of this loop read it as a byte count, so every
         * successful read looked like "0 bytes" and the buffer was thrown
         * away - the microphone looked dead when it was not.)
         */
        const int ret = esp_codec_dev_read(mic, chunk, sizeof(chunk));
        if (ret != 0) {
            /* Log the first failure only: the reason is what tells "no samples
             * because the codec never clocks out data" from "no samples because
             * the read API works differently than I assumed". */
            if (read_error_logged == 0) {
                read_error_logged = 1;
                SYS_LOGW(TAG, "capture read failed: %d (0x%x); no samples yet",
                         ret, (unsigned)ret);
            }
            /*
             * A run of failures means the codec is not coming back (R16):
             * bail out instead of holding the codec lock forever. The counter
             * resets on the first good read, so a single glitch does not
             * abort a recording.
             */
            if (++consecutive_read_errors > VOICE_READ_ERROR_MAX) {
                SYS_LOGE(TAG, "capture aborted after %d consecutive read errors",
                         consecutive_read_errors);
                capture_failed = true;
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }
        consecutive_read_errors = 0;

        const int64_t now_us = esp_timer_get_time();
        if (now_us - last_rms_us >= 45000) {
            last_rms_us = now_us;
            uint32_t abs_sum = 0;
            const size_t n_samp = sizeof(chunk) / sizeof(int16_t);
            for (size_t k = 0; k < n_samp; k += 2) {
                int32_t v = chunk[k];
                abs_sum += (uint32_t)(v < 0 ? -v : v);
            }
            const uint32_t avg = abs_sum / (uint32_t)(n_samp / 2);
            uint32_t lvl = (avg * 100u) / 6000u;
            if (lvl > 100u) lvl = 100u;
            idle_face_set_audio_level((uint8_t)lvl);
        }

        const size_t samples = sizeof(chunk) / sizeof(int16_t);
        for (size_t i = 0; i + 1 < samples; i += VOICE_CODEC_CHANNELS) {
            /* Downmix to mono first, then decimate 48 kHz -> 16 kHz. */
            const int32_t mono = ((int32_t)chunk[i] + (int32_t)chunk[i + 1]) / 2;
            acc[acc_index++] = mono;
            frames_since_decimate++;

            if (acc_index >= VOICE_DECIMATE) {
                int32_t sum = 0;
                for (size_t k = 0; k < VOICE_DECIMATE; k++) {
                    sum += acc[k];
                }
                s_pcm[produced++] = (int16_t)(sum / (int32_t)VOICE_DECIMATE);
                acc_index = 0;
                const int32_t sample = sum / (int32_t)VOICE_DECIMATE;
                const int32_t magnitude = (sample < 0) ? -sample : sample;
                if (magnitude > peak) {
                    peak = magnitude;
                }
                /* Silence truncation, after speech was heard (see above). */
                if (magnitude > silence_threshold) {
                    heard_speech = true;
                    silence_samples = 0;
                } else if (heard_speech) {
                    if (++silence_samples >= silence_limit) {
                        SYS_LOGI(TAG, "silence truncation after speech (2.5 s)");
                        s_stop_requested = true;
                        break;
                    }
                }
                if (produced >= VOICE_MAX_SAMPLES) {
                    break;
                }
            }
        }
        (void)frames_since_decimate;
    }

    esp_codec_dev_close(mic);
    /* Give back only what we took (R16). */
    if (locked) {
        xSemaphoreGive(s_codec_lock);
        locked = false;
    }
    s_pcm_count = produced;
    s_pcm_ms = (uint32_t)((produced * 1000) / VOICE_SAMPLE_RATE);
    s_pcm_peak = peak;
    s_recording = false;
    idle_face_set_audio_level(0);

    voice_recording_t info = {
        .samples = s_pcm,
        .count = produced,
        .duration_ms = s_pcm_ms,
        .saved = false,
    };

#if CONFIG_TODOHELPER_VOICE_SAVE_PCM
    if (storage_available() && produced > 0) {
        snprintf(info.path, sizeof(info.path), "ai/rec_%llu.pcm",
                 (unsigned long long)sys_time_ms());
        if (storage_write_file(info.path, s_pcm, produced * sizeof(int16_t)) == ESP_OK) {
            info.saved = true;
            prune_recordings();
        } else {
            info.path[0] = '\0';
        }
    }
#endif

    if (capture_failed) {
        /* 明确上报失败：下游（ASR / UI）看到 sample 计数异常就知道这次没有
         * 可用的完整音频，不需要等一次空识别才知道。 */
        SYS_LOGW(TAG, "capture failed (%u usable samples)", (unsigned)produced);
    }
    SYS_LOGI(TAG, "recorded %u ms (%u samples)%s", (unsigned)s_pcm_ms, (unsigned)produced,
             info.saved ? ", saved" : "");
    (void)sys_event_post_to(VOICE_EVENT, VOICE_EVENT_RECORD_DONE, &info, sizeof(info));
    vTaskDelete(NULL);
}

esp_err_t voice_service_start_record(void)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_recording) {
        return ESP_OK;
    }

    ensure_audio();
    if (!s_mic_ok) {
        /* Required degradation path: no microphone is not an error, it just
         * means the caller has to fall back to text input. */
        return ESP_ERR_NOT_SUPPORTED;
    }

    if (s_pcm == NULL) {
        return ESP_ERR_NO_MEM;
    }

    s_stop_requested = false;
    s_pcm_count = 0;
    /* Reset the statistics: if the capture fails, the probe must not report
     * the previous recording's numbers. */
    s_pcm_count = 0;
    s_pcm_ms = 0;
    s_pcm_peak = 0;
    s_recording = true;

    (void)sys_event_post_to(VOICE_EVENT, VOICE_EVENT_WAKE, NULL, 0);

    /* 8192: the capture buffer takes 1 KB of this stack and the codec's read
     * path (I2S + esp_codec_dev) needs more on top of it. */
    if (xTaskCreate(record_task, "th_record", VOICE_HTTP_TASK_STACK, NULL, 5, NULL) != pdPASS) {
        s_recording = false;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t voice_service_stop_record(void)
{
    if (!s_recording) {
        return ESP_OK;
    }
    s_stop_requested = true;
    return ESP_OK;
}

/* ------------------------------------------------------------------------ */
/* Playback                                                                  */
/* ------------------------------------------------------------------------ */

/**
 * Expand mono 16 kHz samples to the stereo 48 kHz format the codec/I2S is
 * configured for. Nearest-neighbour is intentional: it is cheap, and voice
 * intelligibility does not need interpolation.
 */
static size_t expand_to_codec(const int16_t *mono, size_t count, int16_t *out, size_t out_cap)
{
    size_t o = 0;
    for (size_t i = 0; i < count; i++) {
        for (int r = 0; r < VOICE_DECIMATE; r++) {
            if (o + 2 > out_cap) {
                return o;
            }
            out[o++] = mono[i];
            out[o++] = mono[i];
        }
    }
    return o;
}

/**
 * Play mono 16 kHz samples through the speaker.
 *
 * Shared by the file playback and the cloud TTS: both end up with the same
 * format (16 kHz / 16 bit / mono).
 */
static esp_err_t play_mono_pcm(const int16_t *mono, size_t count)
{
    if (mono == NULL || count == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    ensure_audio();
    if (!s_speaker_ok) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    /*
     * Set the flag BEFORE taking the lock: the wake listener yields on this
     * flag chunk-by-chunk, so it must be visible while we are still *waiting*
     * for the codec - after the take, it is too late (the listener would keep
     * grabbing the lock for up to a second per batch and the 5 s wait below
     * expired on the real board: "playback gave up waiting for the codec").
     */
    s_playing = true;

    esp_codec_dev_handle_t spk = speaker_handle();
    esp_codec_dev_sample_info_t fs = {
        .sample_rate = VOICE_CODEC_RATE,
        .channel = VOICE_CODEC_CHANNELS,
        .bits_per_sample = VOICE_CODEC_BITS,
    };

    /* Same chip as the microphone: take turns with the recorder. */
    if (s_codec_lock != NULL) {
        if (xSemaphoreTake(s_codec_lock, pdMS_TO_TICKS(5000)) != pdTRUE) {
            s_playing = false;
            SYS_LOGW(TAG, "playback gave up waiting for the codec");
            return ESP_ERR_TIMEOUT;
        }
    }

    if (esp_codec_dev_open(spk, &fs) != ESP_OK) {
        if (s_codec_lock != NULL) {
            xSemaphoreGive(s_codec_lock);
        }
        s_playing = false;
        return ESP_FAIL;
    }
    (void)esp_codec_dev_set_out_vol(spk, 70);

    size_t done = 0;
    int64_t last_rms_us = 0;
    while (done < count && s_playing) {
        const size_t chunk = (count - done > 256) ? 256 : (count - done);
        const int64_t now_us = esp_timer_get_time();
        if (now_us - last_rms_us >= 45000 && chunk > 0) {
            last_rms_us = now_us;
            uint32_t abs_sum = 0;
            for (size_t k = 0; k < chunk; k++) {
                int32_t v = mono[done + k];
                abs_sum += (uint32_t)(v < 0 ? -v : v);
            }
            const uint32_t avg = abs_sum / (uint32_t)chunk;
            uint32_t lvl = (avg * 100u) / 8000u;
            if (lvl > 100u) lvl = 100u;
            idle_face_set_audio_level((uint8_t)lvl);
        }
        const size_t out = expand_to_codec(&mono[done], chunk, s_play_buf, VOICE_PLAY_CHUNK);
        if (out > 0 && esp_codec_dev_write(spk, s_play_buf, out * sizeof(int16_t)) != ESP_OK) {
            break;
        }
        done += chunk;
    }

    esp_codec_dev_close(spk);
    idle_face_set_audio_level(0);
    if (s_codec_lock != NULL) {
        xSemaphoreGive(s_codec_lock);
    }
    s_playing = false;

    const esp_err_t play_result = ESP_OK;
    (void)sys_event_post_to(VOICE_EVENT, VOICE_EVENT_PLAY_DONE, &play_result, sizeof(play_result));
    return ESP_OK;
}

esp_err_t voice_service_play(const char *pcm_path)
{
    if (pcm_path == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!storage_available()) {
        return ESP_ERR_INVALID_STATE;
    }

    size_t size = 0;
    if (storage_exists(pcm_path, &size) != ESP_OK || size < sizeof(int16_t)) {
        return ESP_ERR_NOT_FOUND;
    }

    int16_t *raw = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
    if (raw == NULL) {
        raw = malloc(size);
    }
    if (raw == NULL) {
        return ESP_ERR_NO_MEM;
    }

    size_t len = size;
    if (storage_read_file(pcm_path, raw, &len) != ESP_OK) {
        free(raw);
        return ESP_FAIL;
    }

    const esp_err_t err = play_mono_pcm(raw, len / sizeof(int16_t));
    free(raw);
    return err;
}

esp_err_t voice_service_stop_play(void)
{
    s_playing = false;
    return ESP_OK;
}

/* ------------------------------------------------------------------------ */
/* Cloud ASR / TTS                                                           */
/* ------------------------------------------------------------------------ */

/** Response accumulator used by the speech endpoints. */
typedef struct {
    char *buf;
    size_t len;
    size_t cap;
    bool overflow;
} voice_body_t;

/**
 * The biggest speech response we accept.
 *
 * A TTS answer is raw PCM: 16 kHz / 16 bit / mono = 32 KB per second, so
 * 256 KB was only 8 seconds of speech - and anything longer was thrown away
 * whole. 1 MB gives ~32 seconds, which covers a normal answer.
 */
#define VOICE_MAX_RESPONSE (1024 * 1024)

static esp_err_t voice_http_event(esp_http_client_event_t *evt)
{
    voice_body_t *ctx = (voice_body_t *)evt->user_data;
    if (ctx == NULL || evt->event_id != HTTP_EVENT_ON_DATA || evt->data_len <= 0) {
        return ESP_OK;
    }
    if (ctx->overflow || ctx->len + (size_t)evt->data_len >= VOICE_MAX_RESPONSE) {
        ctx->overflow = true;
        return ESP_OK;
    }

    if (ctx->buf == NULL) {
        ctx->cap = 4096;
        /* PSRAM: a TTS answer is raw PCM (16 kHz / 16 bit / mono = 32 KB per
         * second), so the response can be hundreds of KB - that never fits in
         * internal RAM. */
        ctx->buf = heap_caps_malloc(ctx->cap, MALLOC_CAP_SPIRAM);
        if (ctx->buf == NULL) {
            ctx->overflow = true;
            return ESP_OK;
        }
        ctx->buf[0] = '\0';
    }
    if (ctx->len + (size_t)evt->data_len + 1 > ctx->cap) {
        size_t grown = ctx->cap * 2;
        while (grown < ctx->len + (size_t)evt->data_len + 1) {
            grown *= 2;
        }
        /* Explicit PSRAM caps: plain realloc() would move a small block into
         * internal RAM (and a big one could not be allocated there at all). */
        char *bigger = heap_caps_realloc(ctx->buf, grown, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (bigger == NULL) {
            ctx->overflow = true;
            return ESP_OK;
        }
        ctx->buf = bigger;
        ctx->cap = grown;
    }

    memcpy(ctx->buf + ctx->len, evt->data, evt->data_len);
    ctx->len += (size_t)evt->data_len;
    ctx->buf[ctx->len] = '\0';
    return ESP_OK;
}

/** DeepSeek native ASR tool endpoint (reuses SYS_KEY_AI_API_KEY). */
#define VOICE_DEEPSEEK_ASR_URL "https://api.deepseek.com/v1/tools/asr"
#define VOICE_MULTIPART_BOUNDARY "----ToDoHelperBoundary7MA4YWxkTrZu0gW"

static bool deepseek_get_api_key(char *buf, size_t size)
{
    if (buf == NULL || size == 0) {
        return false;
    }
    buf[0] = '\0';
    (void)sys_config_get_str_or(SYS_KEY_AI_API_KEY, buf, size, "");
    return buf[0] != '\0';
}

static bool deepseek_has_api_key(void)
{
    char key[128];
    return deepseek_get_api_key(key, sizeof(key));
}

static bool url_is_deepseek_asr(const char *url)
{
    if (url == NULL || url[0] == '\0') {
        return false;
    }
    if (strcmp(url, "deepseek") == 0) {
        return true;
    }
    return strstr(url, "api.deepseek.com") != NULL && strstr(url, "/tools/asr") != NULL;
}

/**
 * Decide whether ASR should use DeepSeek's native /v1/tools/asr API.
 *
 * Priority:
 *   1. Explicit custom asr_url (non-DeepSeek) -> custom raw PCM protocol.
 *   2. Explicit "deepseek" or api.deepseek.com/.../tools/asr -> DeepSeek ASR.
 *   3. Empty asr_url + configured DeepSeek API key -> automatic DeepSeek ASR.
 */
static bool asr_uses_deepseek(const char **out_url)
{
    if (s_asr_url[0] == '\0') {
        if (deepseek_has_api_key()) {
            if (out_url != NULL) {
                *out_url = VOICE_DEEPSEEK_ASR_URL;
            }
            return true;
        }
        return false;
    }
    if (url_is_deepseek_asr(s_asr_url)) {
        if (out_url != NULL) {
            *out_url = (strcmp(s_asr_url, "deepseek") == 0) ? VOICE_DEEPSEEK_ASR_URL : s_asr_url;
        }
        return true;
    }
    return false;
}

static void build_wav_header(uint8_t hdr[44], uint32_t sample_rate, uint16_t channels,
                             uint16_t bits_per_sample, uint32_t data_bytes)
{
    const uint32_t riff_size = 36u + data_bytes;
    const uint32_t byte_rate = sample_rate * channels * (bits_per_sample / 8u);
    const uint16_t block_align = (uint16_t)(channels * (bits_per_sample / 8u));

    memcpy(hdr + 0, "RIFF", 4);
    hdr[4]  = (uint8_t)(riff_size & 0xFFu);
    hdr[5]  = (uint8_t)((riff_size >> 8) & 0xFFu);
    hdr[6]  = (uint8_t)((riff_size >> 16) & 0xFFu);
    hdr[7]  = (uint8_t)((riff_size >> 24) & 0xFFu);
    memcpy(hdr + 8, "WAVE", 4);
    memcpy(hdr + 12, "fmt ", 4);
    hdr[16] = 16;
    hdr[17] = 0;
    hdr[18] = 0;
    hdr[19] = 0;
    hdr[20] = 1;
    hdr[21] = 0;
    hdr[22] = (uint8_t)(channels & 0xFFu);
    hdr[23] = (uint8_t)((channels >> 8) & 0xFFu);
    hdr[24] = (uint8_t)(sample_rate & 0xFFu);
    hdr[25] = (uint8_t)((sample_rate >> 8) & 0xFFu);
    hdr[26] = (uint8_t)((sample_rate >> 16) & 0xFFu);
    hdr[27] = (uint8_t)((sample_rate >> 24) & 0xFFu);
    hdr[28] = (uint8_t)(byte_rate & 0xFFu);
    hdr[29] = (uint8_t)((byte_rate >> 8) & 0xFFu);
    hdr[30] = (uint8_t)((byte_rate >> 16) & 0xFFu);
    hdr[31] = (uint8_t)((byte_rate >> 24) & 0xFFu);
    hdr[32] = (uint8_t)(block_align & 0xFFu);
    hdr[33] = (uint8_t)((block_align >> 8) & 0xFFu);
    hdr[34] = (uint8_t)(bits_per_sample & 0xFFu);
    hdr[35] = (uint8_t)((bits_per_sample >> 8) & 0xFFu);
    memcpy(hdr + 36, "data", 4);
    hdr[40] = (uint8_t)(data_bytes & 0xFFu);
    hdr[41] = (uint8_t)((data_bytes >> 8) & 0xFFu);
    hdr[42] = (uint8_t)((data_bytes >> 16) & 0xFFu);
    hdr[43] = (uint8_t)((data_bytes >> 24) & 0xFFu);
}

/**
 * POST @p body and hand the response back through @p response (heap, the
 * caller frees it) and its byte length through @p response_len.
 *
 * The length matters for the TTS path: the answer is raw PCM, so it is not
 * text and must not be measured with strlen().
 */
static esp_err_t http_post(const char *url, const char *content_type, const char *auth_header,
                           const void *body, size_t body_len, char **response,
                           size_t *response_len)
{
    *response = NULL;
    if (response_len != NULL) {
        *response_len = 0;
    }

    voice_body_t ctx = { 0 };
    const esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = CONFIG_TODOHELPER_VOICE_HTTP_TIMEOUT_MS,
        .event_handler = voice_http_event,
        .user_data = &ctx,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .keep_alive_enable = false,
    };

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (client == NULL) {
        return ESP_ERR_NO_MEM;
    }

    esp_http_client_set_header(client, "Content-Type", content_type);
    if (auth_header != NULL && auth_header[0] != '\0') {
        esp_http_client_set_header(client, "Authorization", auth_header);
    }
    esp_http_client_set_post_field(client, (const char *)body, (int)body_len);

    esp_err_t err = esp_http_client_perform(client);
    const int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (err != ESP_OK) {
        free(ctx.buf);
        return err;
    }
    if (status != 200) {
        if (ctx.buf != NULL && ctx.len > 0) {
            SYS_LOGW(TAG, "speech endpoint returned HTTP %d: %.160s", status, ctx.buf);
        } else {
            SYS_LOGW(TAG, "speech endpoint returned HTTP %d", status);
        }
        free(ctx.buf);
        return ESP_ERR_INVALID_RESPONSE;
    }
    if (ctx.buf == NULL || ctx.overflow) {
        free(ctx.buf);
        return ESP_ERR_INVALID_SIZE;
    }

    *response = ctx.buf;
    if (response_len != NULL) {
        *response_len = ctx.len;
    }
    return ESP_OK;
}

static esp_err_t post_deepseek_asr(const char *url, const int16_t *pcm, size_t sample_count,
                                   char **response)
{
    char api_key[128];
    if (!deepseek_get_api_key(api_key, sizeof(api_key))) {
        SYS_LOGW(TAG, "DeepSeek ASR requires ai_api_key");
        return ESP_ERR_INVALID_STATE;
    }

    char auth[144];
    snprintf(auth, sizeof(auth), "Bearer %s", api_key);

    static const char part_hdr[] =
        "--" VOICE_MULTIPART_BOUNDARY "\r\n"
        "Content-Disposition: form-data; name=\"file\"; filename=\"speech.wav\"\r\n"
        "Content-Type: audio/wav\r\n"
        "\r\n";
    static const char part_ftr[] =
        "\r\n--" VOICE_MULTIPART_BOUNDARY "--\r\n";

    const size_t hdr_len = sizeof(part_hdr) - 1;
    const size_t ftr_len = sizeof(part_ftr) - 1;
    const size_t pcm_bytes = sample_count * sizeof(int16_t);
    const size_t total_len = hdr_len + 44u + pcm_bytes + ftr_len;

    /* Allocate in PSRAM: up to ~1.92 MB for a 60 s recording. */
    uint8_t *body = heap_caps_malloc(total_len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (body == NULL) {
        body = malloc(total_len);
    }
    if (body == NULL) {
        SYS_LOGE(TAG, "DeepSeek ASR multipart buffer alloc failed (%u B)", (unsigned)total_len);
        return ESP_ERR_NO_MEM;
    }

    size_t pos = 0;
    memcpy(body + pos, part_hdr, hdr_len);
    pos += hdr_len;
    build_wav_header(body + pos, VOICE_SAMPLE_RATE, 1, 16, (uint32_t)pcm_bytes);
    pos += 44u;
    memcpy(body + pos, pcm, pcm_bytes);
    pos += pcm_bytes;
    memcpy(body + pos, part_ftr, ftr_len);
    pos += ftr_len;

    const char *content_type = "multipart/form-data; boundary=" VOICE_MULTIPART_BOUNDARY;
    SYS_LOGI(TAG, "DeepSeek ASR upload: %u ms (%u B wav)", (unsigned)s_pcm_ms,
             (unsigned)(44u + pcm_bytes));
    const esp_err_t err = http_post(url, content_type, auth, body, pos, response, NULL);
    free(body);
    return err;
}

bool voice_service_asr_configured(void)
{
    if (s_asr_url[0] != '\0') {
        return url_is_deepseek_asr(s_asr_url) ? deepseek_has_api_key() : true;
    }
    return deepseek_has_api_key();
}

bool voice_service_tts_configured(void)
{
    return s_tts_url[0] != '\0';
}

esp_err_t voice_service_set_asr_endpoint(const char *url)
{
    if (url == NULL || url[0] == '\0') {
        s_asr_url[0] = '\0';
        return sys_config_erase(SYS_KEY_ASR_URL);
    }
    if (strlen(url) >= sizeof(s_asr_url)) {
        return ESP_ERR_INVALID_SIZE;
    }
    strlcpy(s_asr_url, url, sizeof(s_asr_url));
    return sys_config_set_str(SYS_KEY_ASR_URL, s_asr_url);
}

esp_err_t voice_service_set_tts_endpoint(const char *url)
{
    if (url == NULL || url[0] == '\0') {
        s_tts_url[0] = '\0';
        return sys_config_erase(SYS_KEY_TTS_URL);
    }
    if (strlen(url) >= sizeof(s_tts_url)) {
        return ESP_ERR_INVALID_SIZE;
    }
    strlcpy(s_tts_url, url, sizeof(s_tts_url));
    return sys_config_set_str(SYS_KEY_TTS_URL, s_tts_url);
}

esp_err_t voice_service_transcribe_last(void)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!voice_service_asr_configured()) {
        /* FR7 degradation: tell the UI to fall back to the keyboard / HTTP text. */
        const char *empty = "";
        (void)sys_event_post_to(VOICE_EVENT, VOICE_EVENT_ASR_DONE, empty, 1);
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (s_pcm_count == 0) {
        return ESP_ERR_INVALID_STATE;
    }

    char *response = NULL;
    const char *ds_url = NULL;
    esp_err_t err;
    if (asr_uses_deepseek(&ds_url)) {
        err = post_deepseek_asr(ds_url, s_pcm, s_pcm_count, &response);
    } else {
        err = http_post(s_asr_url, "application/octet-stream", NULL, s_pcm,
                        s_pcm_count * sizeof(int16_t), &response, NULL);
    }
    if (err != ESP_OK) {
        const char *empty = "";
        (void)sys_event_post_to(VOICE_EVENT, VOICE_EVENT_ASR_DONE, empty, 1);
        return err;
    }

    char text[VOICE_TEXT_MAX] = { 0 };
    /* Depth-limited parse: a malformed answer must not blow the stack. */
    cJSON *root = sys_json_parse(response, 16);
    if (root != NULL) {
        const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, "text");
        if (cJSON_IsString(item)) {
            strlcpy(text, item->valuestring, sizeof(text));
        }
        cJSON_Delete(root);
    }
    free(response);

    (void)sys_event_post_to(VOICE_EVENT, VOICE_EVENT_ASR_DONE, text, strlen(text) + 1);
    return (text[0] != '\0') ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

esp_err_t voice_service_speak(const char *text)
{
    return voice_service_speak_ex(text, NULL);
}

static esp_err_t voice_service_speak_ex(const char *text, const char *extra_json)
{
    if (text == NULL || text[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    if (!voice_service_tts_configured()) {
        /* Degradation: the UI shows a bubble instead of playing audio. */
        return ESP_ERR_NOT_SUPPORTED;
    }

    cJSON *root = cJSON_CreateObject();
    if (root == NULL) {
        return ESP_ERR_NO_MEM;
    }
    /* Extra fields first (tone / text_lang / split_method ...), then text and
     * sample_rate last so they cannot be overridden by a hostile extra. */
    if (extra_json != NULL && extra_json[0] != '\0') {
        cJSON *extra_root = sys_json_parse(extra_json, 8);
        if (cJSON_IsObject(extra_root)) {
            cJSON *field = extra_root->child;
            while (field != NULL) {
                cJSON *next = field->next;
                cJSON_DetachItemViaPointer(extra_root, field);
                cJSON_AddItemToObject(root, field->string, field);
                field = next;
            }
        }
        cJSON_Delete(extra_root);
    }
    cJSON_AddStringToObject(root, "text", text);
    cJSON_AddNumberToObject(root, "sample_rate", VOICE_SAMPLE_RATE);
    char *json = cJSON_PrintUnformatted(root);
    /* 取证日志（v2.2.1 查 extra 丢失时加的探针）留 DEBUG：它把整份 TTS 请求体
     * 连同用户说的话打进串口，INFO 下既占 UART 时间也把用户内容留在日志里。 */
    SYS_LOGD(TAG, "speak_ex: extra_json=%s body=%s",
             extra_json ? extra_json : "(null)", json ? json : "?");
    cJSON_Delete(root);
    if (json == NULL) {
        return ESP_ERR_NO_MEM;
    }

    char *response = NULL;
    size_t response_len = 0;
    esp_err_t err = http_post(s_tts_url, "application/json", NULL, json, strlen(json),
                              &response, &response_len);
    cJSON_free(json);
    if (err != ESP_OK) {
        return err;
    }

    /* The endpoint answers with raw PCM (16 kHz / 16 bit / mono) - play it. */
    const size_t samples = response_len / sizeof(int16_t);
    if (samples == 0) {
        SYS_LOGW(TAG, "TTS endpoint returned no audio");
        free(response);
        return ESP_ERR_INVALID_SIZE;
    }

    const esp_err_t play_err = play_mono_pcm((const int16_t *)response, samples);
    free(response);

    /* Tell the UI how it went: a silent failure (no sound, no message) is the
     * worst kind - the user cannot tell "it did not work" from "it is talking". */
    if (play_err != ESP_OK) {
        (void)sys_event_post_to(VOICE_EVENT, VOICE_EVENT_PLAY_DONE, &play_err, sizeof(play_err));
    }
    return play_err;
}

/* ------------------------------------------------------------------------ */
/* Background requests (the ASR / TTS calls are blocking)                    */
/* ------------------------------------------------------------------------ */

/**
 * The ASR request in this component's own task.
 *
 * The HTTP round trip to a cloud ASR can take seconds; doing that on the LVGL
 * task would freeze the whole UI. The result arrives as VOICE_EVENT_ASR_DONE.
 */
static void asr_task(void *arg)
{
    (void)arg;
    (void)voice_service_transcribe_last();
    vTaskDelete(NULL);
}

esp_err_t voice_service_start_transcribe(void)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_pcm_count == 0) {
        return ESP_ERR_INVALID_STATE;
    }
    /* 8192: this task does an HTTPS request, and the mbedTLS handshake eats the
     * caller's stack (AGENT.md 9.0.1.4: a TLS task must not go below 6 KB). */
    if (xTaskCreate(asr_task, "th_asr", VOICE_HTTP_TASK_STACK, NULL, 4, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

/** Speak job: the text plus optional extra TTS fields, both heap-owned. */
typedef struct {
    char *text;
    char *extra;   /* JSON object string with tone/lang/split fields, may be NULL */
} speak_job_t;

/** 占住 TTS 单飞位；已经有人在说话就返回 false。 */
static bool speak_claim(void)
{
    bool claimed = false;
    taskENTER_CRITICAL(&s_speak_mux);
    if (!s_speak_busy) {
        s_speak_busy = true;
        claimed = true;
    }
    taskEXIT_CRITICAL(&s_speak_mux);
    return claimed;
}

/** 释放 TTS 单飞位（幂等）。 */
static void speak_release(void)
{
    taskENTER_CRITICAL(&s_speak_mux);
    s_speak_busy = false;
    taskEXIT_CRITICAL(&s_speak_mux);
}

/**
 * The TTS request in this component's own task.
 *
 * The HTTP round trip plus the playback are both blocking; the result arrives
 * as VOICE_EVENT_PLAY_DONE.
 */
static void tts_task(void *arg)
{
    speak_job_t *job = (speak_job_t *)arg;
    (void)voice_service_speak_ex(job->text, job->extra);
    /* 唯一出口：先把单飞闸门还回去，避免「播完就锁死」的状态泄漏（R17）。 */
    speak_release();
    /* Both strings were copied for us by voice_service_speak_async_ex(). */
    free(job->text);
    free(job->extra);
    free(job);
    vTaskDelete(NULL);
}

esp_err_t voice_service_speak_async(const char *text)
{
    return voice_service_speak_async_ex(text, NULL);
}

/**
 * speak_async with extra fields for the TTS endpoint (v2.2.0).
 *
 * @p extra_json is a full JSON **object** string (e.g.
 * `{"tone":"angry","text_lang":"zh","split_method":"cut3"}`); its fields are
 * merged into the request body next to "text". NULL means no extras. Both
 * strings are copied onto the heap: the caller's buffers may be gone by the
 * time the task runs.
 */
esp_err_t voice_service_speak_async_ex(const char *text, const char *extra_json)
{
    if (text == NULL || text[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    /* 单飞（R17）：上一句还没播完就拒绝，不并发开第二个 th_tts。 */
    if (!speak_claim()) {
        SYS_LOGW(TAG, "speak rejected: the previous utterance is still playing");
        return ESP_ERR_INVALID_STATE;
    }

    speak_job_t *job = heap_caps_malloc(sizeof(speak_job_t), MALLOC_CAP_SPIRAM);
    if (job == NULL) {
        job = malloc(sizeof(speak_job_t));
    }
    if (job == NULL) {
        speak_release();
        return ESP_ERR_NO_MEM;
    }
    job->text = NULL;
    job->extra = NULL;

    const size_t len = strlen(text) + 1;
    job->text = heap_caps_malloc(len, MALLOC_CAP_SPIRAM);
    if (job->text == NULL) {
        job->text = malloc(len);
    }
    if (job->text == NULL) {
        free(job);
        speak_release();
        return ESP_ERR_NO_MEM;
    }
    memcpy(job->text, text, len);

    if (extra_json != NULL && extra_json[0] != '\0') {
        job->extra = strdup(extra_json);
        if (job->extra == NULL) {
            free(job->text);
            free(job);
            speak_release();
            return ESP_ERR_NO_MEM;
        }
    }

    if (xTaskCreate(tts_task, "th_tts", VOICE_HTTP_TASK_STACK, job, 4, NULL) != pdPASS) {
        free(job->text);
        free(job->extra);
        free(job);
        speak_release();
        return ESP_ERR_NO_MEM;
    }
    /* 成功之后由 tts_task 在退出时释放单飞位。 */
    return ESP_OK;
}

/* ------------------------------------------------------------------------ */
/* Configuration / HTTP                                                      */
/* ------------------------------------------------------------------------ */

esp_err_t voice_service_set_wake_mode(voice_wake_mode_t mode)
{
    s_wake_mode = mode;
    esp_err_t err = sys_config_set_i32(SYS_KEY_VOICE_WAKE, (int32_t)mode);
    SYS_LOGI(TAG, "wake mode set to '%s'", voice_service_wake_mode_name(mode));

    /* Keyword wake is the only mode with a running pipeline: start it right
     * away (its AFE/memory cost is the point) and stop it when leaving the
     * mode, so "none"/"button" cost nothing again. */
    if (mode == VOICE_WAKE_KEYWORD) {
        const esp_err_t wake_err = voice_wake_start();
        if (wake_err != ESP_OK) {
            SYS_LOGW(TAG, "keyword wake did not start: %s", esp_err_to_name(wake_err));
        }
    } else {
        voice_wake_stop();
    }
    return err;
}

voice_wake_mode_t voice_service_get_wake_mode(void)
{
    return s_wake_mode;
}

static esp_err_t voice_status_get_handler(httpd_req_t *req)
{
    /*
     * Report the board's **capability** without bringing the audio up.
     *
     * Bringing it up costs ~20 KB of internal RAM (the I2S DMA buffers and the
     * codec handles) and it is never released - so a status query must not do
     * it. Before this change, merely expanding the web console's AI section
     * permanently took that RAM.
     *
     * "audio_ready" says whether the hardware has actually been started yet
     * (it starts when a voice feature is used).
     */
    cJSON *root = cJSON_CreateObject();
    if (root == NULL) {
        return http_reply_esp_error(req, ESP_ERR_NO_MEM, "voice status");
    }

    cJSON_AddBoolToObject(root, "microphone", voice_service_microphone_capable());
    cJSON_AddBoolToObject(root, "speaker", voice_service_speaker_capable());
    cJSON_AddBoolToObject(root, "audio_ready", voice_service_audio_ready());
    cJSON_AddBoolToObject(root, "recording", voice_service_is_recording());
    cJSON_AddBoolToObject(root, "asr_configured", voice_service_asr_configured());
    const char *asr_prov = "none";
    if (asr_uses_deepseek(NULL)) {
        asr_prov = "deepseek";
    } else if (s_asr_url[0] != '\0') {
        asr_prov = "custom";
    }
    cJSON_AddStringToObject(root, "asr_provider", asr_prov);
    cJSON_AddBoolToObject(root, "tts_configured", voice_service_tts_configured());
    cJSON_AddStringToObject(root, "wake_mode",
                            voice_service_wake_mode_name(voice_service_get_wake_mode()));
    cJSON_AddNumberToObject(root, "last_ms", (double)s_pcm_ms);

    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);

    const esp_err_t err = http_reply_ok(req, json);
    cJSON_free(json);
    return err;
}

static esp_err_t voice_config_post_handler(httpd_req_t *req)
{
    char *body = NULL;
    if (http_read_body(req, &body, NULL) != ESP_OK) {
        return http_reply_bad_request(req, "missing body");
    }

    /* Depth-limited parse: a malformed body must not blow the stack. */
    cJSON *root = sys_json_parse(body, 16);
    free(body);
    if (root == NULL) {
        return http_reply_bad_request(req, "invalid json");
    }

    const cJSON *asr = cJSON_GetObjectItemCaseSensitive(root, "asr_url");
    const cJSON *tts = cJSON_GetObjectItemCaseSensitive(root, "tts_url");
    const cJSON *wake = cJSON_GetObjectItemCaseSensitive(root, "wake_mode");

    if (cJSON_IsString(asr)) {
        (void)voice_service_set_asr_endpoint(asr->valuestring);
    }
    if (cJSON_IsString(tts)) {
        (void)voice_service_set_tts_endpoint(tts->valuestring);
    }
    if (cJSON_IsString(wake)) {
        voice_wake_mode_t mode = VOICE_WAKE_BUTTON;
        if (strcmp(wake->valuestring, "none") == 0) {
            mode = VOICE_WAKE_NONE;
        } else if (strcmp(wake->valuestring, "keyword") == 0) {
            mode = VOICE_WAKE_KEYWORD;
        }
        (void)voice_service_set_wake_mode(mode);
    }
    cJSON_Delete(root);

    return voice_status_get_handler(req);
}

/**
 * POST /api/v1/voice/speak  {"text":"..."}
 *
 * 上位机的「文本转语音」：设备用配置的 tts_url 合成并从喇叭播放。
 * voice_service_speak_async() 把 HTTPS 合成 + 播放都放到自己的任务里，
 * handler 立刻返回 —— 决不能在 httpd 任务里等一次 TTS 往返
 * （AGENT.md §9.0.1.4：长操作必须离开 httpd）。
 * 结果通过 VOICE_EVENT_PLAY_DONE 到达（AI 页已订阅并显示）。
 */
static esp_err_t voice_speak_post_handler(httpd_req_t *req)
{
    if (!voice_service_tts_configured()) {
        return http_reply_bad_request(req, "no tts endpoint configured (POST /api/v1/voice/config)");
    }

    char *body = NULL;
    if (http_read_body(req, &body, NULL) != ESP_OK) {
        return http_reply_bad_request(req, "missing body");
    }
    cJSON *root = sys_json_parse(body, 16);
    free(body);
    if (root == NULL) {
        return http_reply_bad_request(req, "invalid json");
    }

    const cJSON *text = cJSON_GetObjectItemCaseSensitive(root, "text");
    if (!cJSON_IsString(text) || text->valuestring[0] == '\0' ||
        strlen(text->valuestring) >= VOICE_TEXT_MAX) {
        cJSON_Delete(root);
        return http_reply_bad_request(req, "need non-empty \"text\" up to VOICE_TEXT_MAX chars");
    }
    char text_copy[VOICE_TEXT_MAX];
    strlcpy(text_copy, text->valuestring, sizeof(text_copy));

    /* Optional TTS tuning (v2.2.0): tone / text_lang / split_method are passed
     * through verbatim to the endpoint (the gateway maps them to GPT-SoVITS
     * parameters). Unknown/missing keys are simply absent.
     *
     * 构造的是**完整 JSON 对象**（含花括号）——v2.2.0 首版是裸片段
     * （"tone":…,…），speak_ex 里的 sys_json_parse 解析失败，字段全部
     * 静默丢失（真机取证：extra_used=52 而 body 一个 extra 字段都没有）。 */
    char extra[194] = "{";
    size_t extra_used = 1;
    static const char *const extra_keys[] = { "tone", "text_lang", "split_method" };
    for (size_t i = 0; i < sizeof(extra_keys) / sizeof(extra_keys[0]); i++) {
        const cJSON *f = cJSON_GetObjectItemCaseSensitive(root, extra_keys[i]);
        if (!cJSON_IsString(f) || f->valuestring[0] == '\0') {
            continue;
        }
        const int n = snprintf(extra + extra_used, sizeof(extra) - extra_used,
                               "%s\"%s\":\"%s\"", (extra_used > 1 ? "," : ""),
                               extra_keys[i], f->valuestring);
        if (n < 0 || (size_t)n >= sizeof(extra) - extra_used) {
            break;   /* over-long input: keep what fits, drop the rest */
        }
        extra_used += (size_t)n;
    }
    if (extra_used > 1) {
        extra[extra_used++] = '}';
        extra[extra_used] = '\0';
    }
    cJSON_Delete(root);

    /* 取证日志保留（语音请求频率低）：区分「路由没提取到」和「合成端丢」。
     * 同样是 DEBUG —— 它把用户说的话原样写进串口。 */
    SYS_LOGD(TAG, "speak req: text='%s' extra='%s'", text_copy, extra);

    const esp_err_t err = voice_service_speak_async_ex(text_copy,
                                                       (extra_used > 1 ? extra : NULL));
    if (err != ESP_OK) {
        return http_reply_esp_error(req, err, "start speak");
    }

    /* 响应体是固定 18 字节：为它建一棵 cJSON 树（3 次堆操作 + 一次打印）
     * 纯属浪费，且这棵树本来也不可能失败。 */
    return http_reply_ok(req, "{\"started\":true}");
}

esp_err_t voice_service_register_http(void)
{
    static const struct {
        const char *path;
        httpd_method_t method;
        http_route_handler_t handler;
    } routes[] = {
        { "/api/v1/voice/status", HTTP_GET, voice_status_get_handler },
        { "/api/v1/voice/config", HTTP_POST, voice_config_post_handler },
        { "/api/v1/voice/speak", HTTP_POST, voice_speak_post_handler },
    };

    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        esp_err_t err = http_router_register(routes[i].path, routes[i].method, routes[i].handler);
        if (err != ESP_OK) {
            SYS_LOGE(TAG, "register %s failed: %s", routes[i].path, esp_err_to_name(err));
            return err;
        }
    }
    return ESP_OK;
}

/* ------------------------------------------------------------------------ */
/* Init                                                                      */
/* ------------------------------------------------------------------------ */

esp_err_t voice_service_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    if (s_codec_lock == NULL) {
        s_codec_lock = xSemaphoreCreateMutex();
    }

    (void)sys_config_get_str_or(SYS_KEY_ASR_URL, s_asr_url, sizeof(s_asr_url), "");
    (void)sys_config_get_str_or(SYS_KEY_TTS_URL, s_tts_url, sizeof(s_tts_url), "");
    s_wake_mode = (voice_wake_mode_t)sys_config_get_i32_or(SYS_KEY_VOICE_WAKE, VOICE_WAKE_BUTTON);

    /* Capture buffer lives in PSRAM: 60 s of 16 kHz mono is 1.92 MB. */
    s_pcm = heap_caps_malloc(VOICE_MAX_SAMPLES * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    if (s_pcm == NULL) {
        s_pcm = malloc(VOICE_MAX_SAMPLES * sizeof(int16_t));
    }
    if (s_pcm == NULL) {
        SYS_LOGE(TAG, "capture buffer allocation failed");
        return ESP_ERR_NO_MEM;
    }

    s_initialized = true;

    /*
     * Deliberately do NOT open the codec here.
     *
     * The comment used to say "lazy" while calling ensure_audio() anyway, which
     * cost ~20 KB of internal RAM for the whole uptime - and internal RAM is the
     * scarcest resource on this board. That mattered: with the codec open, the
     * largest free internal block was 33 KB, and the Wi-Fi PHY's re-init on scan
     * (phy_track_pll_init -> esp_timer_create) then failed with ESP_ERR_NO_MEM and
     * aborted the device.
     *
     * start_record() and play() still call ensure_audio() on demand, and
     * voice_service_status() does too, so the capability flags are filled in the
     * first time anything actually asks about the audio hardware.
     */
    esp_err_t http_err = voice_service_register_http();
    if (http_err != ESP_OK) {
        SYS_LOGW(TAG, "HTTP routes unavailable: %s", esp_err_to_name(http_err));
    }

    /* Restored keyword wake: the mode was persisted by a previous session and
     * the user expects to just say the wake word. voice_wake_start() brings
     * the audio up on its own (async) - the "no codec at boot" rule above is
     * about not paying the ~20 KB *before anyone asks*, and this is the user
     * having asked, at boot, by configuration. */
    if (s_wake_mode == VOICE_WAKE_KEYWORD) {
        const esp_err_t wake_err = voice_wake_start();
        if (wake_err != ESP_OK) {
            SYS_LOGW(TAG, "keyword wake did not start: %s", esp_err_to_name(wake_err));
        }
    }

    SYS_LOGI(TAG, "ready (wake '%s', asr=%d tts=%d, audio opened on first use)",
             voice_service_wake_mode_name(s_wake_mode),
             voice_service_asr_configured(), voice_service_tts_configured());
    return ESP_OK;
}
