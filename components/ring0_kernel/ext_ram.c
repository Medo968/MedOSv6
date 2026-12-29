/**
 * MedOS v6 — External RAM / FPGA DDR2 & DDR3 Bridge Implementation
 * Zero static buffer overhead when unused; uses tiny stack frames for paging.
 */

#include "ext_ram.h"
#include <string.h>
#include <stdio.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "driver/uart.h"
#include "driver/spi_master.h"
#endif

static ext_ram_mode_t s_mode        = EXT_RAM_NONE;
static int            s_port_or_cs  = 1;     /* UART port (default 1) or SPI CS pin */
static uint32_t       s_total_bytes = 0;

#ifdef ESP_PLATFORM
static spi_device_handle_t s_spi_dev = NULL;
#endif

static uint8_t xor_bytes(const uint8_t *buf, size_t n) {
    uint8_t x = 0;
    for (size_t i = 0; i < n; i++) x ^= buf[i];
    return x;
}

static void put_be32(uint8_t *dst, uint32_t v) {
    dst[0] = (uint8_t)(v >> 24);
    dst[1] = (uint8_t)(v >> 16);
    dst[2] = (uint8_t)(v >> 8);
    dst[3] = (uint8_t)(v);
}

static uint32_t get_be32(const uint8_t *src) {
    return ((uint32_t)src[0] << 24) |
           ((uint32_t)src[1] << 16) |
           ((uint32_t)src[2] << 8)  |
           ((uint32_t)src[3]);
}

static void put_be16(uint8_t *dst, uint16_t v) {
    dst[0] = (uint8_t)(v >> 8);
    dst[1] = (uint8_t)(v);
}

static int fpga_query_info(void) {
#ifdef ESP_PLATFORM
    uint8_t hdr[8];
    hdr[0] = EXT_RAM_MAGIC;
    hdr[1] = EXT_RAM_CMD_INFO;
    put_be32(&hdr[2], 0);
    put_be16(&hdr[6], 0);
    uint8_t cs = xor_bytes(hdr, sizeof(hdr));

    if (s_mode == EXT_RAM_FPGA_UART) {
        uart_write_bytes(s_port_or_cs, (const char *)hdr, sizeof(hdr));
        uart_write_bytes(s_port_or_cs, (const char *)&cs, 1);
        uint8_t rsp[7] = {0};
        int n = uart_read_bytes(s_port_or_cs, rsp, sizeof(rsp), pdMS_TO_TICKS(100));
        if (n == (int)sizeof(rsp) && rsp[0] == EXT_RAM_MAGIC && rsp[1] == 0x81u &&
            xor_bytes(rsp, 6) == rsp[6]) {
            s_total_bytes = get_be32(&rsp[2]);
            return 0;
        }
        return -1;
    }
    if (s_mode == EXT_RAM_FPGA_SPI && s_spi_dev) {
        uint8_t tx[16] = {0};
        uint8_t rx[16] = {0};
        memcpy(tx, hdr, sizeof(hdr));
        tx[8] = cs;
        spi_transaction_t t;
        memset(&t, 0, sizeof(t));
        t.length = sizeof(tx) * 8u;
        t.tx_buffer = tx;
        t.rx_buffer = rx;
        if (spi_device_transmit(s_spi_dev, &t) == ESP_OK &&
            rx[9] == EXT_RAM_MAGIC && rx[10] == 0x81u &&
            xor_bytes(&rx[9], 6) == rx[15]) {
            s_total_bytes = get_be32(&rx[11]);
            return 0;
        }
        return -1;
    }
#endif
    return -1;
}

int ext_ram_init(ext_ram_mode_t mode, int port_or_cs) {
    s_mode = mode;
    s_port_or_cs = port_or_cs;
    s_total_bytes = 0;

    if (mode == EXT_RAM_PSRAM) {
#ifdef ESP_PLATFORM
        s_total_bytes = (uint32_t)heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
        return (s_total_bytes > 0) ? 0 : -1;
#else
        return -1;
#endif
    }

    if (mode == EXT_RAM_FPGA_UART) {
        return fpga_query_info();
    }

    if (mode == EXT_RAM_FPGA_SPI) {
#ifdef ESP_PLATFORM
        if (!s_spi_dev) {
            spi_device_interface_config_t devcfg;
            memset(&devcfg, 0, sizeof(devcfg));
            devcfg.clock_speed_hz = 10 * 1000 * 1000; /* 10 MHz safe default */
            devcfg.mode = 0;
            devcfg.spics_io_num = port_or_cs;
            devcfg.queue_size = 1;
            if (spi_bus_add_device(SPI2_HOST, &devcfg, &s_spi_dev) != ESP_OK) {
                return -1;
            }
        }
#endif
        return fpga_query_info();
    }

    return 0;
}

ext_ram_mode_t ext_ram_get_mode(void) { return s_mode; }

const char *ext_ram_mode_name(void) {
    switch (s_mode) {
        case EXT_RAM_PSRAM:     return "psram";
        case EXT_RAM_FPGA_SPI:  return "fpga_spi";
        case EXT_RAM_FPGA_UART: return "fpga_uart";
        default:                return "none";
    }
}

uint32_t ext_ram_total_bytes(void) { return s_total_bytes; }

int ext_ram_write(uint32_t addr, const uint8_t *data, uint16_t len) {
    if (!data || len == 0) return -1;
    if (len > EXT_RAM_MAX_XFER) len = EXT_RAM_MAX_XFER;

#ifdef ESP_PLATFORM
    if (s_mode == EXT_RAM_FPGA_UART) {
        uint8_t hdr[8];
        hdr[0] = EXT_RAM_MAGIC;
        hdr[1] = EXT_RAM_CMD_WRITE;
        put_be32(&hdr[2], addr);
        put_be16(&hdr[6], len);
        uint8_t cs = xor_bytes(hdr, sizeof(hdr)) ^ xor_bytes(data, len);

        uart_write_bytes(s_port_or_cs, (const char *)hdr, sizeof(hdr));
        uart_write_bytes(s_port_or_cs, (const char *)data, len);
        uart_write_bytes(s_port_or_cs, (const char *)&cs, 1);

        uint8_t rsp[4] = {0};
        int n = uart_read_bytes(s_port_or_cs, rsp, sizeof(rsp), pdMS_TO_TICKS(100));
        return (n == 4 && rsp[0] == EXT_RAM_MAGIC && rsp[1] == 0x82u &&
                xor_bytes(rsp, 3) == rsp[3] && rsp[2] == 0) ? 0 : -1;
    }

    if (s_mode == EXT_RAM_FPGA_SPI && s_spi_dev) {
        uint8_t buf[8 + EXT_RAM_MAX_XFER + 1];
        buf[0] = EXT_RAM_MAGIC;
        buf[1] = EXT_RAM_CMD_WRITE;
        put_be32(&buf[2], addr);
        put_be16(&buf[6], len);
        memcpy(&buf[8], data, len);
        buf[8 + len] = xor_bytes(buf, 8u + len);
        spi_transaction_t t;
        memset(&t, 0, sizeof(t));
        t.length = (size_t)(9u + len) * 8u;
        t.tx_buffer = buf;
        return (spi_device_transmit(s_spi_dev, &t) == ESP_OK) ? 0 : -1;
    }
#else
    (void)addr;
#endif
    return -1;
}

int ext_ram_read(uint32_t addr, uint8_t *out, uint16_t len) {
    if (!out || len == 0) return -1;
    if (len > EXT_RAM_MAX_XFER) len = EXT_RAM_MAX_XFER;

#ifdef ESP_PLATFORM
    if (s_mode == EXT_RAM_FPGA_UART) {
        uint8_t hdr[8];
        hdr[0] = EXT_RAM_MAGIC;
        hdr[1] = EXT_RAM_CMD_READ;
        put_be32(&hdr[2], addr);
        put_be16(&hdr[6], len);
        uint8_t cs = xor_bytes(hdr, sizeof(hdr));

        uart_write_bytes(s_port_or_cs, (const char *)hdr, sizeof(hdr));
        uart_write_bytes(s_port_or_cs, (const char *)&cs, 1);

        uint8_t rhdr[4] = {0};
        if (uart_read_bytes(s_port_or_cs, rhdr, 4, pdMS_TO_TICKS(100)) != 4) return -1;
        if (rhdr[0] != EXT_RAM_MAGIC || rhdr[1] != 0x83u) return -1;
        uint16_t rlen = (uint16_t)(((uint16_t)rhdr[2] << 8) | rhdr[3]);
        if (rlen > len) rlen = len;
        if (uart_read_bytes(s_port_or_cs, out, rlen, pdMS_TO_TICKS(100)) != (int)rlen) return -1;
        uint8_t rcs = 0;
        if (uart_read_bytes(s_port_or_cs, &rcs, 1, pdMS_TO_TICKS(50)) != 1) return -1;
        return (rcs == (xor_bytes(rhdr, 4) ^ xor_bytes(out, rlen))) ? (int)rlen : -1;
    }

    if (s_mode == EXT_RAM_FPGA_SPI && s_spi_dev) {
        uint8_t tx[9 + EXT_RAM_MAX_XFER] = {0};
        uint8_t rx[9 + EXT_RAM_MAX_XFER] = {0};
        tx[0] = EXT_RAM_MAGIC;
        tx[1] = EXT_RAM_CMD_READ;
        put_be32(&tx[2], addr);
        put_be16(&tx[6], len);
        tx[8] = xor_bytes(tx, 8);
        spi_transaction_t t;
        memset(&t, 0, sizeof(t));
        t.length = (size_t)(9u + len) * 8u;
        t.tx_buffer = tx;
        t.rx_buffer = rx;
        if (spi_device_transmit(s_spi_dev, &t) != ESP_OK) return -1;
        memcpy(out, &rx[9], len);
        return (int)len;
    }
#else
    (void)addr;
#endif
    return -1;
}
