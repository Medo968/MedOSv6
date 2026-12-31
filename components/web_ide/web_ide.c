/**
 * MedOS v6 — Web IDE (Low-RAM, Streaming, Worker-Task Execution)
 * ===============================================================
 * - Reuses Ring 0 Wi-Fi (no duplicate esp_event_loop/wifi_init crash!)
 * - Serves gzipped HTML & compiler JS from flash (Content-Encoding: gzip)
 * - Streams OTA firmware in 4 KB chunks (no malloc(content_len))
 * - Streams file GET/POST in small chunks (no 128 KB double-buffering)
 * - Chunked /api/terminal/poll & /api/files (no 12 KB stack overflow)
 * - Raw binary POST /api/exec (zero base64 overhead, no 4 KB limit)
 * - Dedicated 4 KB worker task for script execution so /api/stop works
 */

#include "web_ide.h"
#include "mcp_server.h"
#include "web_ide_html.h"
#include "web_desktop_html.h"
#include "web_ide_compiler.h"
#include "kernel.h"
#include "robotics_core.h"
#include "native_loader.h"
#include "terminal.h"
#include "medo_interpreter.h"
#include "esp_log.h"
#include "esp_http_server.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "mbedtls/base64.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif

static const char *TAG = "MedOS/WebIDE";
static httpd_handle_t s_server = NULL;

#ifndef MEDOS_API_KEY
#define MEDOS_API_KEY "medos2024"
#endif
#define API_KEY MEDOS_API_KEY

/* ─── Script worker task (keeps HTTP server responsive & allows /api/stop) ─── */
typedef struct {
    uint8_t        *buf;
    size_t          len;
    ring2_runtime_t rt;
    bool            compiled;
    bool            native;
} script_job_t;

static TaskHandle_t s_script_task = NULL;

static void script_worker_task(void *pv) {
    script_job_t *job = (script_job_t *)pv;
    char out[256];
    out[0] = '\0';

    if (medos_kernel_state()->active_runtime != job->rt) {
        medos_ring2_switch(job->rt);
    }

    esp_err_t err;
    if (job->native) {
        int32_t ret = 0;
        err = medos_native_exec_blob(job->buf, job->len, &ret);
        if (err == ESP_OK) {
            snprintf(out, sizeof(out), "[native] exit=%ld", (long)ret);
        } else {
            snprintf(out, sizeof(out), "[native] error=%s", esp_err_to_name(err));
        }
    } else if (job->compiled && job->rt == RING2_RUNTIME_MEDO) {
        err = medo_interpreter_exec_compiled(job->buf, job->len, out, sizeof(out));
    } else {
        err = medos_ring2_exec((const char *)job->buf, out, sizeof(out));
    }

    if (out[0]) {
        medos_terminal_append(out);
        if (out[strlen(out) - 1] != '\n') medos_terminal_append("\n");
    } else if (err != ESP_OK) {
        medos_terminal_append("[error] execution failed\n");
    }

    medos_free(job->buf);
    medos_free(job);
    s_script_task = NULL;
    vTaskDelete(NULL);
}

static bool check_auth(httpd_req_t *req) {
    char key[32] = {0};
    httpd_req_get_hdr_value_str(req, "X-API-Key", key, sizeof(key));
    return strcmp(key, API_KEY) == 0;
}

static void send_json(httpd_req_t *req, const char *json) {
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_sendstr(req, json);
}

static void send_ok(httpd_req_t *req) { send_json(req, "{\"ok\":true}"); }

static void send_err(httpd_req_t *req, const char *msg) {
    char buf[160];
    snprintf(buf, sizeof(buf), "{\"ok\":false,\"error\":\"%s\"}", msg);
    send_json(req, buf);
}

static void send_json_escaped_chunk(httpd_req_t *req, const char *src, size_t len) {
    char out[256];
    size_t pos = 0;
    for (size_t i = 0; i < len; i++) {
        char c = src[i];
        const char *esc = NULL;
        switch (c) {
            case '"':  esc = "\\\""; break;
            case '\\': esc = "\\\\"; break;
            case '\n': esc = "\\n";  break;
            case '\r': esc = "\\r";  break;
            case '\t': esc = "\\t";  break;
            default: break;
        }
        size_t need = esc ? 2 : 1;
        if (pos + need >= sizeof(out)) {
            httpd_resp_send_chunk(req, out, pos);
            pos = 0;
        }
        if (esc) { out[pos++] = esc[0]; out[pos++] = esc[1]; }
        else { out[pos++] = c; }
    }
    if (pos > 0) httpd_resp_send_chunk(req, out, pos);
}

static esp_err_t read_body(httpd_req_t *req, char *buf, size_t buf_len) {
    int remaining = req->content_len;
    int received = 0;
    while (remaining > 0) {
        int want = MIN(remaining, (int)(buf_len - (size_t)received - 1));
        if (want <= 0) return ESP_ERR_NO_MEM;
        int r = httpd_req_recv(req, buf + received, (size_t)want);
        if (r <= 0) return ESP_FAIL;
        remaining -= r;
        received += r;
    }
    buf[received] = '\0';
    return ESP_OK;
}

static bool json_get_str(const char *json, const char *key, char *out, size_t out_len) {
    char search[48];
    snprintf(search, sizeof(search), "\"%s\"", key);
    const char *k = strstr(json, search);
    if (!k) return false;
    k += strlen(search);
    while (*k == ' ' || *k == ':' || *k == '\t') k++;
    if (*k != '"') return false;
    k++;
    size_t i = 0;
    while (*k && *k != '"' && i < out_len - 1) {
        if (*k == '\\' && *(k + 1)) {
            k++;
            switch (*k) {
                case 'n': out[i++] = '\n'; break;
                case 't': out[i++] = '\t'; break;
                case 'r': out[i++] = '\r'; break;
                default:  out[i++] = *k;   break;
            }
        } else {
            out[i++] = *k;
        }
        k++;
    }
    out[i] = '\0';
    return true;
}

/* ═══ HTTP HANDLERS ═══ */

static esp_err_t handler_root(httpd_req_t *req) {
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_send(req, (const char *)MEDOS_IDE_HTML_GZ, MEDOS_IDE_HTML_GZ_LEN);
    return ESP_OK;
}

static esp_err_t handler_desktop(httpd_req_t *req) {
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_send(req, (const char *)WEB_DESKTOP_HTML_GZ, WEB_DESKTOP_HTML_GZ_LEN);
    return ESP_OK;
}

static esp_err_t handler_compiler_js(httpd_req_t *req) {
    httpd_resp_set_type(req, "application/javascript");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_send(req, (const char *)MEDO_COMPILE_JS_GZ, MEDO_COMPILE_JS_GZ_LEN);
    return ESP_OK;
}

static esp_err_t handler_files_get(httpd_req_t *req) {
    if (!check_auth(req)) { httpd_resp_set_status(req, "401 Unauthorized"); httpd_resp_send(req, NULL, 0); return ESP_OK; }
    char list_buf[512];
    if (medos_fs_list_json(list_buf, sizeof(list_buf)) != ESP_OK) {
        send_err(req, "fs error");
        return ESP_OK;
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_send_chunk(req, "{\"ok\":true,\"files\":", 19);
    httpd_resp_send_chunk(req, list_buf, strlen(list_buf));
    httpd_resp_send_chunk(req, "}", 1);
    httpd_resp_send_chunk(req, NULL, 0);
    return ESP_OK;
}

/* Streaming GET /api/file?path=... (zero large heap allocs) */
static esp_err_t handler_file_get(httpd_req_t *req) {
    if (!check_auth(req)) { httpd_resp_set_status(req, "401 Unauthorized"); httpd_resp_send(req, NULL, 0); return ESP_OK; }
    char qs[192] = {0};
    httpd_req_get_url_query_str(req, qs, sizeof(qs));
    char path_val[MEDOS_MAX_PATH] = {0};
    if (httpd_query_key_value(qs, "path", path_val, sizeof(path_val)) != ESP_OK) {
        send_err(req, "missing path");
        return ESP_OK;
    }
    FILE *f = fopen(path_val, "rb");
    if (!f) { send_err(req, "not found"); return ESP_OK; }

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_send_chunk(req, "{\"ok\":true,\"content\":\"", 22);

    char chunk[256];
    size_t n;
    while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0) {
        send_json_escaped_chunk(req, chunk, n);
    }
    fclose(f);

    httpd_resp_send_chunk(req, "\"}", 2);
    httpd_resp_send_chunk(req, NULL, 0);
    return ESP_OK;
}

/* Streaming POST /api/file?path=... (raw body) OR compact JSON fallback */
static esp_err_t handler_file_post(httpd_req_t *req) {
    if (!check_auth(req)) { httpd_resp_set_status(req, "401 Unauthorized"); httpd_resp_send(req, NULL, 0); return ESP_OK; }

    char ctype[64] = {0};
    httpd_req_get_hdr_value_str(req, "Content-Type", ctype, sizeof(ctype));
    char qs[192] = {0};
    httpd_req_get_url_query_str(req, qs, sizeof(qs));
    char path_val[MEDOS_MAX_PATH] = {0};
    bool has_qs_path = (httpd_query_key_value(qs, "path", path_val, sizeof(path_val)) == ESP_OK);

    if (has_qs_path && strstr(ctype, "application/json") == NULL) {
        /* Raw streaming upload straight to SPIFFS (1 KB buffer max!) */
        if (req->content_len > MEDOS_MAX_FILE_SIZE) { send_err(req, "file too large"); return ESP_OK; }
        FILE *f = fopen(path_val, "wb");
        if (!f) { send_err(req, "write failed"); return ESP_OK; }
        char buf[1024];
        int remaining = req->content_len;
        while (remaining > 0) {
            int r = httpd_req_recv(req, buf, MIN(remaining, (int)sizeof(buf)));
            if (r <= 0) { fclose(f); send_err(req, "recv error"); return ESP_OK; }
            fwrite(buf, 1, (size_t)r, f);
            remaining -= r;
        }
        fclose(f);
        send_ok(req);
        return ESP_OK;
    }

    /* JSON fallback (single allocation, capped to MEDOS_MAX_FILE_SIZE) */
    if (req->content_len <= 0 || req->content_len > MEDOS_MAX_FILE_SIZE + 256) {
        send_err(req, "body size invalid");
        return ESP_OK;
    }
    char *body = (char *)medos_malloc((size_t)req->content_len + 1, "web_fwrite");
    if (!body) { send_err(req, "oom"); return ESP_OK; }
    if (read_body(req, body, (size_t)req->content_len + 1) != ESP_OK) {
        medos_free(body); send_err(req, "body error"); return ESP_OK;
    }
    if (!json_get_str(body, "path", path_val, sizeof(path_val))) {
        medos_free(body); send_err(req, "missing path"); return ESP_OK;
    }
    char *content = (char *)medos_malloc((size_t)req->content_len + 1, "web_fwrite_c");
    if (!content) { medos_free(body); send_err(req, "oom"); return ESP_OK; }
    content[0] = '\0';
    json_get_str(body, "content", content, (size_t)req->content_len + 1);
    medos_free(body);

    esp_err_t err = medos_fs_write(path_val, content, strlen(content));
    medos_free(content);
    if (err != ESP_OK) { send_err(req, "write failed"); return ESP_OK; }
    send_ok(req);
    return ESP_OK;
}

static esp_err_t handler_file_delete(httpd_req_t *req) {
    if (!check_auth(req)) { httpd_resp_set_status(req, "401 Unauthorized"); httpd_resp_send(req, NULL, 0); return ESP_OK; }
    char qs[192] = {0};
    httpd_req_get_url_query_str(req, qs, sizeof(qs));
    char path[MEDOS_MAX_PATH] = {0};
    httpd_query_key_value(qs, "path", path, sizeof(path));
    medos_fs_delete(path);
    send_ok(req);
    return ESP_OK;
}

/* POST /api/exec — accepts raw binary AST (application/octet-stream) OR JSON */
static esp_err_t handler_exec(httpd_req_t *req) {
    if (!check_auth(req)) { httpd_resp_set_status(req, "401 Unauthorized"); httpd_resp_send(req, NULL, 0); return ESP_OK; }
    if (s_script_task != NULL) { send_err(req, "script already running"); return ESP_OK; }
    if (req->content_len <= 0 || req->content_len > MEDOS_MAX_FILE_SIZE) {
        send_err(req, "invalid payload size");
        return ESP_OK;
    }

    char ctype[64] = {0};
    httpd_req_get_hdr_value_str(req, "Content-Type", ctype, sizeof(ctype));

    script_job_t *job = (script_job_t *)medos_malloc(sizeof(script_job_t), "exec_job");
    if (!job) { send_err(req, "oom"); return ESP_OK; }
    memset(job, 0, sizeof(*job));

    if (strstr(ctype, "application/octet-stream") != NULL) {
        /* Zero-overhead raw binary compiled AST */
        job->buf = (uint8_t *)medos_malloc((size_t)req->content_len, "exec_bin");
        if (!job->buf) { medos_free(job); send_err(req, "oom"); return ESP_OK; }
        int rem = req->content_len, off = 0;
        while (rem > 0) {
            int r = httpd_req_recv(req, (char *)(job->buf + off), (size_t)rem);
            if (r <= 0) { medos_free(job->buf); medos_free(job); send_err(req, "recv error"); return ESP_OK; }
            rem -= r; off += r;
        }
        job->len = (size_t)off;
        job->rt = RING2_RUNTIME_MEDO;
        job->compiled = true;
    } else {
        /* JSON path (supports Medo Max source & legacy base64 compiled .medo) */
        char *body = (char *)medos_malloc((size_t)req->content_len + 1, "exec_body");
        if (!body) { medos_free(job); send_err(req, "oom"); return ESP_OK; }
        if (read_body(req, body, (size_t)req->content_len + 1) != ESP_OK) {
            medos_free(body); medos_free(job); send_err(req, "body error"); return ESP_OK;
        }
        char rt_str[24] = {0};
        json_get_str(body, "runtime", rt_str, sizeof(rt_str));
        bool compiled = (strstr(body, "\"compiled\":true") != NULL);
        char *code = (char *)medos_malloc((size_t)req->content_len + 1, "exec_code");
        if (!code) { medos_free(body); medos_free(job); send_err(req, "oom"); return ESP_OK; }
        code[0] = '\0';
        json_get_str(body, "code", code, (size_t)req->content_len + 1);
        medos_free(body);

        if (compiled) {
            size_t b64_len = strlen(code);
            size_t dec_cap = (b64_len * 3) / 4 + 4;
            uint8_t *blob = (uint8_t *)medos_malloc(dec_cap, "exec_b64");
            if (!blob) { medos_free(code); medos_free(job); send_err(req, "oom"); return ESP_OK; }
            size_t dec_len = 0;
            int ret = mbedtls_base64_decode(blob, dec_cap, &dec_len, (const unsigned char *)code, b64_len);
            medos_free(code);
            if (ret != 0) { medos_free(blob); medos_free(job); send_err(req, "base64 decode failed"); return ESP_OK; }
            job->buf = blob;
            job->len = dec_len;
            job->rt = RING2_RUNTIME_MEDO;
            job->compiled = true;
        } else {
            job->buf = (uint8_t *)code;
            job->len = strlen(code);
            job->rt = (strcmp(rt_str, "medomax") == 0) ? RING2_RUNTIME_MEDO_MAX : RING2_RUNTIME_MEDO;
            job->compiled = false;
        }
    }

    medos_ring2_clear_stop();
    BaseType_t ok = xTaskCreate(script_worker_task, "medos_run", 4096, job, 5, &s_script_task);
    if (ok != pdPASS) {
        s_script_task = NULL;
        medos_free(job->buf);
        medos_free(job);
        send_err(req, "task create failed");
        return ESP_OK;
    }
    send_json(req, "{\"ok\":true,\"output\":\"started\"}");
    return ESP_OK;
}

/* POST /api/exec_native — streams raw MNA1 binary and executes in IRAM worker task */
static esp_err_t handler_exec_native(httpd_req_t *req) {
    if (!check_auth(req)) { httpd_resp_set_status(req, "401 Unauthorized"); httpd_resp_send(req, NULL, 0); return ESP_OK; }
    if (s_script_task != NULL) { send_err(req, "script already running"); return ESP_OK; }
    size_t max_blob = sizeof(medos_native_hdr_t) + MEDOS_NATIVE_MAX_SIZE;
    if (req->content_len < (int)sizeof(medos_native_hdr_t) || (size_t)req->content_len > max_blob) {
        send_err(req, "invalid native blob size");
        return ESP_OK;
    }

    script_job_t *job = (script_job_t *)medos_malloc(sizeof(script_job_t), "native_job");
    if (!job) { send_err(req, "oom"); return ESP_OK; }
    memset(job, 0, sizeof(*job));

    job->buf = (uint8_t *)medos_malloc((size_t)req->content_len, "native_bin");
    if (!job->buf) { medos_free(job); send_err(req, "oom"); return ESP_OK; }
    int rem = req->content_len, off = 0;
    while (rem > 0) {
        int r = httpd_req_recv(req, (char *)(job->buf + off), (size_t)rem);
        if (r <= 0) { medos_free(job->buf); medos_free(job); send_err(req, "recv error"); return ESP_OK; }
        rem -= r; off += r;
    }
    job->len = (size_t)off;
    job->native = true;

    medos_ring2_clear_stop();
    BaseType_t ok = xTaskCreate(script_worker_task, "medos_nat", 4096, job, 5, &s_script_task);
    if (ok != pdPASS) {
        s_script_task = NULL;
        medos_free(job->buf);
        medos_free(job);
        send_err(req, "task create failed");
        return ESP_OK;
    }
    send_json(req, "{\"ok\":true,\"output\":\"native_started\"}");
    return ESP_OK;
}

static esp_err_t handler_stop(httpd_req_t *req) {
    if (!check_auth(req)) { httpd_resp_set_status(req, "401 Unauthorized"); httpd_resp_send(req, NULL, 0); return ESP_OK; }
    medos_ring2_request_stop();
    send_ok(req);
    return ESP_OK;
}

static esp_err_t handler_terminal(httpd_req_t *req) {
    if (!check_auth(req)) { httpd_resp_set_status(req, "401 Unauthorized"); httpd_resp_send(req, NULL, 0); return ESP_OK; }
    char body[192] = {0};
    if (read_body(req, body, sizeof(body)) != ESP_OK) { send_err(req, "body error"); return ESP_OK; }
    char cmd[128] = {0};
    json_get_str(body, "cmd", cmd, sizeof(cmd));
    terminal_process_cmd(cmd);
    send_ok(req);
    return ESP_OK;
}

/* Chunked terminal poll — uses only 256 B on the stack (fixes 12 KB stack overflow!) */
static esp_err_t handler_terminal_poll(httpd_req_t *req) {
    if (!check_auth(req)) { httpd_resp_set_status(req, "401 Unauthorized"); httpd_resp_send(req, NULL, 0); return ESP_OK; }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_send_chunk(req, "{\"output\":\"", 11);

    char chunk[256];
    size_t n;
    while ((n = medos_terminal_drain(chunk, sizeof(chunk))) > 0) {
        send_json_escaped_chunk(req, chunk, n);
    }

    httpd_resp_send_chunk(req, "\"}", 2);
    httpd_resp_send_chunk(req, NULL, 0);
    return ESP_OK;
}

static esp_err_t handler_sysinfo(httpd_req_t *req) {
    if (!check_auth(req)) { httpd_resp_set_status(req, "401 Unauthorized"); httpd_resp_send(req, NULL, 0); return ESP_OK; }
    const medos_kernel_t *s = medos_kernel_state();
    char resp[256];
    snprintf(resp, sizeof(resp),
        "{\"ok\":true,\"version\":\"%s\",\"boot_count\":%lu,\"uptime_ms\":%lu,"
        "\"runtime\":\"%s\",\"running\":%s,\"heap_used\":%lu,\"heap_free\":%lu}",
        MEDOS_VERSION_STR, (unsigned long)s->boot_count, (unsigned long)s->uptime_ms,
        medos_ring2_name(s->active_runtime), s_script_task ? "true" : "false",
        (unsigned long)s->heap_used, (unsigned long)medos_mem_free());
    send_json(req, resp);
    return ESP_OK;
}

/* ─── Chunked 4 KB Streaming OTA UPDATE (zero large heap alloc!) ─── */
static esp_err_t handler_update(httpd_req_t *req) {
    if (!check_auth(req)) { httpd_resp_set_status(req, "401 Unauthorized"); httpd_resp_send(req, NULL, 0); return ESP_OK; }

    const esp_partition_t *partition = esp_ota_get_next_update_partition(NULL);
    if (!partition) { send_err(req, "no OTA partition"); return ESP_OK; }
    if (req->content_len <= 0 || (size_t)req->content_len > partition->size) {
        send_err(req, "firmware size invalid");
        return ESP_OK;
    }

    uint8_t *chunk = (uint8_t *)medos_malloc(4096, "ota_chunk");
    if (!chunk) { send_err(req, "oom"); return ESP_OK; }

    /* Put motors in safe state before OTA flash erase/write stalls both cores */
    robotics_estop(ROBOT_FLAG_OTA_STOP);

    esp_ota_handle_t handle;
    esp_err_t err = esp_ota_begin(partition, OTA_SIZE_UNKNOWN, &handle);
    if (err != ESP_OK) { medos_free(chunk); send_err(req, "OTA begin failed"); return ESP_OK; }

    int remaining = req->content_len;
    while (remaining > 0) {
        int r = httpd_req_recv(req, (char *)chunk, MIN(remaining, 4096));
        if (r <= 0) {
            esp_ota_abort(handle);
            medos_free(chunk);
            send_err(req, "receive error");
            return ESP_OK;
        }
        err = esp_ota_write(handle, chunk, (size_t)r);
        if (err != ESP_OK) {
            esp_ota_abort(handle);
            medos_free(chunk);
            send_err(req, "OTA write failed");
            return ESP_OK;
        }
        remaining -= r;
    }
    medos_free(chunk);

    err = esp_ota_end(handle);
    if (err != ESP_OK) { send_err(req, "OTA end failed"); return ESP_OK; }

    err = esp_ota_set_boot_partition(partition);
    if (err != ESP_OK) { send_err(req, "set boot failed"); return ESP_OK; }

    send_ok(req);
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
    return ESP_OK;
}

/* ═══ ROUTING TABLE ═══ */
static const httpd_uri_t routes[] = {
    { .uri = "/",                  .method = HTTP_GET,    .handler = handler_root          },
    { .uri = "/desktop",           .method = HTTP_GET,    .handler = handler_desktop       },
    { .uri = "/medo_compile.js",   .method = HTTP_GET,    .handler = handler_compiler_js   },
    { .uri = "/api/files",         .method = HTTP_GET,    .handler = handler_files_get     },
    { .uri = "/api/file",          .method = HTTP_GET,    .handler = handler_file_get      },
    { .uri = "/api/file",          .method = HTTP_POST,   .handler = handler_file_post     },
    { .uri = "/api/file",          .method = HTTP_DELETE, .handler = handler_file_delete   },
    { .uri = "/api/exec",          .method = HTTP_POST,   .handler = handler_exec          },
    { .uri = "/api/exec_native",   .method = HTTP_POST,   .handler = handler_exec_native   },
    { .uri = "/api/stop",          .method = HTTP_POST,   .handler = handler_stop          },
    { .uri = "/api/terminal",      .method = HTTP_POST,   .handler = handler_terminal      },
    { .uri = "/api/terminal/poll", .method = HTTP_GET,    .handler = handler_terminal_poll },
    { .uri = "/api/sysinfo",       .method = HTTP_GET,    .handler = handler_sysinfo       },
    { .uri = "/api/update",        .method = HTTP_POST,   .handler = handler_update        },
    { .uri = "/api/mcp/tools",     .method = HTTP_GET,    .handler = mcp_handler_tools_get },
    { .uri = "/mcp",               .method = HTTP_POST,   .handler = mcp_handler_rpc_post  },
};

/* ═══ PUBLIC API (reuses Ring 0 Wi-Fi) ═══ */
esp_err_t web_ide_start(void) {
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = 20;
    config.stack_size = 6144;
    config.max_open_sockets = 4;

    esp_err_t err = httpd_start(&s_server, &config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "HTTP server start failed: %s", esp_err_to_name(err));
        return err;
    }

    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        httpd_register_uri_handler(s_server, &routes[i]);
    }

    ESP_LOGI(TAG, "Web IDE ready at http://192.168.4.1 (API key: %s)", API_KEY);
    return ESP_OK;
}

esp_err_t web_ide_stop(void) {
    if (s_server) {
        httpd_stop(s_server);
        s_server = NULL;
    }
    return ESP_OK;
}

void web_ide_terminal_output(const char *text) {
    medos_terminal_append(text);
}

void web_ide_terminal_clear(void) {
    medos_terminal_clear();
}

void web_ide_open_editor(const char *path, const char *content) {
    (void)path;
    (void)content;
}
