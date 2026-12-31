/**
 * MedoMesh — Multi-ESP32 Cooperative Cluster & Sharing System (v2)
 * ==================================================================
 * Supports:
 *   - Dedicated System Ruler ("sys_ruler"), Ruler, Worker, and Peer Mesh roles
 *   - Wireless via ESP-NOW, wired via framed UART, or hybrid ("both")
 *   - Shared cluster KV data (`mesh_set` / `mesh_get`)
 *   - Remote function calls (`mesh_call`) & event triggers (`mesh_trigger`)
 *   - Remote RAM slots (lazy calloc, up to 4 x 16 KB per worker)
 *   - Distributed CPU job offload with built-in math kernels:
 *     sum, avg, max, argmax, dot, conv3x3
 *   - Optional PSK-keyed FNV-1a packet authentication (`medo_mesh_set_psk`)
 *   - ACK / timeout / retry queue for reliable unicast control packets
 */

#include "medo_mesh.h"
#include "kernel.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#ifdef ESP_PLATFORM
#include "esp_now.h"
#include "esp_wifi.h"
#include "esp_timer.h"
#include "driver/uart.h"
#endif

typedef struct {
    bool     active;
    uint8_t  node_id;
    uint8_t  role;
    uint8_t  last_seq;
    bool     has_seq;
    uint8_t  mac[6];
    uint32_t last_seen_ms;
} mesh_peer_t;

typedef struct {
    bool used;
    char key[MEDO_MESH_KEY_LEN];
    char val[MEDO_MESH_VAL_LEN];
} mesh_kv_t;

typedef struct {
    bool used;
    char name[MEDO_MESH_KEY_LEN];
    medo_mesh_trigger_cb_t cb;
} mesh_trig_entry_t;

typedef struct {
    bool used;
    char name[MEDO_MESH_KEY_LEN];
    medo_mesh_func_cb_t cb;
} mesh_func_entry_t;

typedef struct {
    bool     used;
    char     slot[MEDO_MESH_KEY_LEN];
    uint32_t size;
    char    *buf;
} mesh_ram_slot_t;

typedef struct {
    bool            used;
    uint8_t         seq;
    uint8_t         dst_id;
    uint8_t         retries;
    uint32_t        sent_ms;
    medo_mesh_pkt_t pkt;
} mesh_pending_ack_t;

static bool                  s_inited    = false;
static uint8_t               s_node_id   = 1;
static medo_mesh_role_t      s_role      = MESH_ROLE_PEER;
static medo_mesh_transport_t s_transport = MESH_TRANSPORT_BOTH;
static int                   s_uart_port = 1;
static uint8_t               s_seq       = 0;
static char                  s_psk[33]   = "";

static mesh_peer_t        s_peers[MEDO_MESH_MAX_PEERS];
static mesh_kv_t          s_kv[MEDO_MESH_MAX_KV];
static mesh_trig_entry_t  s_trigs[MEDO_MESH_MAX_TRIG];
static mesh_func_entry_t  s_funcs[MEDO_MESH_MAX_FUNCS];
static mesh_ram_slot_t    s_ram_slots[MEDO_MESH_MAX_RAM_SLOTS];
static mesh_pending_ack_t s_pending_acks[MEDO_MESH_MAX_PENDING_ACKS];

static uint32_t mesh_now_ms(void) {
#ifdef ESP_PLATFORM
    return (uint32_t)(esp_timer_get_time() / 1000LL);
#else
    return 0;
#endif
}

static const char *role_name(medo_mesh_role_t r) {
    switch (r) {
        case MESH_ROLE_SYSTEM_RULER: return "sys_ruler";
        case MESH_ROLE_RULER:        return "ruler";
        case MESH_ROLE_WORKER:       return "worker";
        default:                     return "peer";
    }
}

uint8_t medo_mesh_checksum(const medo_mesh_pkt_t *pkt) {
    const uint8_t *b = (const uint8_t *)pkt;
    size_t n = sizeof(medo_mesh_pkt_t) - 1u;
    uint8_t x = 0;
    for (size_t i = 0; i < n; i++) x ^= b[i];
    return x;
}

uint32_t medo_mesh_auth_tag(const medo_mesh_pkt_t *pkt, const char *psk) {
    if (!pkt || !psk || !psk[0]) return 0u;
    uint32_t h = 2166136261u;
    for (const char *p = psk; *p; p++) {
        h ^= (uint8_t)*p;
        h *= 16777619u;
    }
    const uint8_t *b = (const uint8_t *)pkt;
    /* Hash everything up to auth_tag */
    size_t n = offsetof(medo_mesh_pkt_t, auth_tag);
    for (size_t i = 0; i < n; i++) {
        h ^= b[i];
        h *= 16777619u;
    }
    return h;
}

int medo_mesh_set_psk(const char *psk) {
    if (!psk || !psk[0]) {
        s_psk[0] = '\0';
        return 0;
    }
    strncpy(s_psk, psk, sizeof(s_psk) - 1u);
    s_psk[sizeof(s_psk) - 1u] = '\0';
    return 0;
}

/* Returns true if this packet is a duplicate (same src_id & seq already seen) */
static bool record_peer_and_check_dup(uint8_t node_id, uint8_t seq, const uint8_t *mac) {
    if (node_id == s_node_id || node_id == MEDO_MESH_BROADCAST) return false;
    int free_idx = -1;
    for (int i = 0; i < MEDO_MESH_MAX_PEERS; i++) {
        if (s_peers[i].active && s_peers[i].node_id == node_id) {
            bool dup = (s_peers[i].has_seq && s_peers[i].last_seq == seq);
            s_peers[i].last_seq = seq;
            s_peers[i].has_seq = true;
            s_peers[i].last_seen_ms = mesh_now_ms();
            if (mac) memcpy(s_peers[i].mac, mac, 6);
            return dup;
        }
        if (!s_peers[i].active && free_idx < 0) free_idx = i;
    }
    if (free_idx >= 0) {
        s_peers[free_idx].active = true;
        s_peers[free_idx].node_id = node_id;
        s_peers[free_idx].last_seq = seq;
        s_peers[free_idx].has_seq = true;
        s_peers[free_idx].last_seen_ms = mesh_now_ms();
        if (mac) memcpy(s_peers[free_idx].mac, mac, 6);
    }
    return false;
}

static int kv_store_local(const char *key, const char *val) {
    if (!key || !key[0]) return -1;
    int free_idx = -1;
    for (int i = 0; i < MEDO_MESH_MAX_KV; i++) {
        if (s_kv[i].used && strcmp(s_kv[i].key, key) == 0) {
            strncpy(s_kv[i].val, val ? val : "", MEDO_MESH_VAL_LEN - 1);
            s_kv[i].val[MEDO_MESH_VAL_LEN - 1] = '\0';
            return 0;
        }
        if (!s_kv[i].used && free_idx < 0) free_idx = i;
    }
    if (free_idx < 0) return -1;
    s_kv[free_idx].used = true;
    strncpy(s_kv[free_idx].key, key, MEDO_MESH_KEY_LEN - 1);
    s_kv[free_idx].key[MEDO_MESH_KEY_LEN - 1] = '\0';
    strncpy(s_kv[free_idx].val, val ? val : "", MEDO_MESH_VAL_LEN - 1);
    s_kv[free_idx].val[MEDO_MESH_VAL_LEN - 1] = '\0';
    return 0;
}

static int send_raw_packet(const medo_mesh_pkt_t *pkt) {
    int rc = 0;
#ifdef ESP_PLATFORM
    if (s_transport & MESH_TRANSPORT_ESPNOW) {
        static const uint8_t bcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
        const uint8_t *dst_mac = bcast;
        if (pkt->dst_id != MEDO_MESH_BROADCAST) {
            for (int i = 0; i < MEDO_MESH_MAX_PEERS; i++) {
                if (s_peers[i].active && s_peers[i].node_id == pkt->dst_id) {
                    dst_mac = s_peers[i].mac;
                    break;
                }
            }
        }
        esp_err_t err = esp_now_send(dst_mac, (const uint8_t *)pkt, sizeof(*pkt));
        if (err != ESP_OK) rc = -1;
    }
    if (s_transport & MESH_TRANSPORT_UART) {
        int written = uart_write_bytes(s_uart_port, (const char *)pkt, sizeof(*pkt));
        if (written != (int)sizeof(*pkt)) rc = -1;
    }
#else
    (void)pkt;
#endif
    return rc;
}

static void track_pending_ack(const medo_mesh_pkt_t *pkt) {
    if (!pkt || pkt->dst_id == MEDO_MESH_BROADCAST) return;
    for (int i = 0; i < MEDO_MESH_MAX_PENDING_ACKS; i++) {
        if (!s_pending_acks[i].used) {
            s_pending_acks[i].used = true;
            s_pending_acks[i].seq = pkt->seq;
            s_pending_acks[i].dst_id = pkt->dst_id;
            s_pending_acks[i].retries = 0;
            s_pending_acks[i].sent_ms = mesh_now_ms();
            s_pending_acks[i].pkt = *pkt;
            return;
        }
    }
}

static void clear_pending_ack(uint8_t seq, uint8_t src_id) {
    for (int i = 0; i < MEDO_MESH_MAX_PENDING_ACKS; i++) {
        if (s_pending_acks[i].used &&
            s_pending_acks[i].seq == seq &&
            s_pending_acks[i].dst_id == src_id) {
            s_pending_acks[i].used = false;
            return;
        }
    }
}

int medo_mesh_pending_acks(void) {
    int c = 0;
    for (int i = 0; i < MEDO_MESH_MAX_PENDING_ACKS; i++) {
        if (s_pending_acks[i].used) c++;
    }
    return c;
}

int medo_mesh_poll_acks(void) {
    uint32_t now = mesh_now_ms();
    int retried = 0;
    for (int i = 0; i < MEDO_MESH_MAX_PENDING_ACKS; i++) {
        if (!s_pending_acks[i].used) continue;
        if ((now - s_pending_acks[i].sent_ms) >= MEDO_MESH_ACK_TIMEOUT_MS) {
            if (s_pending_acks[i].retries >= MEDO_MESH_ACK_MAX_RETRIES) {
                s_pending_acks[i].used = false;
            } else {
                s_pending_acks[i].retries++;
                s_pending_acks[i].sent_ms = now;
                send_raw_packet(&s_pending_acks[i].pkt);
                retried++;
            }
        }
    }
    return retried;
}

static void init_packet_ex(medo_mesh_pkt_t *pkt, uint8_t type, uint8_t dst_id,
                           const char *key, const char *val, uint8_t flags) {
    memset(pkt, 0, sizeof(*pkt));
    pkt->magic[0] = MEDO_MESH_MAGIC0;
    pkt->magic[1] = MEDO_MESH_MAGIC1;
    pkt->ver      = MEDO_MESH_VERSION;
    pkt->type     = type;
    pkt->src_id   = s_node_id;
    pkt->dst_id   = dst_id;
    pkt->seq      = ++s_seq;
    pkt->reserved = flags;
    if (key) strncpy(pkt->key, key, MEDO_MESH_KEY_LEN - 1);
    if (val) strncpy(pkt->val, val, MEDO_MESH_VAL_LEN - 1);
    if (s_psk[0]) {
        pkt->reserved |= MEDO_MESH_FLAG_AUTH;
        pkt->auth_tag = medo_mesh_auth_tag(pkt, s_psk);
    }
    pkt->checksum = medo_mesh_checksum(pkt);
}

static void init_packet(medo_mesh_pkt_t *pkt, uint8_t type, uint8_t dst_id,
                        const char *key, const char *val) {
    init_packet_ex(pkt, type, dst_id, key, val, 0u);
}

/* ── Built-in worker math kernels (dot, sum, avg, max, argmax, conv3x3) ── */
static int parse_floats(const char *s, float *out, int max_n) {
    if (!s || !out || max_n <= 0) return 0;
    int n = 0;
    const char *p = s;
    while (*p && n < max_n) {
        while (*p == ' ' || *p == ',' || *p == ';') p++;
        if (!*p || *p == '|') break;
        char *end = NULL;
        float v = strtof(p, &end);
        if (end == p) break;
        out[n++] = v;
        p = end;
    }
    return n;
}

static const char *lookup_ram_slot_buf(const char *slot) {
    if (!slot || !slot[0]) return NULL;
    for (int i = 0; i < MEDO_MESH_MAX_RAM_SLOTS; i++) {
        if (s_ram_slots[i].used && strcmp(s_ram_slots[i].slot, slot) == 0 && s_ram_slots[i].buf) {
            return s_ram_slots[i].buf;
        }
    }
    return NULL;
}

int medo_mesh_job_exec_local(const char *op, const char *payload, char *out, size_t out_len) {
    if (!op || !out || out_len == 0) return -1;
    /* Allow payload to reference a local remote-RAM slot name directly */
    const char *src = payload ? payload : "";
    const char *slot_buf = lookup_ram_slot_buf(src);
    if (slot_buf && slot_buf[0]) src = slot_buf;

    float vals[32];
    if (strcmp(op, "sum") == 0) {
        int n = parse_floats(src, vals, 32);
        float acc = 0.0f;
        for (int i = 0; i < n; i++) acc += vals[i];
        snprintf(out, out_len, "%.3f", acc);
        return 0;
    }
    if (strcmp(op, "avg") == 0) {
        int n = parse_floats(src, vals, 32);
        if (n <= 0) { snprintf(out, out_len, "0.000"); return 0; }
        float acc = 0.0f;
        for (int i = 0; i < n; i++) acc += vals[i];
        snprintf(out, out_len, "%.3f", acc / (float)n);
        return 0;
    }
    if (strcmp(op, "max") == 0) {
        int n = parse_floats(src, vals, 32);
        if (n <= 0) { snprintf(out, out_len, "0.000"); return 0; }
        float m = vals[0];
        for (int i = 1; i < n; i++) if (vals[i] > m) m = vals[i];
        snprintf(out, out_len, "%.3f", m);
        return 0;
    }
    if (strcmp(op, "argmax") == 0) {
        int n = parse_floats(src, vals, 32);
        if (n <= 0) { snprintf(out, out_len, "-1"); return 0; }
        int idx = 0;
        for (int i = 1; i < n; i++) if (vals[i] > vals[idx]) idx = i;
        snprintf(out, out_len, "%d", idx);
        return 0;
    }
    if (strcmp(op, "dot") == 0) {
        const char *sep = strchr(src, '|');
        if (!sep) { snprintf(out, out_len, "err_no_sep"); return -1; }
        float a[16], b[16];
        int na = parse_floats(src, a, 16);
        int nb = parse_floats(sep + 1, b, 16);
        int n = (na < nb) ? na : nb;
        float acc = 0.0f;
        for (int i = 0; i < n; i++) acc += a[i] * b[i];
        snprintf(out, out_len, "%.3f", acc);
        return 0;
    }
    if (strcmp(op, "conv3x3") == 0) {
        /* 3x3 edge-detect (Laplacian) kernel over 9 comma-separated pixel values */
        static const float k[9] = { 0, -1, 0, -1, 4, -1, 0, -1, 0 };
        int n = parse_floats(src, vals, 9);
        if (n < 9) { snprintf(out, out_len, "err_need_9"); return -1; }
        float acc = 0.0f;
        for (int i = 0; i < 9; i++) acc += vals[i] * k[i];
        snprintf(out, out_len, "%.3f", acc);
        return 0;
    }
    return -1;
}

#ifdef ESP_PLATFORM
static void on_espnow_recv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
    if (!info || !data || len != (int)sizeof(medo_mesh_pkt_t)) return;
    medo_mesh_pkt_t pkt;
    memcpy(&pkt, data, sizeof(pkt));
    medo_mesh_handle_packet(&pkt, info->src_addr);
}
#endif

int medo_mesh_init(medo_mesh_role_t role, uint8_t node_id) {
    s_role = role;
    s_node_id = node_id;
    if (!s_inited) {
        memset(s_peers, 0, sizeof(s_peers));
        memset(s_kv, 0, sizeof(s_kv));
        memset(s_trigs, 0, sizeof(s_trigs));
        memset(s_funcs, 0, sizeof(s_funcs));
        memset(s_ram_slots, 0, sizeof(s_ram_slots));
        memset(s_pending_acks, 0, sizeof(s_pending_acks));
#ifdef ESP_PLATFORM
        if (esp_now_init() == ESP_OK) {
            esp_now_register_recv_cb(on_espnow_recv);
            esp_now_peer_info_t bpeer = {0};
            memset(bpeer.peer_addr, 0xFF, 6);
            bpeer.ifidx = WIFI_IF_AP;
            bpeer.encrypt = false;
            esp_now_add_peer(&bpeer);
        }
#endif
        s_inited = true;
    }
    medo_mesh_ping(MEDO_MESH_BROADCAST);
    return 0;
}

int medo_mesh_set_transport(medo_mesh_transport_t transport) {
    s_transport = transport;
    return 0;
}

int medo_mesh_set_uart(int uart_port) {
    s_uart_port = uart_port;
    return 0;
}

int medo_mesh_set_role(medo_mesh_role_t role) {
    s_role = role;
    if (s_inited) {
        medo_mesh_ping(MEDO_MESH_BROADCAST);
    }
    return 0;
}

uint8_t medo_mesh_get_node_id(void) { return s_node_id; }
int     medo_mesh_get_role(void)    { return (int)s_role; }

int medo_mesh_peer_count(void) {
    int c = 0;
    for (int i = 0; i < MEDO_MESH_MAX_PEERS; i++) if (s_peers[i].active) c++;
    return c;
}

int medo_mesh_ping(uint8_t dst_id) {
    medo_mesh_pkt_t pkt;
    init_packet(&pkt, MESH_MSG_PING, dst_id, "role", role_name(s_role));
    return send_raw_packet(&pkt);
}

int medo_mesh_set_var(const char *key, const char *val, uint8_t dst_id) {
    kv_store_local(key, val);
    medo_mesh_pkt_t pkt;
    uint8_t flags = (dst_id != MEDO_MESH_BROADCAST) ? MEDO_MESH_FLAG_ACK_REQ : 0u;
    init_packet_ex(&pkt, MESH_MSG_VAR_SET, dst_id, key, val, flags);
    if (flags & MEDO_MESH_FLAG_ACK_REQ) track_pending_ack(&pkt);
    return send_raw_packet(&pkt);
}

int medo_mesh_get_var(const char *key, char *out, size_t out_len) {
    if (!key || !out || out_len == 0) return -1;
    out[0] = '\0';
    for (int i = 0; i < MEDO_MESH_MAX_KV; i++) {
        if (s_kv[i].used && strcmp(s_kv[i].key, key) == 0) {
            strncpy(out, s_kv[i].val, out_len - 1);
            out[out_len - 1] = '\0';
            return 0;
        }
    }
    return -1;
}

int medo_mesh_register_func(const char *name, medo_mesh_func_cb_t cb) {
    if (!name || !cb) return -1;
    for (int i = 0; i < MEDO_MESH_MAX_FUNCS; i++) {
        if (!s_funcs[i].used || strcmp(s_funcs[i].name, name) == 0) {
            s_funcs[i].used = true;
            strncpy(s_funcs[i].name, name, MEDO_MESH_KEY_LEN - 1);
            s_funcs[i].name[MEDO_MESH_KEY_LEN - 1] = '\0';
            s_funcs[i].cb = cb;
            return 0;
        }
    }
    return -1;
}

int medo_mesh_call_func(uint8_t dst_id, const char *name, const char *arg) {
    medo_mesh_pkt_t pkt;
    uint8_t flags = (dst_id != MEDO_MESH_BROADCAST) ? MEDO_MESH_FLAG_ACK_REQ : 0u;
    init_packet_ex(&pkt, MESH_MSG_FUNC_CALL, dst_id, name, arg ? arg : "", flags);
    if (flags & MEDO_MESH_FLAG_ACK_REQ) track_pending_ack(&pkt);
    return send_raw_packet(&pkt);
}

int medo_mesh_register_trigger(const char *event, medo_mesh_trigger_cb_t cb) {
    if (!event || !cb) return -1;
    for (int i = 0; i < MEDO_MESH_MAX_TRIG; i++) {
        if (!s_trigs[i].used || strcmp(s_trigs[i].name, event) == 0) {
            s_trigs[i].used = true;
            strncpy(s_trigs[i].name, event, MEDO_MESH_KEY_LEN - 1);
            s_trigs[i].name[MEDO_MESH_KEY_LEN - 1] = '\0';
            s_trigs[i].cb = cb;
            return 0;
        }
    }
    return -1;
}

int medo_mesh_trigger(uint8_t dst_id, const char *event, const char *payload) {
    medo_mesh_pkt_t pkt;
    uint8_t flags = (dst_id != MEDO_MESH_BROADCAST) ? MEDO_MESH_FLAG_ACK_REQ : 0u;
    init_packet_ex(&pkt, MESH_MSG_TRIGGER, dst_id, event, payload ? payload : "", flags);
    if (flags & MEDO_MESH_FLAG_ACK_REQ) track_pending_ack(&pkt);
    return send_raw_packet(&pkt);
}

int medo_mesh_handle_packet(const medo_mesh_pkt_t *pkt, const uint8_t *src_mac) {
    if (!pkt) return -1;
    if (pkt->magic[0] != MEDO_MESH_MAGIC0 || pkt->magic[1] != MEDO_MESH_MAGIC1) return -1;
    if (pkt->ver != MEDO_MESH_VERSION) return -1;
    if (medo_mesh_checksum(pkt) != pkt->checksum) return -1;
    if (pkt->src_id == s_node_id) return 0;

    /* Enforce keyed auth tag whenever a PSK is set on this node */
    if (s_psk[0]) {
        if (!(pkt->reserved & MEDO_MESH_FLAG_AUTH) ||
            medo_mesh_auth_tag(pkt, s_psk) != pkt->auth_tag) {
            return -2; /* Auth failed — drop spoofed packet */
        }
    }

    if (record_peer_and_check_dup(pkt->src_id, pkt->seq, src_mac)) {
        return 0; /* Duplicate packet dropped (hybrid UART+ESP-NOW loop guard) */
    }

    if (pkt->dst_id != MEDO_MESH_BROADCAST && pkt->dst_id != s_node_id) {
        return 0;
    }

    /* Send ACK when requested on unicast messages */
    if ((pkt->reserved & MEDO_MESH_FLAG_ACK_REQ) && pkt->dst_id == s_node_id && pkt->type != MESH_MSG_ACK) {
        char seq_str[12];
        snprintf(seq_str, sizeof(seq_str), "%u", (unsigned)pkt->seq);
        medo_mesh_pkt_t ack;
        init_packet(&ack, MESH_MSG_ACK, pkt->src_id, "ack", seq_str);
        send_raw_packet(&ack);
    }

    switch (pkt->type) {
        case MESH_MSG_ACK: {
            uint8_t ack_seq = (uint8_t)strtoul(pkt->val, NULL, 10);
            clear_pending_ack(ack_seq, pkt->src_id);
            break;
        }
        case MESH_MSG_PING: {
            medo_mesh_pkt_t pong;
            init_packet(&pong, MESH_MSG_PONG, pkt->src_id, "role", role_name(s_role));
            send_raw_packet(&pong);
            break;
        }
        case MESH_MSG_PONG: {
            for (int i = 0; i < MEDO_MESH_MAX_PEERS; i++) {
                if (s_peers[i].active && s_peers[i].node_id == pkt->src_id) {
                    if (strcmp(pkt->val, "sys_ruler") == 0) s_peers[i].role = MESH_ROLE_SYSTEM_RULER;
                    else if (strcmp(pkt->val, "ruler") == 0) s_peers[i].role = MESH_ROLE_RULER;
                    else if (strcmp(pkt->val, "worker") == 0) s_peers[i].role = MESH_ROLE_WORKER;
                    else s_peers[i].role = MESH_ROLE_PEER;
                    break;
                }
            }
            break;
        }
        case MESH_MSG_VAR_SET:
            kv_store_local(pkt->key, pkt->val);
            break;
        case MESH_MSG_VAR_GET: {
            char val[MEDO_MESH_VAL_LEN] = "";
            if (medo_mesh_get_var(pkt->key, val, sizeof(val)) == 0) {
                medo_mesh_pkt_t reply;
                init_packet(&reply, MESH_MSG_VAR_SET, pkt->src_id, pkt->key, val);
                send_raw_packet(&reply);
            }
            break;
        }
        case MESH_MSG_FUNC_CALL: {
            char res[MEDO_MESH_VAL_LEN] = "";
            for (int i = 0; i < MEDO_MESH_MAX_FUNCS; i++) {
                if (s_funcs[i].used && strcmp(s_funcs[i].name, pkt->key) == 0 && s_funcs[i].cb) {
                    s_funcs[i].cb(pkt->val, res, sizeof(res));
                    char ret_key[MEDO_MESH_KEY_LEN];
                    snprintf(ret_key, sizeof(ret_key), "ret_%.15s", pkt->key);
                    kv_store_local(ret_key, res);
                    medo_mesh_pkt_t reply;
                    init_packet(&reply, MESH_MSG_FUNC_RET, pkt->src_id, ret_key, res);
                    send_raw_packet(&reply);
                    break;
                }
            }
            break;
        }
        case MESH_MSG_FUNC_RET:
            kv_store_local(pkt->key, pkt->val);
            break;
        case MESH_MSG_TRIGGER: {
            for (int i = 0; i < MEDO_MESH_MAX_TRIG; i++) {
                if (s_trigs[i].used && strcmp(s_trigs[i].name, pkt->key) == 0 && s_trigs[i].cb) {
                    s_trigs[i].cb(pkt->key, pkt->val, pkt->src_id);
                }
            }
            char ev_key[MEDO_MESH_KEY_LEN];
            snprintf(ev_key, sizeof(ev_key), "ev_%.16s", pkt->key);
            kv_store_local(ev_key, pkt->val);
            break;
        }
        case MESH_MSG_STATS: {
            char sk[MEDO_MESH_KEY_LEN];
            snprintf(sk, sizeof(sk), "kb_%u", (unsigned)pkt->src_id);
            kv_store_local(sk, pkt->val);
            break;
        }
        case MESH_MSG_RAM_ALLOC: {
            uint32_t bytes = (uint32_t)strtoul(pkt->val, NULL, 10);
            medo_mesh_ram_alloc(s_node_id, pkt->key, bytes);
            break;
        }
        case MESH_MSG_RAM_WRITE:
            medo_mesh_ram_write(s_node_id, pkt->key, pkt->val);
            break;
        case MESH_MSG_RAM_READ: {
            const char *buf = lookup_ram_slot_buf(pkt->key);
            if (buf) {
                medo_mesh_pkt_t reply;
                init_packet(&reply, MESH_MSG_VAR_SET, pkt->src_id, pkt->key, buf);
                send_raw_packet(&reply);
            }
            break;
        }
        case MESH_MSG_RAM_FREE:
            medo_mesh_ram_free(s_node_id, pkt->key);
            break;
        case MESH_MSG_JOB_SUBMIT: {
            char res[MEDO_MESH_VAL_LEN] = "queued";
            /* 1) Try built-in math kernels (sum/avg/max/argmax/dot/conv3x3) */
            if (medo_mesh_job_exec_local(pkt->key, pkt->val, res, sizeof(res)) != 0) {
                /* 2) Fall back to registered custom function callbacks */
                for (int i = 0; i < MEDO_MESH_MAX_FUNCS; i++) {
                    if (s_funcs[i].used && strcmp(s_funcs[i].name, pkt->key) == 0 && s_funcs[i].cb) {
                        s_funcs[i].cb(pkt->val, res, sizeof(res));
                        break;
                    }
                }
            }
            char rk[MEDO_MESH_KEY_LEN];
            snprintf(rk, sizeof(rk), "job_%.15s", pkt->key);
            kv_store_local(rk, res);
            medo_mesh_pkt_t reply;
            init_packet(&reply, MESH_MSG_JOB_RESULT, pkt->src_id, rk, res);
            send_raw_packet(&reply);
            break;
        }
        case MESH_MSG_JOB_RESULT:
            kv_store_local(pkt->key, pkt->val);
            break;
        default:
            break;
    }
    return 0;
}

int medo_mesh_poll_uart(void) {
#ifdef ESP_PLATFORM
    size_t avail = 0;
    if (uart_get_buffered_data_len(s_uart_port, &avail) != ESP_OK || avail < sizeof(medo_mesh_pkt_t)) {
        return 0;
    }
    medo_mesh_pkt_t pkt;
    int n = uart_read_bytes(s_uart_port, (uint8_t *)&pkt, sizeof(pkt), 0);
    if (n == (int)sizeof(pkt)) {
        return medo_mesh_handle_packet(&pkt, NULL);
    }
#endif
    return 0;
}

int medo_mesh_send_stats(uint8_t dst_id) {
    char val[MEDO_MESH_VAL_LEN];
#ifdef ESP_PLATFORM
    uint32_t free_kb = (uint32_t)(esp_get_free_heap_size() / 1024u);
#else
    uint32_t free_kb = 190u;
#endif
    snprintf(val, sizeof(val), "%lu", (unsigned long)free_kb);
    medo_mesh_pkt_t pkt;
    init_packet(&pkt, MESH_MSG_STATS, dst_id, "free_kb", val);
    return send_raw_packet(&pkt);
}

uint8_t medo_mesh_pick_best_worker(void) {
    uint8_t best_id = 0;
    int32_t best_kb = -1;
    for (int i = 0; i < MEDO_MESH_MAX_PEERS; i++) {
        if (!s_peers[i].active) continue;
        char key[MEDO_MESH_KEY_LEN], v[16] = "0";
        snprintf(key, sizeof(key), "kb_%u", (unsigned)s_peers[i].node_id);
        medo_mesh_get_var(key, v, sizeof(v));
        int32_t kb = (int32_t)strtol(v, NULL, 10);
        if (s_peers[i].role == MESH_ROLE_WORKER) kb += 10000;
        if (kb > best_kb) {
            best_kb = kb;
            best_id = s_peers[i].node_id;
        }
    }
    return best_id;
}

int medo_mesh_ram_alloc(uint8_t dst_id, const char *slot, uint32_t bytes) {
    if (!slot || !slot[0]) return -1;
    if (bytes > MEDO_MESH_MAX_RAM_BYTES) bytes = MEDO_MESH_MAX_RAM_BYTES;
    if (dst_id == s_node_id) {
        for (int i = 0; i < MEDO_MESH_MAX_RAM_SLOTS; i++) {
            if (!s_ram_slots[i].used || strcmp(s_ram_slots[i].slot, slot) == 0) {
                if (s_ram_slots[i].buf) free(s_ram_slots[i].buf);
                s_ram_slots[i].buf = (char *)calloc(1, bytes + 1u);
                if (!s_ram_slots[i].buf) return -1;
                s_ram_slots[i].used = true;
                s_ram_slots[i].size = bytes;
                strncpy(s_ram_slots[i].slot, slot, MEDO_MESH_KEY_LEN - 1);
                s_ram_slots[i].slot[MEDO_MESH_KEY_LEN - 1] = '\0';
                return 0;
            }
        }
        return -1;
    }
    char sz_str[24];
    snprintf(sz_str, sizeof(sz_str), "%lu", (unsigned long)bytes);
    medo_mesh_pkt_t pkt;
    init_packet_ex(&pkt, MESH_MSG_RAM_ALLOC, dst_id, slot, sz_str, MEDO_MESH_FLAG_ACK_REQ);
    track_pending_ack(&pkt);
    return send_raw_packet(&pkt);
}

int medo_mesh_ram_write(uint8_t dst_id, const char *slot, const char *data) {
    if (!slot || !data) return -1;
    if (dst_id == s_node_id) {
        for (int i = 0; i < MEDO_MESH_MAX_RAM_SLOTS; i++) {
            if (s_ram_slots[i].used && strcmp(s_ram_slots[i].slot, slot) == 0 && s_ram_slots[i].buf) {
                strncpy(s_ram_slots[i].buf, data, s_ram_slots[i].size);
                s_ram_slots[i].buf[s_ram_slots[i].size] = '\0';
                return 0;
            }
        }
        return -1;
    }
    medo_mesh_pkt_t pkt;
    init_packet_ex(&pkt, MESH_MSG_RAM_WRITE, dst_id, slot, data, MEDO_MESH_FLAG_ACK_REQ);
    track_pending_ack(&pkt);
    return send_raw_packet(&pkt);
}

int medo_mesh_ram_read(uint8_t dst_id, const char *slot) {
    if (!slot) return -1;
    medo_mesh_pkt_t pkt;
    init_packet(&pkt, MESH_MSG_RAM_READ, dst_id, slot, "");
    return send_raw_packet(&pkt);
}

int medo_mesh_ram_free(uint8_t dst_id, const char *slot) {
    if (!slot) return -1;
    if (dst_id == s_node_id) {
        for (int i = 0; i < MEDO_MESH_MAX_RAM_SLOTS; i++) {
            if (s_ram_slots[i].used && strcmp(s_ram_slots[i].slot, slot) == 0) {
                if (s_ram_slots[i].buf) free(s_ram_slots[i].buf);
                memset(&s_ram_slots[i], 0, sizeof(s_ram_slots[i]));
                return 0;
            }
        }
        return -1;
    }
    medo_mesh_pkt_t pkt;
    init_packet_ex(&pkt, MESH_MSG_RAM_FREE, dst_id, slot, "", MEDO_MESH_FLAG_ACK_REQ);
    track_pending_ack(&pkt);
    return send_raw_packet(&pkt);
}

int medo_mesh_job_submit(uint8_t dst_id, const char *op, const char *payload) {
    if (!op || !op[0]) return -1;
    if (dst_id == 0) {
        dst_id = medo_mesh_pick_best_worker();
        if (dst_id == 0) dst_id = MEDO_MESH_BROADCAST;
    }
    medo_mesh_pkt_t pkt;
    uint8_t flags = (dst_id != MEDO_MESH_BROADCAST) ? MEDO_MESH_FLAG_ACK_REQ : 0u;
    init_packet_ex(&pkt, MESH_MSG_JOB_SUBMIT, dst_id, op, payload ? payload : "", flags);
    if (flags & MEDO_MESH_FLAG_ACK_REQ) track_pending_ack(&pkt);
    return send_raw_packet(&pkt);
}
