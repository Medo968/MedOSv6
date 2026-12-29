/**
 * MedOS v6 — Lightweight MCP (Model Context Protocol) Server over Wi-Fi HTTP
 * Zero-heap JSON-RPC 2.0 dispatch for AI agents controlling ESP32 / robot nodes.
 *
 * Endpoints:
 *   GET  /api/mcp/tools   -> Human/CLI-readable tool manifest JSON
 *   POST /mcp             -> MCP JSON-RPC 2.0 (initialize, tools/list, tools/call)
 *
 * Auth: X-API-Key header matching Web IDE API key.
 */

#include "mcp_server.h"
#include "kernel.h"
#include "medo_mesh.h"
#include "ext_ram.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define MCP_API_KEY "medos2024"
#define MCP_MAX_BODY 1024

static const char MCP_TOOLS_JSON[] =
    "["
    "{\"name\":\"sys_info\",\"description\":\"Get CPU, DRAM, SRAM, PSRAM, ext_ram, storage, and flash stats\","
      "\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
    "{\"name\":\"exec_code\",\"description\":\"Run Medo DSL (.medo) code on the ESP32\","
      "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"code\":{\"type\":\"string\"}},\"required\":[\"code\"]}},"
    "{\"name\":\"pin_write\",\"description\":\"Write digital value (0 or 1) to an ESP32 GPIO\","
      "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"pin\":{\"type\":\"integer\"},\"val\":{\"type\":\"integer\"}},\"required\":[\"pin\",\"val\"]}},"
    "{\"name\":\"pin_read\",\"description\":\"Read digital value from an ESP32 GPIO\","
      "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"pin\":{\"type\":\"integer\"}},\"required\":[\"pin\"]}},"
    "{\"name\":\"mesh_trigger\",\"description\":\"Trigger an event on a MedoMesh peer/worker\","
      "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"dst\":{\"type\":\"integer\"},\"event\":{\"type\":\"string\"},\"payload\":{\"type\":\"string\"}},\"required\":[\"dst\",\"event\"]}},"
    "{\"name\":\"mesh_job\",\"description\":\"Submit a math/vision job (sum/avg/max/argmax/dot/conv3x3) to a worker (dst=0 picks least-loaded)\","
      "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"dst\":{\"type\":\"integer\"},\"op\":{\"type\":\"string\"},\"payload\":{\"type\":\"string\"}},\"required\":[\"op\",\"payload\"]}}"
    "]";

static bool mcp_check_auth(httpd_req_t *req) {
    char key[32] = {0};
    httpd_req_get_hdr_value_str(req, "X-API-Key", key, sizeof(key));
    return strcmp(key, MCP_API_KEY) == 0;
}

static void mcp_send_json(httpd_req_t *req, const char *json) {
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_sendstr(req, json);
}

/* Minimal zero-alloc JSON string field extractor */
static bool json_get_str(const char *json, const char *key, char *out, size_t out_len) {
    if (!json || !key || !out || out_len == 0) return false;
    out[0] = '\0';
    char pat[40];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == ':') p++;
    if (*p != '"') return false;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < out_len) {
        if (*p == '\\' && *(p + 1)) {
            p++;
            if (*p == 'n') out[i++] = '\n';
            else if (*p == 'r') out[i++] = '\r';
            else if (*p == 't') out[i++] = '\t';
            else out[i++] = *p;
            p++;
        } else {
            out[i++] = *p++;
        }
    }
    out[i] = '\0';
    return true;
}

/* Minimal zero-alloc JSON integer field extractor */
static bool json_get_int(const char *json, const char *key, int32_t *out) {
    if (!json || !key || !out) return false;
    char pat[40];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == ':') p++;
    char *end = NULL;
    long v = strtol(p, &end, 10);
    if (end == p) return false;
    *out = (int32_t)v;
    return true;
}

/* Extract JSON-RPC id token (number or string) into out; defaults to "null" */
static void json_get_id(const char *json, char *out, size_t out_len) {
    snprintf(out, out_len, "null");
    const char *p = strstr(json, "\"id\"");
    if (!p) return;
    p += 4;
    while (*p == ' ' || *p == '\t' || *p == ':') p++;
    if (*p == '"') {
        size_t i = 0;
        out[i++] = *p++;
        while (*p && *p != '"' && i + 2 < out_len) out[i++] = *p++;
        if (*p == '"') out[i++] = '"';
        out[i] = '\0';
    } else {
        size_t i = 0;
        while (*p && ((*p >= '0' && *p <= '9') || *p == '-') && i + 1 < out_len) {
            out[i++] = *p++;
        }
        if (i > 0) out[i] = '\0';
    }
}

static void json_escape(const char *src, char *dst, size_t dst_len) {
    size_t j = 0;
    for (size_t i = 0; src && src[i] && j + 2 < dst_len; i++) {
        char c = src[i];
        if (c == '"' || c == '\\') {
            dst[j++] = '\\';
            dst[j++] = c;
        } else if (c == '\n') {
            dst[j++] = '\\';
            dst[j++] = 'n';
        } else if (c == '\r') {
            continue;
        } else {
            dst[j++] = c;
        }
    }
    dst[j] = '\0';
}

static void handle_tool_call(const char *body, const char *name, char *result_text, size_t rlen) {
    const char *args = strstr(body, "\"arguments\"");
    if (!args) args = body;

    if (strcmp(name, "sys_info") == 0) {
        medos_sys_info_t info;
        memset(&info, 0, sizeof(info));
        syscall_args_t sc = { .id = SYSCALL_SYS_INFO, .data_out = &info, .data_len = sizeof(info) };
        medos_syscall(&sc);
        snprintf(result_text, rlen,
                 "cpu=%luMHz cores=%lu uptime_ms=%lu ram_free=%lu dram_free=%lu sram_free=%lu "
                 "psram_total=%lu ext_ram=%s:%lu storage_free=%lu flash=%lu",
                 (unsigned long)info.cpu_mhz, (unsigned long)info.cores, (unsigned long)info.uptime_ms,
                 (unsigned long)info.ram_free, (unsigned long)info.dram_free, (unsigned long)info.sram_free,
                 (unsigned long)info.psram_total, ext_ram_mode_name(), (unsigned long)ext_ram_total_bytes(),
                 (unsigned long)info.storage_free, (unsigned long)info.flash_size);
        return;
    }

    if (strcmp(name, "exec_code") == 0) {
        char code[512];
        if (!json_get_str(args, "code", code, sizeof(code))) {
            snprintf(result_text, rlen, "error: missing code");
            return;
        }
        char out[256] = {0};
        esp_err_t err = medos_ring2_exec(code, out, sizeof(out));
        snprintf(result_text, rlen, "%s", (err == ESP_OK) ? (out[0] ? out : "ok") : "error: exec failed");
        return;
    }

    if (strcmp(name, "pin_write") == 0) {
        int32_t pin = -1, val = 0;
        if (!json_get_int(args, "pin", &pin) || !json_get_int(args, "val", &val)) {
            snprintf(result_text, rlen, "error: missing pin or val");
            return;
        }
        syscall_args_t msc = { .id = SYSCALL_PIN_MODE, .arg0 = (uint32_t)pin, .arg1 = 1 };
        medos_syscall(&msc);
        syscall_args_t wsc = { .id = SYSCALL_PIN_WRITE, .arg0 = (uint32_t)pin, .arg1 = (uint32_t)(val ? 1 : 0) };
        medos_syscall(&wsc);
        snprintf(result_text, rlen, "pin %ld set to %ld", (long)pin, (long)(val ? 1 : 0));
        return;
    }

    if (strcmp(name, "pin_read") == 0) {
        int32_t pin = -1;
        if (!json_get_int(args, "pin", &pin)) {
            snprintf(result_text, rlen, "error: missing pin");
            return;
        }
        syscall_args_t rsc = { .id = SYSCALL_PIN_READ, .arg0 = (uint32_t)pin };
        int32_t v = medos_syscall(&rsc);
        snprintf(result_text, rlen, "pin %ld = %ld", (long)pin, (long)v);
        return;
    }

    if (strcmp(name, "mesh_trigger") == 0) {
        int32_t dst = MEDO_MESH_BROADCAST;
        char ev[MEDO_MESH_KEY_LEN] = "", pl[MEDO_MESH_VAL_LEN] = "";
        json_get_int(args, "dst", &dst);
        if (!json_get_str(args, "event", ev, sizeof(ev))) {
            snprintf(result_text, rlen, "error: missing event");
            return;
        }
        json_get_str(args, "payload", pl, sizeof(pl));
        int rc = medo_mesh_trigger((uint8_t)dst, ev, pl);
        snprintf(result_text, rlen, "trigger %s -> node %ld rc=%d", ev, (long)dst, rc);
        return;
    }

    if (strcmp(name, "mesh_job") == 0) {
        int32_t dst = 0;
        char op[MEDO_MESH_KEY_LEN] = "", pl[MEDO_MESH_VAL_LEN] = "";
        json_get_int(args, "dst", &dst);
        if (!json_get_str(args, "op", op, sizeof(op))) {
            snprintf(result_text, rlen, "error: missing op");
            return;
        }
        json_get_str(args, "payload", pl, sizeof(pl));
        int rc = medo_mesh_job_submit((uint8_t)dst, op, pl);
        snprintf(result_text, rlen, "job %s -> node %ld rc=%d", op, (long)dst, rc);
        return;
    }

    snprintf(result_text, rlen, "error: unknown tool '%s'", name);
}

esp_err_t mcp_handler_tools_get(httpd_req_t *req) {
    if (!mcp_check_auth(req)) {
        httpd_resp_set_status(req, "401 Unauthorized");
        mcp_send_json(req, "{\"error\":\"unauthorized\"}");
        return ESP_OK;
    }
    mcp_send_json(req, MCP_TOOLS_JSON);
    return ESP_OK;
}

esp_err_t mcp_handler_rpc_post(httpd_req_t *req) {
    if (!mcp_check_auth(req)) {
        httpd_resp_set_status(req, "401 Unauthorized");
        mcp_send_json(req, "{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":-32001,\"message\":\"unauthorized\"}}");
        return ESP_OK;
    }

    int len = req->content_len;
    if (len <= 0 || len >= MCP_MAX_BODY) {
        mcp_send_json(req, "{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":-32600,\"message\":\"invalid body length\"}}");
        return ESP_OK;
    }

    char body[MCP_MAX_BODY];
    int got = httpd_req_recv(req, body, (size_t)len);
    if (got <= 0) {
        mcp_send_json(req, "{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":-32700,\"message\":\"read error\"}}");
        return ESP_OK;
    }
    body[got] = '\0';

    char id[32], method[48];
    json_get_id(body, id, sizeof(id));
    if (!json_get_str(body, "method", method, sizeof(method))) {
        mcp_send_json(req, "{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":-32600,\"message\":\"missing method\"}}");
        return ESP_OK;
    }

    if (strcmp(method, "initialize") == 0) {
        char resp[320];
        snprintf(resp, sizeof(resp),
                 "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{"
                 "\"protocolVersion\":\"2024-11-05\","
                 "\"capabilities\":{\"tools\":{}},"
                 "\"serverInfo\":{\"name\":\"medos-esp32\",\"version\":\"6.0.0\"}}}",
                 id);
        mcp_send_json(req, resp);
        return ESP_OK;
    }

    if (strcmp(method, "tools/list") == 0) {
        httpd_resp_set_type(req, "application/json");
        httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
        char prefix[96];
        snprintf(prefix, sizeof(prefix), "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{\"tools\":", id);
        httpd_resp_send_chunk(req, prefix, HTTPD_RESP_USE_STRLEN);
        httpd_resp_send_chunk(req, MCP_TOOLS_JSON, HTTPD_RESP_USE_STRLEN);
        httpd_resp_send_chunk(req, "}}", HTTPD_RESP_USE_STRLEN);
        httpd_resp_send_chunk(req, NULL, 0);
        return ESP_OK;
    }

    if (strcmp(method, "tools/call") == 0) {
        const char *params = strstr(body, "\"params\"");
        char tool_name[32] = "";
        if (!json_get_str(params ? params : body, "name", tool_name, sizeof(tool_name))) {
            mcp_send_json(req, "{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":-32602,\"message\":\"missing tool name\"}}");
            return ESP_OK;
        }
        char raw_res[384] = {0};
        char esc_res[512] = {0};
        handle_tool_call(params ? params : body, tool_name, raw_res, sizeof(raw_res));
        json_escape(raw_res, esc_res, sizeof(esc_res));

        char resp[640];
        snprintf(resp, sizeof(resp),
                 "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{\"content\":[{\"type\":\"text\",\"text\":\"%s\"}]}}",
                 id, esc_res);
        mcp_send_json(req, resp);
        return ESP_OK;
    }

    char resp[192];
    snprintf(resp, sizeof(resp),
             "{\"jsonrpc\":\"2.0\",\"id\":%s,\"error\":{\"code\":-32601,\"message\":\"method not found\"}}",
             id);
    mcp_send_json(req, resp);
    return ESP_OK;
}
