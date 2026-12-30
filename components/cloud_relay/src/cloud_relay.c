/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file cloud_relay.c
 * @brief Lightweight RFC 6455 WSS reverse-tunnel client over esp_tls.
 *
 * Connects outbound to todo-relay (e.g. wss://relay.example.com/tunnel) with
 * X-Device-Key authentication, forwards incoming HTTP requests to local
 * 127.0.0.1:80 (streaming request/response bodies in 4 KB binary frames),
 * and pushes L0 sys_notify events back for relay-hosted SSE fan-out.
 */

#include "cloud_relay.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_tls.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "http_router.h"
#include "sys_utils.h"

static const char *TAG = "cloud_relay";

#define RELAY_TASK_STACK   8192
#define RELAY_TASK_PRIO    3
#define RELAY_CHUNK_SZ     4096
#define RELAY_EVT_Q_LEN    16

typedef struct {
    char name[SYS_NOTIFY_NAME_MAX + 1];
    char payload[SYS_NOTIFY_PAYLOAD_MAX + 1];
} relay_evt_t;

static bool s_initialized;
static StaticSemaphore_t s_lock_buf;
static SemaphoreHandle_t s_lock;
static QueueHandle_t s_evt_q;
static TaskHandle_t s_task;

static char s_url[192];
static char s_key[128];
static volatile bool s_connected;
static volatile bool s_online;
static volatile bool s_reconnect_req;
static uint32_t s_reconnects;

/* ------------------------------------------------------------------------ */
/* Helpers: base64 + URL parser                                              */
/* ------------------------------------------------------------------------ */

static void base64_encode_16(const uint8_t in[16], char out[25])
{
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int o = 0;
    for (int i = 0; i < 15; i += 3) {
        uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8) | in[i + 2];
        out[o++] = tbl[(v >> 18) & 63];
        out[o++] = tbl[(v >> 12) & 63];
        out[o++] = tbl[(v >> 6) & 63];
        out[o++] = tbl[v & 63];
    }
    uint32_t v = (uint32_t)in[15] << 16;
    out[o++] = tbl[(v >> 18) & 63];
    out[o++] = tbl[(v >> 12) & 63];
    out[o++] = '=';
    out[o++] = '=';
    out[o] = '\0';
}

static bool parse_wss_url(const char *url, char *host, size_t host_sz,
                          int *port, char *path, size_t path_sz)
{
    if (url == NULL) return false;
    const char *p = NULL;
    int def_port = 443;
    if (strncmp(url, "wss://", 6) == 0) {
        p = url + 6;
        def_port = 443;
    } else {
        return false;
    }
    const char *slash = strchr(p, '/');
    const char *host_end = slash ? slash : (p + strlen(p));
    const char *colon = memchr(p, ':', (size_t)(host_end - p));
    size_t hlen = colon ? (size_t)(colon - p) : (size_t)(host_end - p);
    if (hlen == 0 || hlen >= host_sz) return false;
    memcpy(host, p, hlen);
    host[hlen] = '\0';
    *port = colon ? atoi(colon + 1) : def_port;
    if (*port <= 0 || *port > 65535) *port = def_port;
    if (slash) {
        strlcpy(path, slash, path_sz);
    } else {
        strlcpy(path, "/tunnel", path_sz);
    }
    return true;
}

/* ------------------------------------------------------------------------ */
/* Low-level TLS read/write & RFC 6455 framing                               */
/* ------------------------------------------------------------------------ */

static bool tls_write_all(esp_tls_t *tls, const uint8_t *buf, size_t len)
{
    size_t off = 0;
    while (off < len) {
        ssize_t n = esp_tls_conn_write(tls, buf + off, len - off);
        if (n > 0) {
            off += (size_t)n;
        } else if (n == ESP_TLS_ERR_SSL_WANT_READ || n == ESP_TLS_ERR_SSL_WANT_WRITE) {
            vTaskDelay(pdMS_TO_TICKS(10));
        } else {
            return false;
        }
    }
    return true;
}

static bool tls_read_exact(esp_tls_t *tls, uint8_t *buf, size_t len, int timeout_ms)
{
    size_t off = 0;
    int waited = 0;
    while (off < len) {
        ssize_t n = esp_tls_conn_read(tls, buf + off, len - off);
        if (n > 0) {
            off += (size_t)n;
            waited = 0;
        } else if (n == ESP_TLS_ERR_SSL_WANT_READ || n == ESP_TLS_ERR_SSL_WANT_WRITE) {
            if (waited >= timeout_ms) return false;
            vTaskDelay(pdMS_TO_TICKS(10));
            waited += 10;
        } else {
            return false;
        }
    }
    return true;
}

static bool ws_send_frame(esp_tls_t *tls, uint8_t opcode, const uint8_t *payload, size_t len)
{
    uint8_t hdr[14];
    size_t hlen = 0;
    hdr[hlen++] = (uint8_t)(0x80 | (opcode & 0x0F));
    if (len < 126) {
        hdr[hlen++] = (uint8_t)(0x80 | len);
    } else if (len < 65536) {
        hdr[hlen++] = 0x80 | 126;
        hdr[hlen++] = (uint8_t)((len >> 8) & 0xFF);
        hdr[hlen++] = (uint8_t)(len & 0xFF);
    } else {
        return false;
    }
    uint8_t mask[4];
    esp_fill_random(mask, 4);
    memcpy(hdr + hlen, mask, 4);
    hlen += 4;

    if (!tls_write_all(tls, hdr, hlen)) return false;
    if (len == 0) return true;

    uint8_t tmp[512];
    size_t off = 0;
    while (off < len) {
        size_t chunk = (len - off > sizeof(tmp)) ? sizeof(tmp) : (len - off);
        for (size_t i = 0; i < chunk; i++) {
            tmp[i] = payload[off + i] ^ mask[(off + i) & 3];
        }
        if (!tls_write_all(tls, tmp, chunk)) return false;
        off += chunk;
    }
    return true;
}

static bool ws_send_text(esp_tls_t *tls, const char *text)
{
    return ws_send_frame(tls, 0x1, (const uint8_t *)text, strlen(text));
}

static bool ws_send_bin_chunk(esp_tls_t *tls, uint32_t req_id, const uint8_t *data, size_t len)
{
    uint8_t hdr[14];
    const size_t total = 4 + len;
    size_t hlen = 0;
    hdr[hlen++] = 0x82; /* FIN + Binary */
    if (total < 126) {
        hdr[hlen++] = (uint8_t)(0x80 | total);
    } else if (total < 65536) {
        hdr[hlen++] = 0x80 | 126;
        hdr[hlen++] = (uint8_t)((total >> 8) & 0xFF);
        hdr[hlen++] = (uint8_t)(total & 0xFF);
    } else {
        return false;
    }
    uint8_t mask[4];
    esp_fill_random(mask, 4);
    memcpy(hdr + hlen, mask, 4);
    hlen += 4;
    if (!tls_write_all(tls, hdr, hlen)) return false;

    uint8_t idb[4] = {
        (uint8_t)((req_id >> 24) & 0xFF),
        (uint8_t)((req_id >> 16) & 0xFF),
        (uint8_t)((req_id >> 8) & 0xFF),
        (uint8_t)(req_id & 0xFF),
    };
    for (int i = 0; i < 4; i++) idb[i] ^= mask[i];
    if (!tls_write_all(tls, idb, 4)) return false;

    uint8_t tmp[512];
    size_t off = 0;
    while (off < len) {
        size_t chunk = (len - off > sizeof(tmp)) ? sizeof(tmp) : (len - off);
        for (size_t i = 0; i < chunk; i++) {
            tmp[i] = data[off + i] ^ mask[(4 + off + i) & 3];
        }
        if (!tls_write_all(tls, tmp, chunk)) return false;
        off += chunk;
    }
    return true;
}

static bool ws_handshake(esp_tls_t *tls, const char *host, const char *path, const char *key)
{
    uint8_t rnd[16];
    char ws_key[25];
    esp_fill_random(rnd, sizeof(rnd));
    base64_encode_16(rnd, ws_key);

    char req[512];
    int n = snprintf(req, sizeof(req),
                     "GET %s HTTP/1.1\r\n"
                     "Host: %s\r\n"
                     "Upgrade: websocket\r\n"
                     "Connection: Upgrade\r\n"
                     "Sec-WebSocket-Key: %s\r\n"
                     "Sec-WebSocket-Version: 13\r\n"
                     "X-Device-Key: %s\r\n\r\n",
                     path, host, ws_key, key);
    if (n <= 0 || (size_t)n >= sizeof(req)) return false;
    if (!tls_write_all(tls, (const uint8_t *)req, (size_t)n)) return false;

    char resp[512];
    size_t rlen = 0;
    while (rlen + 1 < sizeof(resp)) {
        uint8_t ch = 0;
        if (!tls_read_exact(tls, &ch, 1, 8000)) return false;
        resp[rlen++] = (char)ch;
        resp[rlen] = '\0';
        if (rlen >= 4 && strcmp(resp + rlen - 4, "\r\n\r\n") == 0) {
            break;
        }
    }
    return strstr(resp, " 101 ") != NULL;
}

/* ------------------------------------------------------------------------ */
/* Local loopback HTTP bridge (127.0.0.1:80)                                 */
/* ------------------------------------------------------------------------ */

static int s_local_sock = -1;
static uint32_t s_local_req_id;

static void local_close(void)
{
    if (s_local_sock >= 0) {
        close(s_local_sock);
        s_local_sock = -1;
    }
    s_local_req_id = 0;
}

static bool sock_write_all(int fd, const uint8_t *buf, size_t len)
{
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(fd, buf + off, len - off, 0);
        if (n > 0) {
            off += (size_t)n;
        } else if (errno == EAGAIN || errno == EINTR) {
            vTaskDelay(pdMS_TO_TICKS(5));
        } else {
            return false;
        }
    }
    return true;
}

/**
 * Bounds for the peer-controlled fields formatted into hdr[] below.
 *
 * method/path/content-type come straight out of the WSS peer's JSON request
 * frame (`cloud_relay.c`, the `"t":"req"` branch), i.e. they are untrusted.
 * They are checked before formatting so the header block provably fits.
 */
#define LOCAL_REQ_METHOD_MAX 16
#define LOCAL_REQ_PATH_MAX   384
#define LOCAL_REQ_CT_MAX     96

static bool local_begin_request(uint32_t id, const char *method, const char *path,
                                const char *content_type, size_t content_len)
{
    if (method == NULL || path == NULL) {
        return false;
    }

    const size_t method_len = strlen(method);
    const size_t path_len = strlen(path);
    const size_t ct_len = (content_type != NULL) ? strlen(content_type) : 0;
    if (method_len == 0 || method_len > LOCAL_REQ_METHOD_MAX ||
        path_len == 0 || path_len > LOCAL_REQ_PATH_MAX ||
        ct_len > LOCAL_REQ_CT_MAX) {
        SYS_LOGW(TAG, "reject local request: bad field lengths (m=%u p=%u ct=%u)",
                 (unsigned)method_len, (unsigned)path_len, (unsigned)ct_len);
        /* A new request supersedes any in-flight one (matching the
         * local_close() at the top of the old implementation), so a rejected
         * request cannot reuse a stale socket. */
        local_close();
        return false;
    }

    local_close();
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;

    struct timeval tv = { .tv_sec = 30, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(80);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return false;
    }

    char auth[64] = { 0 };
    (void)sys_config_get_str(SYS_KEY_AUTH_TOKEN, auth, sizeof(auth));

    /*
     * Build the header block with an explicit write cursor.
     *
     * snprintf() returns the length it *would* have written, so the old
     * `n += snprintf(hdr + n, sizeof(hdr) - (size_t)n, ...)` pattern went
     * wrong as soon as one segment was truncated: n > sizeof(hdr) made the
     * `sizeof(hdr) - n` subtraction wrap around to ~4 GB and `hdr + n` point
     * far outside the buffer. Every append now checks its own return value,
     * and the remaining space is only ever computed from a `used` cursor that
     * is known to be < sizeof(hdr).
     */
    char hdr[768];
    size_t used = 0;
    int w = snprintf(hdr, sizeof(hdr),
                     "%s %s HTTP/1.1\r\n"
                     "Host: 127.0.0.1\r\n"
                     "Connection: close\r\n",
                     method, path);
    if (w < 0 || (size_t)w >= sizeof(hdr)) {
        close(fd);
        return false;
    }
    used = (size_t)w;

    if (content_type != NULL && content_type[0] != '\0') {
        w = snprintf(hdr + used, sizeof(hdr) - used, "Content-Type: %s\r\n", content_type);
        if (w < 0 || (size_t)w >= sizeof(hdr) - used) {
            close(fd);
            return false;
        }
        used += (size_t)w;
    }
    if (content_len > 0) {
        w = snprintf(hdr + used, sizeof(hdr) - used, "Content-Length: %u\r\n",
                     (unsigned)content_len);
        if (w < 0 || (size_t)w >= sizeof(hdr) - used) {
            close(fd);
            return false;
        }
        used += (size_t)w;
    }
    if (auth[0] != '\0') {
        w = snprintf(hdr + used, sizeof(hdr) - used, "X-Auth-Token: %s\r\n", auth);
        if (w < 0 || (size_t)w >= sizeof(hdr) - used) {
            close(fd);
            return false;
        }
        used += (size_t)w;
    }
    w = snprintf(hdr + used, sizeof(hdr) - used, "\r\n");
    if (w < 0 || (size_t)w >= sizeof(hdr) - used) {
        close(fd);
        return false;
    }
    used += (size_t)w;

    if (!sock_write_all(fd, (const uint8_t *)hdr, used)) {
        close(fd);
        return false;
    }
    s_local_sock = fd;
    s_local_req_id = id;
    return true;
}

static bool local_finish_and_relay_response(esp_tls_t *tls, uint32_t id, uint8_t *io_buf)
{
    if (s_local_sock < 0 || s_local_req_id != id) {
        char err_res[96];
        snprintf(err_res, sizeof(err_res), "{\"t\":\"res\",\"id\":%lu,\"s\":502,\"ct\":\"application/json\"}",
                 (unsigned long)id);
        (void)ws_send_text(tls, err_res);
        snprintf(err_res, sizeof(err_res), "{\"t\":\"res_end\",\"id\":%lu}", (unsigned long)id);
        return ws_send_text(tls, err_res);
    }

    /* Read HTTP response headers from 127.0.0.1:80 */
    size_t hlen = 0;
    const char *body_start = NULL;
    while (hlen + 1 < RELAY_CHUNK_SZ) {
        ssize_t n = recv(s_local_sock, io_buf + hlen, RELAY_CHUNK_SZ - 1 - hlen, 0);
        if (n <= 0) break;
        hlen += (size_t)n;
        io_buf[hlen] = '\0';
        body_start = strstr((char *)io_buf, "\r\n\r\n");
        if (body_start != NULL) break;
    }

    int status = 502;
    char ct[96] = "application/json; charset=utf-8";
    char ce[32] = { 0 };
    bool chunked = false;
    int64_t content_len = -1;

    if (body_start != NULL) {
        const char *sp = strchr((char *)io_buf, ' ');
        if (sp) status = atoi(sp + 1);
        const char *p = (char *)io_buf;
        while (p < body_start) {
            const char *eol = strstr(p, "\r\n");
            if (!eol || eol > body_start) break;
            if (strncasecmp(p, "Content-Type:", 13) == 0) {
                const char *v = p + 13;
                while (v < eol && (*v == ' ' || *v == '\t')) v++;
                size_t vl = (size_t)(eol - v);
                if (vl >= sizeof(ct)) vl = sizeof(ct) - 1;
                memcpy(ct, v, vl);
                ct[vl] = '\0';
            } else if (strncasecmp(p, "Content-Encoding:", 17) == 0) {
                const char *v = p + 17;
                while (v < eol && (*v == ' ' || *v == '\t')) v++;
                size_t vl = (size_t)(eol - v);
                if (vl >= sizeof(ce)) vl = sizeof(ce) - 1;
                memcpy(ce, v, vl);
                ce[vl] = '\0';
            } else if (strncasecmp(p, "Content-Length:", 15) == 0) {
                const char *v = p + 15;
                while (v < eol && (*v == ' ' || *v == '\t')) v++;
                content_len = strtoll(v, NULL, 10);
            } else if (strncasecmp(p, "Transfer-Encoding:", 18) == 0 &&
                       strstr(p, "chunked") != NULL) {
                chunked = true;
            }
            p = eol + 2;
        }
    }

    char res_hdr[288];
    if (ce[0] != '\0') {
        snprintf(res_hdr, sizeof(res_hdr),
                 "{\"t\":\"res\",\"id\":%lu,\"s\":%d,\"ct\":\"%s\",\"ce\":\"%s\"}",
                 (unsigned long)id, status, ct, ce);
    } else {
        snprintf(res_hdr, sizeof(res_hdr),
                 "{\"t\":\"res\",\"id\":%lu,\"s\":%d,\"ct\":\"%s\"}",
                 (unsigned long)id, status, ct);
    }
    if (!ws_send_text(tls, res_hdr)) {
        local_close();
        return false;
    }

    bool ok = true;
    if (body_start != NULL) {
        const size_t prefix_off = (size_t)((body_start + 4) - (char *)io_buf);
        const size_t prefix_len = hlen - prefix_off;

        if (!chunked) {
            int64_t sent_body = 0;
            if (prefix_len > 0) {
                size_t take = prefix_len;
                if (content_len >= 0 && (int64_t)take > content_len) {
                    take = (size_t)content_len;
                }
                ok = ws_send_bin_chunk(tls, id, io_buf + prefix_off, take);
                sent_body += (int64_t)take;
            }
            while (ok && (content_len < 0 || sent_body < content_len)) {
                size_t want = RELAY_CHUNK_SZ;
                if (content_len >= 0 && (content_len - sent_body) < (int64_t)want) {
                    want = (size_t)(content_len - sent_body);
                }
                ssize_t n = recv(s_local_sock, io_buf, want, 0);
                if (n <= 0) break;
                ok = ws_send_bin_chunk(tls, id, io_buf, (size_t)n);
                sent_body += n;
            }
        } else {
            /* Decode HTTP/1.1 Transfer-Encoding: chunked cleanly. */
            uint8_t *cbuf = (uint8_t *)heap_caps_malloc_prefer(
                RELAY_CHUNK_SZ * 2, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
            if (cbuf != NULL) {
                size_t clen = 0;
                if (prefix_len > 0) {
                    memcpy(cbuf, io_buf + prefix_off, prefix_len);
                    clen = prefix_len;
                }
                bool done = false;
                while (ok && !done) {
                    /* Ensure we have a chunk-size line ending in \r\n */
                    char *crlf = NULL;
                    while ((crlf = memmem(cbuf, clen, "\r\n", 2)) == NULL) {
                        if (clen >= RELAY_CHUNK_SZ * 2) { done = true; break; }
                        ssize_t n = recv(s_local_sock, cbuf + clen, RELAY_CHUNK_SZ * 2 - clen, 0);
                        if (n <= 0) { done = true; break; }
                        clen += (size_t)n;
                    }
                    if (done || crlf == NULL) break;
                    size_t line_sz = (size_t)(crlf - (char *)cbuf);
                    char hex[16];
                    if (line_sz >= sizeof(hex)) line_sz = sizeof(hex) - 1;
                    memcpy(hex, cbuf, line_sz);
                    hex[line_sz] = '\0';
                    size_t csz = (size_t)strtoul(hex, NULL, 16);
                    size_t consume = (size_t)((crlf + 2) - (char *)cbuf);
                    memmove(cbuf, cbuf + consume, clen - consume);
                    clen -= consume;
                    if (csz == 0) {
                        done = true;
                        break;
                    }
                    /* Forward exactly csz bytes */
                    size_t left = csz;
                    while (left > 0 && ok) {
                        if (clen == 0) {
                            ssize_t n = recv(s_local_sock, cbuf, RELAY_CHUNK_SZ, 0);
                            if (n <= 0) { done = true; break; }
                            clen = (size_t)n;
                        }
                        size_t take = (clen < left) ? clen : left;
                        ok = ws_send_bin_chunk(tls, id, cbuf, take);
                        memmove(cbuf, cbuf + take, clen - take);
                        clen -= take;
                        left -= take;
                    }
                    /* Consume trailing \r\n after chunk */
                    while (clen < 2 && !done) {
                        ssize_t n = recv(s_local_sock, cbuf + clen, RELAY_CHUNK_SZ - clen, 0);
                        if (n <= 0) { done = true; break; }
                        clen += (size_t)n;
                    }
                    if (clen >= 2) {
                        memmove(cbuf, cbuf + 2, clen - 2);
                        clen -= 2;
                    }
                }
                heap_caps_free(cbuf);
            }
        }
    }

    local_close();
    if (!ok) return false;

    char res_end[64];
    snprintf(res_end, sizeof(res_end), "{\"t\":\"res_end\",\"id\":%lu}", (unsigned long)id);
    return ws_send_text(tls, res_end);
}

/* ------------------------------------------------------------------------ */
/* Main tunnel session & worker task                                         */
/* ------------------------------------------------------------------------ */

static void drain_events_to_ws(esp_tls_t *tls)
{
    if (s_evt_q == NULL) return;
    relay_evt_t evt;
    while (xQueueReceive(s_evt_q, &evt, 0) == pdTRUE) {
        cJSON *obj = cJSON_CreateObject();
        if (obj == NULL) continue;
        cJSON_AddStringToObject(obj, "t", "evt");
        cJSON_AddStringToObject(obj, "e", evt.name);
        cJSON_AddStringToObject(obj, "d", evt.payload[0] ? evt.payload : "{}");
        char *js = cJSON_PrintUnformatted(obj);
        cJSON_Delete(obj);
        if (js != NULL) {
            (void)ws_send_text(tls, js);
            cJSON_free(js);
        }
    }
}

static void run_tunnel_session(const char *url, const char *key, uint8_t *io_buf)
{
    char host[128], path[128];
    int port = 443;
    if (!parse_wss_url(url, host, sizeof(host), &port, path, sizeof(path))) {
        SYS_LOGW(TAG, "invalid relay url '%s' (must start with wss://)", url);
        vTaskDelay(pdMS_TO_TICKS(10000));
        return;
    }

    esp_tls_cfg_t cfg = {
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 10000,
        .non_block = false,
    };
    esp_tls_t *tls = esp_tls_init();
    if (tls == NULL) return;

    SYS_LOGI(TAG, "connecting to wss://%s:%d%s", host, port, path);
    if (esp_tls_conn_new_sync(host, (int)strlen(host), port, &cfg, tls) != 1) {
        SYS_LOGW(TAG, "TLS connect failed to %s:%d", host, port);
        esp_tls_conn_destroy(tls);
        return;
    }

    if (!ws_handshake(tls, host, path, key)) {
        SYS_LOGW(TAG, "WebSocket handshake failed (check X-Device-Key)");
        esp_tls_conn_destroy(tls);
        return;
    }

    s_connected = true;
    SYS_LOGI(TAG, "tunnel connected -> %s", host);

    int sockfd = -1;
    (void)esp_tls_get_conn_sockfd(tls, &sockfd);

    bool alive = true;
    while (alive && s_online && !s_reconnect_req) {
        drain_events_to_ws(tls);

        /* Poll socket with 100 ms timeout unless TLS already buffered bytes. */
        if (esp_tls_get_bytes_avail(tls) <= 0 && sockfd >= 0) {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(sockfd, &rfds);
            struct timeval tv = { .tv_sec = 0, .tv_usec = 100000 };
            int r = select(sockfd + 1, &rfds, NULL, NULL, &tv);
            if (r < 0) {
                alive = false;
                break;
            }
            if (r == 0) {
                continue;
            }
        }

        uint8_t fh[2];
        if (!tls_read_exact(tls, fh, 2, 5000)) {
            alive = false;
            break;
        }
        const uint8_t opcode = fh[0] & 0x0F;
        const bool masked = (fh[1] & 0x80) != 0;
        uint64_t plen = fh[1] & 0x7F;
        if (plen == 126) {
            uint8_t ext[2];
            if (!tls_read_exact(tls, ext, 2, 5000)) { alive = false; break; }
            plen = ((uint64_t)ext[0] << 8) | ext[1];
        } else if (plen == 127) {
            uint8_t ext[8];
            if (!tls_read_exact(tls, ext, 8, 5000)) { alive = false; break; }
            plen = 0;
            for (int i = 0; i < 8; i++) plen = (plen << 8) | ext[i];
        }
        uint8_t mask[4] = { 0 };
        if (masked && !tls_read_exact(tls, mask, 4, 5000)) {
            alive = false;
            break;
        }
        if (plen > RELAY_CHUNK_SZ + 256) {
            SYS_LOGW(TAG, "oversized ws frame (%llu B)", (unsigned long long)plen);
            alive = false;
            break;
        }
        if (plen > 0 && !tls_read_exact(tls, io_buf, (size_t)plen, 10000)) {
            alive = false;
            break;
        }
        if (masked) {
            for (size_t i = 0; i < (size_t)plen; i++) io_buf[i] ^= mask[i & 3];
        }

        if (opcode == 0x8) { /* Close */
            alive = false;
            break;
        } else if (opcode == 0x9) { /* Ping -> Pong */
            if (!ws_send_frame(tls, 0xA, io_buf, (size_t)plen)) { alive = false; break; }
        } else if (opcode == 0xA) { /* Pong */
            continue;
        } else if (opcode == 0x2) { /* Binary chunk: [id:4][data...] */
            if (plen >= 4) {
                uint32_t id = ((uint32_t)io_buf[0] << 24) | ((uint32_t)io_buf[1] << 16) |
                              ((uint32_t)io_buf[2] << 8) | io_buf[3];
                if (s_local_sock >= 0 && s_local_req_id == id && plen > 4) {
                    if (!sock_write_all(s_local_sock, io_buf + 4, (size_t)(plen - 4))) {
                        local_close();
                    }
                }
            }
        } else if (opcode == 0x1) { /* Text JSON control frame */
            io_buf[plen] = '\0';
            cJSON *msg = sys_json_parse((char *)io_buf, 8);
            if (msg == NULL) continue;
            const cJSON *t = cJSON_GetObjectItemCaseSensitive(msg, "t");
            if (cJSON_IsString(t)) {
                if (strcmp(t->valuestring, "req") == 0) {
                    const cJSON *j_id = cJSON_GetObjectItemCaseSensitive(msg, "id");
                    const cJSON *j_m = cJSON_GetObjectItemCaseSensitive(msg, "m");
                    const cJSON *j_p = cJSON_GetObjectItemCaseSensitive(msg, "p");
                    const cJSON *j_ct = cJSON_GetObjectItemCaseSensitive(msg, "ct");
                    const cJSON *j_cl = cJSON_GetObjectItemCaseSensitive(msg, "cl");
                    if (cJSON_IsNumber(j_id) && cJSON_IsString(j_m) && cJSON_IsString(j_p)) {
                        (void)local_begin_request(
                            (uint32_t)j_id->valuedouble, j_m->valuestring, j_p->valuestring,
                            cJSON_IsString(j_ct) ? j_ct->valuestring : "",
                            cJSON_IsNumber(j_cl) ? (size_t)j_cl->valuedouble : 0);
                    }
                } else if (strcmp(t->valuestring, "req_end") == 0) {
                    const cJSON *j_id = cJSON_GetObjectItemCaseSensitive(msg, "id");
                    if (cJSON_IsNumber(j_id)) {
                        if (!local_finish_and_relay_response(tls, (uint32_t)j_id->valuedouble, io_buf)) {
                            alive = false;
                        }
                    }
                }
            }
            cJSON_Delete(msg);
        }
    }

    local_close();
    s_connected = false;
    esp_tls_conn_destroy(tls);
    SYS_LOGI(TAG, "tunnel disconnected");
}

static void relay_task(void *arg)
{
    (void)arg;
    uint8_t *io_buf = (uint8_t *)heap_caps_malloc_prefer(
        RELAY_CHUNK_SZ + 512, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (io_buf == NULL) {
        SYS_LOGE(TAG, "no PSRAM for relay buffer");
        s_task = NULL;
        vTaskDelete(NULL);
        return;
    }

    uint32_t backoff_ms = 2000;
    for (;;) {
        char url[192], key[128];
        xSemaphoreTake(s_lock, portMAX_DELAY);
        strlcpy(url, s_url, sizeof(url));
        strlcpy(key, s_key, sizeof(key));
        xSemaphoreGive(s_lock);

        s_reconnect_req = false;
        if (url[0] == '\0' || key[0] == '\0') {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            if (s_url[0] == '\0' || s_key[0] == '\0') {
                s_task = NULL;
                xSemaphoreGive(s_lock);
                heap_caps_free(io_buf);
                SYS_LOGI(TAG, "relay task stopped (unconfigured)");
                vTaskDelete(NULL);
                return;
            }
            xSemaphoreGive(s_lock);
            continue;
        }
        if (!s_online) {
            vTaskDelay(pdMS_TO_TICKS(500));
            backoff_ms = 2000;
            continue;
        }

        const int64_t t0 = sys_time_ms();
        run_tunnel_session(url, key, io_buf);
        s_reconnects++;

        if (sys_time_ms() - t0 > 15000) {
            backoff_ms = 2000;
        } else {
            backoff_ms = (backoff_ms < 15000) ? (backoff_ms * 2) : 15000;
        }
        /* Sleep in short slices so a WiFi reconnect wakes the tunnel right away
         * instead of waiting out the full backoff window. */
        uint32_t waited = 0;
        while (!s_reconnect_req && waited < backoff_ms) {
            const uint32_t step = (backoff_ms - waited > 250) ? 250 : (backoff_ms - waited);
            vTaskDelay(pdMS_TO_TICKS(step));
            waited += step;
        }
    }
}

/* ------------------------------------------------------------------------ */
/* Event hooks & HTTP API                                                    */
/* ------------------------------------------------------------------------ */

static void on_connectivity(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base; (void)id;
    const bool *online = (const bool *)data;
    const bool now = (online != NULL && *online);
    const bool came_up = (now && !s_online);
    s_online = now;
    if (came_up) {
        /* Wake relay_task out of any backoff sleep as soon as WiFi regains IP. */
        s_reconnect_req = true;
    }
}

static void on_sys_notify(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base; (void)id;
    if (!s_connected || s_evt_q == NULL || data == NULL) return;
    const sys_notify_t *note = (const sys_notify_t *)data;
    relay_evt_t evt;
    strlcpy(evt.name, note->name, sizeof(evt.name));
    strlcpy(evt.payload, note->payload, sizeof(evt.payload));
    (void)xQueueSend(s_evt_q, &evt, 0);
}

static esp_err_t relay_status_handler(httpd_req_t *req)
{
    char url[192];
    bool configured = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(url, s_url, sizeof(url));
    configured = (s_url[0] != '\0' && s_key[0] != '\0');
    xSemaphoreGive(s_lock);

    cJSON *obj = cJSON_CreateObject();
    cJSON_AddBoolToObject(obj, "configured", configured);
    cJSON_AddBoolToObject(obj, "connected", s_connected);
    cJSON_AddStringToObject(obj, "url", url);
    cJSON_AddNumberToObject(obj, "reconnects", (double)s_reconnects);
    char *js = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    esp_err_t err = http_reply_ok(req, js);
    cJSON_free(js);
    return err;
}

static esp_err_t relay_config_handler(httpd_req_t *req)
{
    char *body = NULL;
    if (http_read_body(req, &body, NULL) != ESP_OK) {
        return http_reply_bad_request(req, "missing body");
    }
    cJSON *root = sys_json_parse(body, 8);
    free(body);
    if (root == NULL) {
        return http_reply_bad_request(req, "invalid json");
    }

    const cJSON *j_url = cJSON_GetObjectItemCaseSensitive(root, "url");
    const cJSON *j_key = cJSON_GetObjectItemCaseSensitive(root, "device_key");
    const char *new_url = cJSON_IsString(j_url) ? j_url->valuestring : NULL;
    const char *new_key = cJSON_IsString(j_key) ? j_key->valuestring : NULL;

    s_online = true; /* Request arrived over HTTP, so network is definitely up. */
    esp_err_t err = cloud_relay_set_config(new_url, new_key);
    cJSON_Delete(root);
    if (err != ESP_OK) {
        return http_reply_bad_request(req, "invalid relay config");
    }
    return relay_status_handler(req);
}

/* ------------------------------------------------------------------------ */
/* Public API                                                                */
/* ------------------------------------------------------------------------ */

bool cloud_relay_is_configured(void)
{
    if (!s_initialized) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = (s_url[0] != '\0' && s_key[0] != '\0');
    xSemaphoreGive(s_lock);
    return ok;
}

bool cloud_relay_is_connected(void)
{
    return s_connected;
}

esp_err_t cloud_relay_set_config(const char *url, const char *device_key)
{
    if (!s_initialized) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (url != NULL) {
        strlcpy(s_url, url, sizeof(s_url));
        (void)sys_config_set_str(SYS_KEY_RELAY_URL, s_url);
    }
    if (device_key != NULL) {
        strlcpy(s_key, device_key, sizeof(s_key));
        (void)sys_config_set_str(SYS_KEY_RELAY_KEY, s_key);
    }
    const bool start = (s_url[0] != '\0' && s_key[0] != '\0');
    s_reconnect_req = true;
    if (start && s_task == NULL) {
        (void)xTaskCreate(relay_task, "th_relay", RELAY_TASK_STACK, NULL,
                          RELAY_TASK_PRIO, &s_task);
    }
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

esp_err_t cloud_relay_init(void)
{
    if (s_initialized) return ESP_OK;
    s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    s_evt_q = xQueueCreate(RELAY_EVT_Q_LEN, sizeof(relay_evt_t));

    (void)sys_config_get_str(SYS_KEY_RELAY_URL, s_url, sizeof(s_url));
    (void)sys_config_get_str(SYS_KEY_RELAY_KEY, s_key, sizeof(s_key));

    (void)sys_event_subscribe(SYS_EVENT, SYS_EVENT_CONNECTIVITY, on_connectivity, NULL, NULL);
    (void)sys_notify_subscribe(on_sys_notify, NULL, NULL);

    /* Sync initial connectivity in case WiFi already obtained an IP before init. */
    sys_status_t st;
    if (sys_status_get(&st) == ESP_OK && st.online) {
        s_online = true;
    }

    (void)http_router_register("/api/v1/relay/status", HTTP_GET, relay_status_handler);
    (void)http_router_register("/api/v1/relay/config", HTTP_POST, relay_config_handler);

    s_initialized = true;
    if (s_url[0] != '\0' && s_key[0] != '\0') {
        (void)xTaskCreate(relay_task, "th_relay", RELAY_TASK_STACK, NULL,
                          RELAY_TASK_PRIO, &s_task);
        SYS_LOGI(TAG, "ready (configured -> %s)", s_url);
    } else {
        SYS_LOGI(TAG, "ready (unconfigured; POST /api/v1/relay/config to enable)");
    }
    return ESP_OK;
}
