/**
 * MedoLangs Cross-Platform Stdlib (Lists, Dicts, Classes/Objects, JSON, HTTP, Try/Catch)
 * ======================================================================================
 * Zero external C library dependencies — compiles cleanly on:
 *   Windows (x64 & ARM64), Linux (amd64 & arm64), Android (arm64-v8a / Termux).
 */

#include "medo_stdlib.h"
#ifndef ESP_PLATFORM
#include "medo_interop.h"
#endif
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
/* Classic ESP32 (320 KB DRAM): compact static pools (~9 KB total BSS) */
#define STDLIB_MAX_LISTS   4
#define STDLIB_MAX_ITEMS   16
#define STDLIB_MAX_DICTS   6
#define STDLIB_MAX_ENTRIES 12
#define STDLIB_MAX_KEY     24
#define STDLIB_MAX_VAL     64
#define STDLIB_MAX_ERR     64
#else
#define STDLIB_MAX_LISTS   64
#define STDLIB_MAX_ITEMS   128
#define STDLIB_MAX_DICTS   96   /* shared pool for dicts, classes, and objects */
#define STDLIB_MAX_ENTRIES 64
#define STDLIB_MAX_KEY     64
#define STDLIB_MAX_VAL     512
#define STDLIB_MAX_ERR     256
#endif

/* ── Error state ── */
static char s_last_err[STDLIB_MAX_ERR] = "";

void medo_err_clear(void) { s_last_err[0] = '\0'; }
void medo_err_set(const char *msg) {
    if (!msg) { s_last_err[0] = '\0'; return; }
    strncpy(s_last_err, msg, STDLIB_MAX_ERR - 1);
    s_last_err[STDLIB_MAX_ERR - 1] = '\0';
}
const char *medo_err_get(void) { return s_last_err; }
int medo_err_has(void) { return s_last_err[0] != '\0' ? 1 : 0; }

/* ── Storage pools ── */
typedef struct {
    int used;
    int len;
    char items[STDLIB_MAX_ITEMS][STDLIB_MAX_VAL];
} medo_list_store_t;

typedef struct {
    int used;
    int kind; /* 0 = dict, 1 = class, 2 = object */
    int parent_idx; /* class index for object, -1 otherwise */
    char name[STDLIB_MAX_KEY]; /* class name */
    int len;
    char keys[STDLIB_MAX_ENTRIES][STDLIB_MAX_KEY];
    char vals[STDLIB_MAX_ENTRIES][STDLIB_MAX_VAL];
} medo_map_store_t;

static medo_list_store_t *s_lists = NULL;
static medo_map_store_t  *s_maps  = NULL;

static int ensure_lists(void) {
    if (!s_lists) {
        s_lists = (medo_list_store_t *)calloc(STDLIB_MAX_LISTS, sizeof(medo_list_store_t));
        if (!s_lists) { medo_err_set("out of memory allocating lists"); return -1; }
    }
    return 0;
}

static int ensure_maps(void) {
    if (!s_maps) {
        s_maps = (medo_map_store_t *)calloc(STDLIB_MAX_DICTS, sizeof(medo_map_store_t));
        if (!s_maps) { medo_err_set("out of memory allocating maps"); return -1; }
    }
    return 0;
}

static int parse_handle(const char *h, char prefix) {
    if (!h || h[0] != '@' || h[1] != prefix) return -1;
    char *end = NULL;
    long idx = strtol(h + 2, &end, 10);
    if (!end || *end != '\0' || idx < 0) return -1;
    return (int)idx;
}

static int parse_any_map_handle(const char *h) {
    if (!s_maps || !h || h[0] != '@') return -1;
    if (h[1] != 'D' && h[1] != 'C' && h[1] != 'O') return -1;
    char *end = NULL;
    long idx = strtol(h + 2, &end, 10);
    if (!end || *end != '\0' || idx < 0 || idx >= STDLIB_MAX_DICTS) return -1;
    return s_maps[idx].used ? (int)idx : -1;
}

/* ── Lists ── */
int medo_slist_new(char *out, size_t out_len) {
    if (ensure_lists() != 0) return -1;
    for (int i = 0; i < STDLIB_MAX_LISTS; i++) {
        if (!s_lists[i].used) {
            s_lists[i].used = 1;
            s_lists[i].len = 0;
            snprintf(out, out_len, "@L%d", i);
            return 0;
        }
    }
    medo_err_set("list pool full");
    return -1;
}

int medo_slist_push(const char *handle, const char *val) {
    int id = parse_handle(handle, 'L');
    if (id < 0 || id >= STDLIB_MAX_LISTS || !s_lists[id].used) {
        medo_err_set("invalid list handle");
        return -1;
    }
    medo_list_store_t *L = &s_lists[id];
    if (L->len >= STDLIB_MAX_ITEMS) {
        medo_err_set("list capacity exceeded");
        return -1;
    }
    strncpy(L->items[L->len], val ? val : "", STDLIB_MAX_VAL - 1);
    L->items[L->len][STDLIB_MAX_VAL - 1] = '\0';
    L->len++;
    return L->len;
}

int medo_slist_get(const char *handle, int idx, char *out, size_t out_len) {
    int id = parse_handle(handle, 'L');
    if (id < 0 || id >= STDLIB_MAX_LISTS || !s_lists[id].used) {
        medo_err_set("invalid list handle");
        return -1;
    }
    medo_list_store_t *L = &s_lists[id];
    if (idx < 0) idx = L->len + idx;
    if (idx < 0 || idx >= L->len) {
        medo_err_set("list index out of range");
        return -1;
    }
    strncpy(out, L->items[idx], out_len - 1);
    out[out_len - 1] = '\0';
    return 0;
}

int medo_slist_set(const char *handle, int idx, const char *val) {
    int id = parse_handle(handle, 'L');
    if (id < 0 || id >= STDLIB_MAX_LISTS || !s_lists[id].used) {
        medo_err_set("invalid list handle");
        return -1;
    }
    medo_list_store_t *L = &s_lists[id];
    if (idx < 0) idx = L->len + idx;
    if (idx < 0 || idx >= L->len) {
        medo_err_set("list index out of range");
        return -1;
    }
    strncpy(L->items[idx], val ? val : "", STDLIB_MAX_VAL - 1);
    L->items[idx][STDLIB_MAX_VAL - 1] = '\0';
    return 0;
}

int medo_slist_pop(const char *handle, char *out, size_t out_len) {
    int id = parse_handle(handle, 'L');
    if (id < 0 || id >= STDLIB_MAX_LISTS || !s_lists[id].used) {
        medo_err_set("invalid list handle");
        return -1;
    }
    medo_list_store_t *L = &s_lists[id];
    if (L->len <= 0) {
        medo_err_set("pop from empty list");
        return -1;
    }
    L->len--;
    strncpy(out, L->items[L->len], out_len - 1);
    out[out_len - 1] = '\0';
    return 0;
}

int medo_slist_len(const char *handle) {
    int id = parse_handle(handle, 'L');
    if (id < 0 || id >= STDLIB_MAX_LISTS || !s_lists[id].used) {
        medo_err_set("invalid list handle");
        return -1;
    }
    return s_lists[id].len;
}

int medo_slist_join(const char *handle, const char *sep, char *out, size_t out_len) {
    int id = parse_handle(handle, 'L');
    if (id < 0 || id >= STDLIB_MAX_LISTS || !s_lists[id].used) {
        medo_err_set("invalid list handle");
        return -1;
    }
    medo_list_store_t *L = &s_lists[id];
    const char *s = sep ? sep : ",";
    size_t pos = 0;
    out[0] = '\0';
    for (int i = 0; i < L->len && pos + 1 < out_len; i++) {
        if (i > 0) {
            size_t sl = strlen(s);
            if (pos + sl >= out_len) break;
            memcpy(out + pos, s, sl);
            pos += sl;
        }
        size_t il = strlen(L->items[i]);
        if (pos + il >= out_len) il = out_len - 1 - pos;
        memcpy(out + pos, L->items[i], il);
        pos += il;
    }
    out[pos] = '\0';
    return 0;
}

int medo_slist_clear(const char *handle) {
    int id = parse_handle(handle, 'L');
    if (id < 0 || id >= STDLIB_MAX_LISTS || !s_lists[id].used) {
        medo_err_set("invalid list handle");
        return -1;
    }
    s_lists[id].len = 0;
    return 0;
}

/* ── Map pool helpers (dicts, classes, objects) ── */
static int map_alloc(int kind, int parent_idx, const char *name) {
    if (ensure_maps() != 0) return -1;
    for (int i = 0; i < STDLIB_MAX_DICTS; i++) {
        if (!s_maps[i].used) {
            s_maps[i].used = 1;
            s_maps[i].kind = kind;
            s_maps[i].parent_idx = parent_idx;
            s_maps[i].len = 0;
            strncpy(s_maps[i].name, name ? name : "", STDLIB_MAX_KEY - 1);
            s_maps[i].name[STDLIB_MAX_KEY - 1] = '\0';
            return i;
        }
    }
    medo_err_set("dict/object pool full");
    return -1;
}

static int map_set_idx(int id, const char *key, const char *val) {
    if (id < 0 || id >= STDLIB_MAX_DICTS || !s_maps[id].used || !key) return -1;
    medo_map_store_t *M = &s_maps[id];
    for (int i = 0; i < M->len; i++) {
        if (strcmp(M->keys[i], key) == 0) {
            strncpy(M->vals[i], val ? val : "", STDLIB_MAX_VAL - 1);
            M->vals[i][STDLIB_MAX_VAL - 1] = '\0';
            return 0;
        }
    }
    if (M->len >= STDLIB_MAX_ENTRIES) {
        medo_err_set("dict/object capacity exceeded");
        return -1;
    }
    strncpy(M->keys[M->len], key, STDLIB_MAX_KEY - 1);
    M->keys[M->len][STDLIB_MAX_KEY - 1] = '\0';
    strncpy(M->vals[M->len], val ? val : "", STDLIB_MAX_VAL - 1);
    M->vals[M->len][STDLIB_MAX_VAL - 1] = '\0';
    M->len++;
    return 0;
}

static int map_get_idx(int id, const char *key, char *out, size_t out_len) {
    while (id >= 0 && id < STDLIB_MAX_DICTS && s_maps[id].used) {
        medo_map_store_t *M = &s_maps[id];
        for (int i = 0; i < M->len; i++) {
            if (strcmp(M->keys[i], key) == 0) {
                strncpy(out, M->vals[i], out_len - 1);
                out[out_len - 1] = '\0';
                return 0;
            }
        }
        id = M->parent_idx;
    }
    return -1;
}

/* ── Dicts ── */
int medo_dict_new(char *out, size_t out_len) {
    int id = map_alloc(0, -1, "");
    if (id < 0) return -1;
    snprintf(out, out_len, "@D%d", id);
    return 0;
}

int medo_dict_set(const char *handle, const char *key, const char *val) {
    int id = parse_any_map_handle(handle);
    if (id < 0) { medo_err_set("invalid dict/object handle"); return -1; }
    return map_set_idx(id, key, val);
}

int medo_dict_get(const char *handle, const char *key, char *out, size_t out_len) {
    int id = parse_any_map_handle(handle);
    if (id < 0) { medo_err_set("invalid dict/object handle"); return -1; }
    if (map_get_idx(id, key, out, out_len) != 0) {
        out[0] = '\0';
        return -1;
    }
    return 0;
}

int medo_dict_has(const char *handle, const char *key) {
    int id = parse_any_map_handle(handle);
    if (id < 0) return 0;
    char tmp[8];
    return (map_get_idx(id, key, tmp, sizeof(tmp)) == 0) ? 1 : 0;
}

int medo_dict_del(const char *handle, const char *key) {
    int id = parse_any_map_handle(handle);
    if (id < 0) return 0;
    medo_map_store_t *M = &s_maps[id];
    for (int i = 0; i < M->len; i++) {
        if (strcmp(M->keys[i], key) == 0) {
            M->len--;
            if (i < M->len) {
                memcpy(M->keys[i], M->keys[M->len], STDLIB_MAX_KEY);
                memcpy(M->vals[i], M->vals[M->len], STDLIB_MAX_VAL);
            }
            return 1;
        }
    }
    return 0;
}

int medo_dict_keys(const char *handle, char *list_handle_out, size_t out_len) {
    int id = parse_any_map_handle(handle);
    if (id < 0) { medo_err_set("invalid dict handle"); return -1; }
    if (medo_slist_new(list_handle_out, out_len) != 0) return -1;
    medo_map_store_t *M = &s_maps[id];
    for (int i = 0; i < M->len; i++) {
        medo_slist_push(list_handle_out, M->keys[i]);
    }
    return 0;
}

int medo_dict_len(const char *handle) {
    int id = parse_any_map_handle(handle);
    if (id < 0) return -1;
    return s_maps[id].len;
}

/* ── Classes & Objects ── */
int medo_class_new(const char *name, char *out, size_t out_len) {
    int id = map_alloc(1, -1, name ? name : "Object");
    if (id < 0) return -1;
    snprintf(out, out_len, "@C%d", id);
    return 0;
}

int medo_obj_new(const char *class_handle, char *out, size_t out_len) {
    int cid = parse_handle(class_handle, 'C');
    if (cid < 0 || cid >= STDLIB_MAX_DICTS || !s_maps[cid].used) {
        medo_err_set("invalid class handle");
        return -1;
    }
    int oid = map_alloc(2, cid, s_maps[cid].name);
    if (oid < 0) return -1;
    snprintf(out, out_len, "@O%d", oid);
    return 0;
}

int medo_obj_set(const char *handle, const char *field, const char *val) {
    return medo_dict_set(handle, field, val);
}

int medo_obj_get(const char *handle, const char *field, char *out, size_t out_len) {
    return medo_dict_get(handle, field, out, out_len);
}

int medo_obj_has(const char *handle, const char *field) {
    return medo_dict_has(handle, field);
}

int medo_obj_class(const char *handle, char *out, size_t out_len) {
    int id = parse_any_map_handle(handle);
    if (id < 0) { medo_err_set("invalid object handle"); return -1; }
    strncpy(out, s_maps[id].name, out_len - 1);
    out[out_len - 1] = '\0';
    return 0;
}

/* ── JSON Encoder ── */
static void buf_append(char *out, size_t out_len, size_t *pos, const char *s) {
    while (*s && *pos + 1 < out_len) {
        out[(*pos)++] = *s++;
    }
    out[*pos] = '\0';
}

static void json_write_escaped_str(char *out, size_t out_len, size_t *pos, const char *s) {
    buf_append(out, out_len, pos, "\"");
    for (; s && *s && *pos + 2 < out_len; s++) {
        if (*s == '"') buf_append(out, out_len, pos, "\\\"");
        else if (*s == '\\') buf_append(out, out_len, pos, "\\\\");
        else if (*s == '\n') buf_append(out, out_len, pos, "\\n");
        else if (*s == '\r') buf_append(out, out_len, pos, "\\r");
        else if (*s == '\t') buf_append(out, out_len, pos, "\\t");
        else { out[(*pos)++] = *s; out[*pos] = '\0'; }
    }
    buf_append(out, out_len, pos, "\"");
}

static int is_json_primitive(const char *s) {
    if (!s || !s[0]) return 0;
    if (strcmp(s, "true") == 0 || strcmp(s, "false") == 0 || strcmp(s, "null") == 0) return 1;
    const char *p = s;
    if (*p == '-') p++;
    if (!isdigit((unsigned char)*p)) return 0;
    int seen_dot = 0;
    while (*p) {
        if (*p == '.' && !seen_dot) seen_dot = 1;
        else if (!isdigit((unsigned char)*p)) return 0;
        p++;
    }
    return 1;
}

static void json_encode_rec(const char *val, char *out, size_t out_len, size_t *pos, int depth) {
    if (!val || depth > 8) { buf_append(out, out_len, pos, "null"); return; }
    int lid = parse_handle(val, 'L');
    if (lid >= 0 && lid < STDLIB_MAX_LISTS && s_lists[lid].used) {
        buf_append(out, out_len, pos, "[");
        for (int i = 0; i < s_lists[lid].len; i++) {
            if (i > 0) buf_append(out, out_len, pos, ",");
            json_encode_rec(s_lists[lid].items[i], out, out_len, pos, depth + 1);
        }
        buf_append(out, out_len, pos, "]");
        return;
    }
    int mid = parse_any_map_handle(val);
    if (mid >= 0) {
        buf_append(out, out_len, pos, "{");
        medo_map_store_t *M = &s_maps[mid];
        for (int i = 0; i < M->len; i++) {
            if (i > 0) buf_append(out, out_len, pos, ",");
            json_write_escaped_str(out, out_len, pos, M->keys[i]);
            buf_append(out, out_len, pos, ":");
            json_encode_rec(M->vals[i], out, out_len, pos, depth + 1);
        }
        buf_append(out, out_len, pos, "}");
        return;
    }
    if (is_json_primitive(val)) {
        buf_append(out, out_len, pos, val);
    } else {
        json_write_escaped_str(out, out_len, pos, val);
    }
}

int medo_json_encode(const char *val_or_handle, char *out, size_t out_len) {
    if (!out || out_len == 0) return -1;
    size_t pos = 0;
    out[0] = '\0';
    json_encode_rec(val_or_handle ? val_or_handle : "", out, out_len, &pos, 0);
    return (int)pos;
}

/* ── JSON Decoder ── */
static void skip_ws(const char **p) {
    while (**p && isspace((unsigned char)**p)) (*p)++;
}

static int parse_json_string(const char **p, char *out, size_t out_len) {
    if (**p != '"') return -1;
    (*p)++;
    size_t pos = 0;
    while (**p && **p != '"') {
        if (**p == '\\' && (*p)[1]) {
            (*p)++;
            char c = **p;
            if (c == 'n') c = '\n';
            else if (c == 'r') c = '\r';
            else if (c == 't') c = '\t';
            if (pos + 1 < out_len) out[pos++] = c;
        } else {
            if (pos + 1 < out_len) out[pos++] = **p;
        }
        (*p)++;
    }
    if (**p == '"') (*p)++;
    out[pos] = '\0';
    return 0;
}

static int parse_json_value(const char **p, char *out, size_t out_len, int depth) {
    if (depth > 8) { medo_err_set("JSON nesting too deep"); return -1; }
    skip_ws(p);
    if (**p == '"') return parse_json_string(p, out, out_len);
    if (**p == '[') {
        (*p)++;
        if (medo_slist_new(out, out_len) != 0) return -1;
        skip_ws(p);
        if (**p == ']') { (*p)++; return 0; }
        for (;;) {
            char item[STDLIB_MAX_VAL];
            if (parse_json_value(p, item, sizeof(item), depth + 1) != 0) return -1;
            medo_slist_push(out, item);
            skip_ws(p);
            if (**p == ',') { (*p)++; continue; }
            if (**p == ']') { (*p)++; return 0; }
            medo_err_set("invalid JSON array");
            return -1;
        }
    }
    if (**p == '{') {
        (*p)++;
        if (medo_dict_new(out, out_len) != 0) return -1;
        skip_ws(p);
        if (**p == '}') { (*p)++; return 0; }
        for (;;) {
            skip_ws(p);
            char key[STDLIB_MAX_KEY];
            if (parse_json_string(p, key, sizeof(key)) != 0) {
                medo_err_set("expected JSON object key");
                return -1;
            }
            skip_ws(p);
            if (**p != ':') { medo_err_set("expected ':' in JSON object"); return -1; }
            (*p)++;
            char val[STDLIB_MAX_VAL];
            if (parse_json_value(p, val, sizeof(val), depth + 1) != 0) return -1;
            medo_dict_set(out, key, val);
            skip_ws(p);
            if (**p == ',') { (*p)++; continue; }
            if (**p == '}') { (*p)++; return 0; }
            medo_err_set("invalid JSON object");
            return -1;
        }
    }
    /* number / true / false / null */
    size_t pos = 0;
    while (**p && !isspace((unsigned char)**p) && **p != ',' && **p != '}' && **p != ']') {
        if (pos + 1 < out_len) out[pos++] = **p;
        (*p)++;
    }
    out[pos] = '\0';
    if (pos == 0) { medo_err_set("unexpected token in JSON"); return -1; }
    return 0;
}

int medo_json_decode(const char *json_str, char *out, size_t out_len) {
    if (!json_str || !out || out_len == 0) return -1;
    const char *p = json_str;
    return parse_json_value(&p, out, out_len, 0);
}

int medo_json_get(const char *json_str, const char *dot_path, char *out, size_t out_len) {
    if (!json_str || !dot_path || !out || out_len == 0) return -1;
    char cur[STDLIB_MAX_VAL];
    if (medo_json_decode(json_str, cur, sizeof(cur)) != 0) return -1;

    char path_copy[256];
    strncpy(path_copy, dot_path, sizeof(path_copy) - 1);
    path_copy[sizeof(path_copy) - 1] = '\0';

    char *tok = strtok(path_copy, ".");
    while (tok) {
        char next[STDLIB_MAX_VAL];
        if (parse_handle(cur, 'L') >= 0) {
            int idx = atoi(tok);
            if (medo_slist_get(cur, idx, next, sizeof(next)) != 0) return -1;
        } else if (parse_any_map_handle(cur) >= 0) {
            if (medo_dict_get(cur, tok, next, sizeof(next)) != 0) return -1;
        } else {
            medo_err_set("json_get path hits scalar");
            return -1;
        }
        strncpy(cur, next, sizeof(cur) - 1);
        cur[sizeof(cur) - 1] = '\0';
        tok = strtok(NULL, ".");
    }
    strncpy(out, cur, out_len - 1);
    out[out_len - 1] = '\0';
    return 0;
}

/* ── Networking & HTTP (cross-platform via curl CLI built into Windows 10/11, Linux & Termux) ── */
int medo_url_encode(const char *src, char *out, size_t out_len) {
    if (!src || !out || out_len == 0) return -1;
    static const char hex[] = "0123456789ABCDEF";
    size_t pos = 0;
    for (; *src && pos + 4 < out_len; src++) {
        unsigned char c = (unsigned char)*src;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out[pos++] = (char)c;
        } else {
            out[pos++] = '%';
            out[pos++] = hex[(c >> 4) & 0xF];
            out[pos++] = hex[c & 0xF];
        }
    }
    out[pos] = '\0';
    return (int)pos;
}

int medo_http_request(const char *method, const char *url,
                      const char *body, const char *content_type,
                      char *out, size_t out_len) {
    if (!url || !url[0] || !out || out_len == 0) return -1;
#ifdef ESP_PLATFORM
    (void)method; (void)body; (void)content_type;
    out[0] = '\0';
    medo_err_set("http requires esp_http_client on ESP32");
    return -1;
#else
    const char *m = (method && method[0]) ? method : "GET";
    const char *ct = (content_type && content_type[0]) ? content_type : "application/json";
    char cmd[2048];
    const char *tmp_body = "_medo_http_body.tmp";
    int has_body = (body && body[0]);

    if (has_body) {
        FILE *bf = fopen(tmp_body, "wb");
        if (!bf) { medo_err_set("cannot write temp http body"); return -1; }
        fwrite(body, 1, strlen(body), bf);
        fclose(bf);
        snprintf(cmd, sizeof(cmd),
                 "curl -sS -L -X %s -H \"Content-Type: %s\" --data-binary @%s \"%s\"",
                 m, ct, tmp_body, url);
    } else {
        snprintf(cmd, sizeof(cmd), "curl -sS -L -X %s \"%s\"", m, url);
    }

    int rc = medo_interop_exec_capture(cmd, out, out_len);
    if (has_body) remove(tmp_body);
    if (rc < 0) {
        medo_err_set("http request failed");
        return -1;
    }
    return rc;
#endif
}

int medo_http_get(const char *url, char *out, size_t out_len) {
    return medo_http_request("GET", url, NULL, NULL, out, out_len);
}

int medo_http_post(const char *url, const char *body,
                   const char *content_type, char *out, size_t out_len) {
    return medo_http_request("POST", url, body, content_type, out, out_len);
}
