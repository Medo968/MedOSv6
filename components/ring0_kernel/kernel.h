#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#define MEDOS_VERSION_STR     "6.0.0"
#define MEDOS_MAX_ALLOCS      64
#define MEDOS_FS_MOUNT_POINT  "/"
#define MEDOS_FS_LABEL        "spiffs"
#define MEDOS_MAX_FILES       16
#define MEDOS_MAX_PATH        128
#define MEDOS_MAX_FILE_SIZE   (16 * 1024)
#define MEDOS_TERM_BUF_SIZE   1024

/* ─── Ring 2 runtimes ─── */
typedef enum {
    RING2_RUNTIME_NONE     = 0,
    RING2_RUNTIME_MEDO     = 1,
    RING2_RUNTIME_MEDO_MAX = 2,
} ring2_runtime_t;

typedef struct {
    esp_err_t (*init)(void);
    esp_err_t (*exec)(const char *code, char *out_buf, size_t out_len);
    void      (*deinit)(void);
    const char *name;
    const char *ext;
} ring2_runtime_ops_t;

/* ─── Kernel state ─── */
typedef struct {
    bool              initialized;
    ring2_runtime_t   active_runtime;
    uint32_t          boot_count;
    uint32_t          uptime_ms;
    void             *alloc_table[MEDOS_MAX_ALLOCS];
    uint32_t          alloc_sizes[MEDOS_MAX_ALLOCS];
    uint16_t          alloc_count;
    uint32_t          heap_used;
} medos_kernel_t;

/* ─── Lifecycle API ─── */
esp_err_t medos_kernel_init(void);
void medos_kernel_tick(void);
void medos_kernel_shutdown(void);
const medos_kernel_t *medos_kernel_state(void);

/* ─── Thread-safe Memory API ─── */
void *medos_malloc(size_t size, const char *tag);
void medos_free(void *ptr);
void *medos_realloc(void *ptr, size_t new_size);
uint32_t medos_mem_used(void);
uint32_t medos_mem_free(void);

/* ─── Shared Terminal Ring Buffer (1 KB, thread-safe) ─── */
void medos_terminal_append(const char *text);
size_t medos_terminal_drain(char *out, size_t max_len);
void medos_terminal_clear(void);
void medos_log_output(const char *text);

/* ─── Cooperative Script Stop ─── */
void medos_ring2_request_stop(void);
void medos_ring2_clear_stop(void);
bool medos_ring2_should_stop(void);

/* ─── File System API ─── */
esp_err_t medos_fs_mount(void);
esp_err_t medos_fs_unmount(void);
esp_err_t medos_fs_read(const char *path, char *buf, size_t buf_len, size_t *out_len);
esp_err_t medos_fs_write(const char *path, const char *buf, size_t len);
esp_err_t medos_fs_delete(const char *path);
esp_err_t medos_fs_list_json(char *out_json, size_t out_len);
bool medos_fs_exists(const char *path);
int32_t medos_fs_size(const char *path);

/* ─── Ring 2 Runtime API ─── */
void medos_ring2_register(ring2_runtime_t rt, const ring2_runtime_ops_t *ops);
esp_err_t medos_ring2_start(ring2_runtime_t rt);
esp_err_t medos_ring2_stop(void);
esp_err_t medos_ring2_switch(ring2_runtime_t rt);
esp_err_t medos_ring2_exec(const char *code, char *out_buf, size_t out_len);
esp_err_t medos_ring2_exec_main(void);
const char *medos_ring2_name(ring2_runtime_t rt);

esp_err_t medos_load_ring1(void);

/* ─── Syscalls ─── */
typedef enum {
    SYSCALL_PIN_MODE     = 0x01,
    SYSCALL_PIN_WRITE    = 0x02,
    SYSCALL_PIN_READ     = 0x03,
    SYSCALL_PWM_SET      = 0x04,
    SYSCALL_I2C_WRITE    = 0x05,
    SYSCALL_I2C_READ     = 0x06,
    SYSCALL_SPI_TRANSFER = 0x07,
    SYSCALL_UART_WRITE   = 0x08,
    SYSCALL_DELAY_MS     = 0x09,
    SYSCALL_MILLIS       = 0x0A,
    SYSCALL_MEM_INFO     = 0x0B,
    SYSCALL_FS_READ      = 0x0C,
    SYSCALL_FS_WRITE     = 0x0D,
    SYSCALL_LOG          = 0x0E,
    SYSCALL_UART_READ    = 0x0F,
    SYSCALL_CPU_INFO     = 0x10,
    SYSCALL_SYS_INFO     = 0x11,
} syscall_id_t;

typedef struct {
    uint32_t cpu_mhz;
    uint32_t cores;
    uint32_t uptime_ms;
    uint32_t ram_used;
    uint32_t ram_free;
    uint32_t ram_total;
    uint32_t ram_min_free;
    uint32_t ram_largest_block;
    uint32_t dram_used;
    uint32_t dram_free;
    uint32_t dram_total;
    uint32_t sram_used;
    uint32_t sram_free;
    uint32_t sram_total;
    uint32_t psram_free;
    uint32_t psram_total;
    uint32_t storage_used;
    uint32_t storage_free;
    uint32_t storage_total;
    uint32_t flash_size;
} medos_sys_info_t;

typedef struct {
    syscall_id_t id;
    uint32_t     arg0;
    uint32_t     arg1;
    uint32_t     arg2;
    const void  *data_in;
    void        *data_out;
    size_t       data_len;
} syscall_args_t;

int32_t medos_syscall(syscall_args_t *args);
