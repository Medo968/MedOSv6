#ifndef MEDO_MESH_H
#define MEDO_MESH_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MEDO_MESH_MAGIC0      0x4Du  /* 'M' */
#define MEDO_MESH_MAGIC1      0x4Du  /* 'M' */
#define MEDO_MESH_VERSION     2u
#define MEDO_MESH_BROADCAST   0xFFu

#define MEDO_MESH_MAX_PEERS   8
#define MEDO_MESH_MAX_KV      12
#define MEDO_MESH_MAX_TRIG    8
#define MEDO_MESH_MAX_FUNCS   8
#define MEDO_MESH_KEY_LEN     20
#define MEDO_MESH_VAL_LEN     64

#define MEDO_MESH_MAX_PENDING_ACKS 6
#define MEDO_MESH_ACK_TIMEOUT_MS   250u
#define MEDO_MESH_ACK_MAX_RETRIES  3u

/* Packet flags (stored in pkt.reserved) */
#define MEDO_MESH_FLAG_AUTH    0x01u  /* auth_tag holds keyed FNV-1a MAC */
#define MEDO_MESH_FLAG_ACK_REQ 0x02u  /* sender expects MESH_MSG_ACK */

typedef enum {
    MESH_ROLE_PEER         = 0,  /* All ESP32s equal: cooperative sharing */
    MESH_ROLE_RULER        = 1,  /* Coordinator node (can also run jobs) */
    MESH_ROLE_WORKER       = 2,  /* Dedicated job worker (minimal OS overhead) */
    MESH_ROLE_SYSTEM_RULER = 3,  /* Dedicated system/Web IDE/sensor ruler */
} medo_mesh_role_t;

typedef enum {
    MESH_TRANSPORT_ESPNOW = 1,  /* Wireless ESP-NOW (no router needed) */
    MESH_TRANSPORT_UART   = 2,  /* Wired UART TX/RX/GND link */
    MESH_TRANSPORT_BOTH   = 3,  /* Hybrid wireless + wired bridge */
} medo_mesh_transport_t;

typedef enum {
    MESH_MSG_PING       = 1,
    MESH_MSG_PONG       = 2,
    MESH_MSG_VAR_SET    = 3,
    MESH_MSG_VAR_GET    = 4,
    MESH_MSG_FUNC_CALL  = 5,
    MESH_MSG_FUNC_RET   = 6,
    MESH_MSG_TRIGGER    = 7,
    /* Remote RAM slots (worker heap paging for tensors/frames/buffers) */
    MESH_MSG_RAM_ALLOC  = 8,
    MESH_MSG_RAM_WRITE  = 9,
    MESH_MSG_RAM_READ   = 10,
    MESH_MSG_RAM_FREE   = 11,
    /* Distributed CPU offload & least-loaded scheduling */
    MESH_MSG_JOB_SUBMIT = 12,
    MESH_MSG_JOB_RESULT = 13,
    MESH_MSG_STATS      = 14,
    /* Reliability ACK */
    MESH_MSG_ACK        = 15,
} medo_mesh_msg_type_t;

#define MEDO_MESH_MAX_RAM_SLOTS 4
#define MEDO_MESH_MAX_RAM_BYTES (16u * 1024u)

/* Compact fixed wire packet (~97 bytes — fits easily inside 250-byte ESP-NOW limit) */
typedef struct __attribute__((packed)) {
    uint8_t  magic[2];
    uint8_t  ver;
    uint8_t  type;
    uint8_t  src_id;
    uint8_t  dst_id;
    uint8_t  seq;
    uint8_t  reserved;   /* MEDO_MESH_FLAG_* bitmask */
    char     key[MEDO_MESH_KEY_LEN];
    char     val[MEDO_MESH_VAL_LEN];
    uint32_t auth_tag;   /* Optional keyed integrity tag when PSK is configured */
    uint8_t  checksum;
} medo_mesh_pkt_t;

typedef void (*medo_mesh_trigger_cb_t)(const char *event, const char *payload, uint8_t src_id);
typedef int  (*medo_mesh_func_cb_t)(const char *arg, char *out, size_t out_len);

/* Lifecycle & config */
int      medo_mesh_init(medo_mesh_role_t role, uint8_t node_id);
int      medo_mesh_set_transport(medo_mesh_transport_t transport);
int      medo_mesh_set_uart(int uart_port);
int      medo_mesh_set_psk(const char *psk);
int      medo_mesh_set_role(medo_mesh_role_t role);
uint8_t  medo_mesh_get_node_id(void);
int      medo_mesh_get_role(void);
int      medo_mesh_peer_count(void);

/* Packet handling & reliability */
uint8_t  medo_mesh_checksum(const medo_mesh_pkt_t *pkt);
uint32_t medo_mesh_auth_tag(const medo_mesh_pkt_t *pkt, const char *psk);
int      medo_mesh_handle_packet(const medo_mesh_pkt_t *pkt, const uint8_t *src_mac);
int      medo_mesh_poll_uart(void);
int      medo_mesh_poll_acks(void);
int      medo_mesh_pending_acks(void);
int      medo_mesh_ping(uint8_t dst_id);

/* Data sharing (replicated KV table across cluster) */
int      medo_mesh_set_var(const char *key, const char *val, uint8_t dst_id);
int      medo_mesh_get_var(const char *key, char *out, size_t out_len);

/* Remote function registration & invocation */
int      medo_mesh_register_func(const char *name, medo_mesh_func_cb_t cb);
int      medo_mesh_call_func(uint8_t dst_id, const char *name, const char *arg);

/* Cross-ESP event triggers */
int      medo_mesh_register_trigger(const char *event, medo_mesh_trigger_cb_t cb);
int      medo_mesh_trigger(uint8_t dst_id, const char *event, const char *payload);

/* Remote RAM sharing (store/fetch buffers in another ESP32's free heap) */
int      medo_mesh_ram_alloc(uint8_t dst_id, const char *slot, uint32_t bytes);
int      medo_mesh_ram_write(uint8_t dst_id, const char *slot, const char *data);
int      medo_mesh_ram_read(uint8_t dst_id, const char *slot);
int      medo_mesh_ram_free(uint8_t dst_id, const char *slot);

/* Distributed CPU offload & built-in worker math kernels */
int      medo_mesh_send_stats(uint8_t dst_id);
uint8_t  medo_mesh_pick_best_worker(void);
int      medo_mesh_job_submit(uint8_t dst_id, const char *op, const char *payload);
int      medo_mesh_job_exec_local(const char *op, const char *payload, char *out, size_t out_len);

#ifdef __cplusplus
}
#endif

#endif /* MEDO_MESH_H */
