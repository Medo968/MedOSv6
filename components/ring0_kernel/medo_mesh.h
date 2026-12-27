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
#define MEDO_MESH_VERSION     1u
#define MEDO_MESH_BROADCAST   0xFFu

#define MEDO_MESH_MAX_PEERS   8
#define MEDO_MESH_MAX_KV      12
#define MEDO_MESH_MAX_TRIG    8
#define MEDO_MESH_MAX_FUNCS   8
#define MEDO_MESH_KEY_LEN     20
#define MEDO_MESH_VAL_LEN     64

typedef enum {
    MESH_ROLE_PEER   = 0,  /* All ESP32s equal: cooperative sharing */
    MESH_ROLE_RULER  = 1,  /* Single coordinator node */
    MESH_ROLE_WORKER = 2,  /* Managed node reporting to ruler */
} medo_mesh_role_t;

typedef enum {
    MESH_TRANSPORT_ESPNOW = 1,  /* Wireless ESP-NOW (no router needed) */
    MESH_TRANSPORT_UART   = 2,  /* Wired UART TX/RX/GND link */
    MESH_TRANSPORT_BOTH   = 3,  /* Hybrid wireless + wired bridge */
} medo_mesh_transport_t;

typedef enum {
    MESH_MSG_PING      = 1,
    MESH_MSG_PONG      = 2,
    MESH_MSG_VAR_SET   = 3,
    MESH_MSG_VAR_GET   = 4,
    MESH_MSG_FUNC_CALL = 5,
    MESH_MSG_FUNC_RET  = 6,
    MESH_MSG_TRIGGER   = 7,
} medo_mesh_msg_type_t;

/* Compact fixed wire packet (~92 bytes — fits easily inside 250-byte ESP-NOW limit) */
typedef struct __attribute__((packed)) {
    uint8_t magic[2];
    uint8_t ver;
    uint8_t type;
    uint8_t src_id;
    uint8_t dst_id;
    uint8_t seq;
    uint8_t reserved;
    char    key[MEDO_MESH_KEY_LEN];
    char    val[MEDO_MESH_VAL_LEN];
    uint8_t checksum;
} medo_mesh_pkt_t;

typedef void (*medo_mesh_trigger_cb_t)(const char *event, const char *payload, uint8_t src_id);
typedef int  (*medo_mesh_func_cb_t)(const char *arg, char *out, size_t out_len);

/* Lifecycle & config */
int      medo_mesh_init(medo_mesh_role_t role, uint8_t node_id);
int      medo_mesh_set_transport(medo_mesh_transport_t transport);
int      medo_mesh_set_uart(int uart_port);
uint8_t  medo_mesh_get_node_id(void);
int      medo_mesh_get_role(void);
int      medo_mesh_peer_count(void);

/* Packet handling (call from ESP-NOW recv callback or UART RX poll task) */
uint8_t  medo_mesh_checksum(const medo_mesh_pkt_t *pkt);
int      medo_mesh_handle_packet(const medo_mesh_pkt_t *pkt, const uint8_t *src_mac);
int      medo_mesh_poll_uart(void);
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

#ifdef __cplusplus
}
#endif

#endif /* MEDO_MESH_H */
