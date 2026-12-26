#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ─── Wireless Host-Side AOT Native Module Format ("MNA1") ─── */
#define MEDOS_NATIVE_MAGIC     0x31414E4Du  /* "MNA1" little-endian */
#define MEDOS_NATIVE_VERSION   1u
#define MEDOS_NATIVE_MAX_SIZE  (12u * 1024u)

typedef struct __attribute__((packed)) {
    uint32_t magic;        /* MEDOS_NATIVE_MAGIC */
    uint16_t version;      /* MEDOS_NATIVE_VERSION */
    uint16_t flags;        /* Reserved (0) */
    uint32_t code_size;    /* Bytes of raw Xtensa/RISC-V code following header */
    uint32_t entry_offset; /* Byte offset of entry function within code blob */
    uint32_t crc32;        /* IEEE CRC32 over the code blob bytes */
} medos_native_hdr_t;

/* ─── Stable Ring 0 C ABI passed to loaded native modules ─── */
typedef struct {
    uint32_t version;
    int32_t (*pin_mode)(int pin, int mode);       /* mode: 0=in, 1=out */
    int32_t (*pin_write)(int pin, int level);
    int32_t (*pin_read)(int pin);
    int32_t (*pwm_set)(int channel, int duty, int pin);
    void    (*delay_ms)(uint32_t ms);
    uint32_t (*millis)(void);
    uint32_t (*mem_free)(void);
    int32_t (*fs_read)(const char *path, char *buf, size_t max_len);
    int32_t (*fs_write)(const char *path, const char *data, size_t len);
    void    (*log)(const char *msg);
    bool    (*should_stop)(void);
} medos_native_api_t;

typedef int32_t (*medos_native_entry_t)(const medos_native_api_t *api);

/* Fill the Ring 0 API jump table for native modules / JIT code */
void medos_native_get_api(medos_native_api_t *out_api);

/* Validate, load into IRAM (MALLOC_CAP_EXEC), execute, and free a native module */
esp_err_t medos_native_exec_blob(const uint8_t *blob, size_t blob_len, int32_t *out_ret);

#ifdef __cplusplus
}
#endif
