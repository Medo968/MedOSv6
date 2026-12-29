#ifndef MEDO_EXT_RAM_H
#define MEDO_EXT_RAM_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * MedOS v6 — External RAM / FPGA DDR2 & DDR3 Bridge
 * ==================================================
 * Classic ESP32 has no native DDR2/DDR3 controller. To use DDR2 or DDR3
 * memory, attach an FPGA board (acting as the DDR2/DDR3 controller) over
 * SPI or UART using the compact 8-byte framed command protocol below:
 *
 *   Request header:  [0xDD][cmd][addr_be32][len_be16][payload...][xor_cs]
 *   Commands:
 *     0x01 INFO  -> replies [0xDD][0x81][total_bytes_be32][xor_cs]
 *     0x02 WRITE -> writes len bytes to DDR address addr, replies [0xDD][0x82][status][xor_cs]
 *     0x03 READ  -> reads len bytes from DDR address addr, replies [0xDD][0x83][len_be16][data...][xor_cs]
 *
 * Also supports auto-detecting native SPI PSRAM (ESP32-WROVER / S3, etc.).
 */

#define EXT_RAM_MAGIC        0xDDu
#define EXT_RAM_CMD_INFO     0x01u
#define EXT_RAM_CMD_WRITE    0x02u
#define EXT_RAM_CMD_READ     0x03u
#define EXT_RAM_MAX_XFER     256u

typedef enum {
    EXT_RAM_NONE      = 0,
    EXT_RAM_PSRAM     = 1,  /* Native SPI PSRAM (MALLOC_CAP_SPIRAM) */
    EXT_RAM_FPGA_SPI  = 2,  /* DDR2/DDR3 behind an FPGA bridge over SPI */
    EXT_RAM_FPGA_UART = 3,  /* DDR2/DDR3 behind an FPGA bridge over UART */
} ext_ram_mode_t;

int            ext_ram_init(ext_ram_mode_t mode, int port_or_cs);
ext_ram_mode_t ext_ram_get_mode(void);
const char    *ext_ram_mode_name(void);
uint32_t       ext_ram_total_bytes(void);
int            ext_ram_write(uint32_t addr, const uint8_t *data, uint16_t len);
int            ext_ram_read(uint32_t addr, uint8_t *out, uint16_t len);

#ifdef __cplusplus
}
#endif

#endif /* MEDO_EXT_RAM_H */
