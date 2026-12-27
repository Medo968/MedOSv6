/**
 * MedoMesh — Multi-ESP32 Cooperative Cluster & Sharing System
 * =============================================================
 * Supports:
 *   - Ruler/Worker (1 coordinator + N workers) OR Peer Mesh (all equal)
 *   - Wireless via ESP-NOW (no Wi-Fi router needed, <2 ms latency)
 *   - Wired via framed UART (TX/RX/GND, magic "MM" + XOR checksum)
 *   - Hybrid mode (bridges wired + wireless ESP32s together)
 *   - Shared cluster KV data (`mesh_set` / `mesh_get`)
 *   - Remote function calls (`mesh_call`)
 *   - Cross-ESP event triggers (`mesh_trigger`)
 *
 * Static RAM footprint: ~1.6 KB total on classic ESP32 (320 KB DRAM).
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

static bool                  s_inited    = false;
static uint8_t               s_node_id   = 1;
static medo_mesh_role_t      s_role      = MESH_ROLE_PEER;
static medo_mesh_transport_t s_transport = MESH_TRANSPORT_BOTH;
static int                   s_uart_port = 1;
static uint8_t               s_seq       = 0;

static mesh_peer_t       s_peers[MEDO_MESH_MAX_PEERS];
static mesh_kv_t         s_kv[MEDO_MESH_MAX_KV];
static mesh_trig_entry_t s_trigs[MEDO_MESH_MAX_TRIG];
static mesh_func_entry_t s_funcs[MEDO_MESH_MAX_FUNCS];

static uint32_t mesh_now_ms(void) {
#ifdef ESP_PLATFORM
    return (uint32_t)(esp_timer_get_time() / 1000LL);
#else
    return 0;
#endif
}

uint8_t medo_mesh_checksum(const medo_mesh_pkt_t *pkt) {
    const uint8_t *b = (const uint8_t *)pkt;
    size_t n = sizeof(medo_mesh_pkt_t) - 1u;
    uint8_t x = 0;
    for (size_t i = 0; i < n; i++) x ^= b[i];
    return x;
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

static void init_packet(medo_mesh_pkt_t *pkt, uint8_t type, uint8_t dst_id,
                        const char *key, const char *val) {
    memset(pkt, 0, sizeof(*pkt));
    pkt->magic[0] = MEDO_MESH_MAGIC0;
    pkt->magic[1] = MEDO_MESH_MAGIC1;
    pkt->ver      = MEDO_MESH_VERSION;
    pkt->type     = type;
    pkt->src_id   = s_node_id;
    pkt->dst_id   = dst_id;
    pkt->seq      = ++s_seq;
    if (key) strncpy(pkt->key, key, MEDO_MESH_KEY_LEN - 1);
    if (val) strncpy(pkt->val, val, MEDO_MESH_VAL_LEN - 1);
    pkt->checksum = medo_mesh_checksum(pkt);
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

uint8_t medo_mesh_get_node_id(void) { return s_node_id; }
int     medo_mesh_get_role(void)    { return (int)s_role; }

int medo_mesh_peer_count(void) {
    int c = 0;
    for (int i = 0; i < MEDO_MESH_MAX_PEERS; i++) if (s_peers[i].active) c++;
    return c;
}

int medo_mesh_ping(uint8_t dst_id) {
    medo_mesh_pkt_t pkt;
    init_packet(&pkt, MESH_MSG_PING, dst_id, "role",
                s_role == MESH_ROLE_RULER ? "ruler" :
                s_role == MESH_ROLE_WORKER ? "worker" : "peer");
    return send_raw_packet(&pkt);
}

int medo_mesh_set_var(const char *key, const char *val, uint8_t dst_id) {
    kv_store_local(key, val);
    medo_mesh_pkt_t pkt;
    init_packet(&pkt, MESH_MSG_VAR_SET, dst_id, key, val);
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
    init_packet(&pkt, MESH_MSG_FUNC_CALL, dst_id, name, arg ? arg : "");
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
    init_packet(&pkt, MESH_MSG_TRIGGER, dst_id, event, payload ? payload : "");
    return send_raw_packet(&pkt);
}

int medo_mesh_handle_packet(const medo_mesh_pkt_t *pkt, const uint8_t *src_mac) {
    if (!pkt) return -1;
    if (pkt->magic[0] != MEDO_MESH_MAGIC0 || pkt->magic[1] != MEDO_MESH_MAGIC1) return -1;
    if (pkt->ver != MEDO_MESH_VERSION) return -1;
    if (medo_mesh_checksum(pkt) != pkt->checksum) return -1;
    if (pkt->src_id == s_node_id) return 0;

    if (record_peer_and_check_dup(pkt->src_id, pkt->seq, src_mac)) {
        return 0; /* Duplicate packet dropped (hybrid UART+ESP-NOW loop guard) */
    }

    if (pkt->dst_id != MEDO_MESH_BROADCAST && pkt->dst_id != s_node_id) {
        return 0;
    }

    switch (pkt->type) {
        case MESH_MSG_PING: {
            medo_mesh_pkt_t pong;
            init_packet(&pong, MESH_MSG_PONG, pkt->src_id, "role",
                        s_role == MESH_ROLE_RULER ? "ruler" :
                        s_role == MESH_ROLE_WORKER ? "worker" : "peer");
            send_raw_packet(&pong);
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
                    snprintf(ret_key, sizeof(ret_key), "ret_%s", pkt->key);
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
            snprintf(ev_key, sizeof(ev_key), "ev_%s", pkt->key);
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
            for (int i = 0; i < MEDO_MESH_MAX_RAM_SLOTS; i++) {
                if (s_ram_slots[i].used && strcmp(s_ram_slots[i].slot, pkt->key) == 0 && s_ram_slots[i].buf) {
                    medo_mesh_pkt_t reply;
                    init_packet(&reply, MESH_MSG_VAR_SET, pkt->src_id, pkt->key, s_ram_slots[i].buf);
                    send_raw_packet(&reply);
                    break;
                }
            }
            break;
        }
        case MESH_MSG_RAM_FREE:
            medo_mesh_ram_free(s_node_id, pkt->key);
            break;
        case MESH_MSG_JOB_SUBMIT: {
            /* Dispatch to registered compute function if present; otherwise store job & reply ack */
            char res[MEDO_MESH_VAL_LEN] = "queued";
            for (int i = 0; i < MEDO_MESH_MAX_FUNCS; i++) {
                if (s_funcs[i].used && strcmp(s_funcs[i].name, pkt->key) == 0 && s_funcs[i].cb) {
                    s_funcs[i].cb(pkt->val, res, sizeof(res));
                    break;
                }
            }
            char rk[MEDO_MESH_KEY_LEN];
            snprintf(rk, sizeof(rk), "job_%s", pkt->key);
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

/* ── Remote RAM slots & distributed CPU offload (zero static cost when unused) ── */
typedef struct {
    bool     used;
    char     slot[MEDO_MESH_KEY_LEN];
    uint32_t size;
    char    *buf;
} mesh_ram_slot_t;

static mesh_ram_slot_t s_ram_slots[MEDO_MESH_MAX_RAM_SLOTS];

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
        /* Prefer workers over system_ruler; fall back to any peer with highest free_kb */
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
    init_packet(&pkt, MESH_MSG_RAM_ALLOC, dst_id, slot, sz_str);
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
    init_packet(&pkt, MESH_MSG_RAM_WRITE, dst_id, slot, data);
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
    init_packet(&pkt, MESH_MSG_RAM_FREE, dst_id, slot, "");
    return send_raw_packet(&pkt);
}

int medo_mesh_job_submit(uint8_t dst_id, const char *op, const char *payload) {
    if (!op || !op[0]) return -1;
    if (dst_id == 0) {
        dst_id = medo_mesh_pick_best_worker();
        if (dst_id == 0) dst_id = MEDO_MESH_BROADCAST;
    }
    medo_mesh_pkt_t pkt;
    init_packet(&pkt, MESH_MSG_JOB_SUBMIT, dst_id, op, payload ? payload : "");
    return send_raw_packet(&pkt);
}
