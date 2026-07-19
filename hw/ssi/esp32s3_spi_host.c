/*
 * ESP32-S3 general-purpose SPI host
 *
 * Copyright (c) 2026
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 or later.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/ssi/esp32s3_spi_host.h"
#include "hw/ssi/ssi.h"
#include "hw/resettable.h"
#include "trace.h"

#define SPI_USER_DOUTDIN       (1U << 0)
#define SPI_USER_USR_MOSI      (1U << 27)
#define SPI_USER_USR_MISO      (1U << 28)
#define SPI_CTRL_RD_BIT_ORDER  (3U << 23)
#define SPI_CTRL_WR_BIT_ORDER  (3U << 25)
#define SPI_MS_DLEN_MASK       0x3ffffU

static uint8_t esp32s3_spi_host_reverse8(uint8_t value)
{
    value = (value >> 4) | (value << 4);
    value = ((value & 0xcc) >> 2) | ((value & 0x33) << 2);
    return ((value & 0xaa) >> 1) | ((value & 0x55) << 1);
}

static uint8_t esp32s3_spi_host_buffer_get(ESP32S3SpiHostState *s,
                                           uint32_t byte)
{
    uint32_t reg = ESP32S3_SPI_HOST_W0 / 4 + byte / 4;

    return extract32(s->regs[reg], (byte & 3) * 8, 8);
}

static void esp32s3_spi_host_buffer_set(ESP32S3SpiHostState *s,
                                        uint32_t byte, uint8_t value)
{
    uint32_t reg = ESP32S3_SPI_HOST_W0 / 4 + byte / 4;

    s->regs[reg] = deposit32(s->regs[reg], (byte & 3) * 8, 8, value);
}

static void esp32s3_spi_host_transfer(ESP32S3SpiHostState *s)
{
    uint32_t user = s->regs[ESP32S3_SPI_HOST_USER / 4];
    uint32_t ctrl = s->regs[ESP32S3_SPI_HOST_CTRL / 4];
    uint32_t bitlen = (s->regs[ESP32S3_SPI_HOST_MS_DLEN / 4] &
                       SPI_MS_DLEN_MASK) + 1;
    bool tx = user & SPI_USER_USR_MOSI;
    bool rx = user & SPI_USER_USR_MISO;
    bool full_duplex = user & SPI_USER_DOUTDIN;
    uint32_t bytes;

    if (bitlen > ESP32S3_SPI_HOST_BUF_WORDS * 32) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "esp32s3 SPI host: transfer length %u exceeds CPU buffer\n",
                      bitlen);
        bitlen = ESP32S3_SPI_HOST_BUF_WORDS * 32;
    }

    bytes = DIV_ROUND_UP(bitlen, 8);
    trace_esp32s3_spi_host_transaction_start();
    trace_esp32s3_spi_host_transfer(bitlen, tx, rx, full_duplex);

    for (uint32_t i = 0; i < bytes; i++) {
        uint8_t out = tx ? esp32s3_spi_host_buffer_get(s, i) : 0;
        uint8_t in;

        if (ctrl & SPI_CTRL_WR_BIT_ORDER) {
            out = esp32s3_spi_host_reverse8(out);
        }
        in = ssi_transfer(s->spi, out);
        if (ctrl & SPI_CTRL_RD_BIT_ORDER) {
            in = esp32s3_spi_host_reverse8(in);
        }
        if (rx || full_duplex) {
            esp32s3_spi_host_buffer_set(s, i, in);
        }
    }
    trace_esp32s3_spi_host_transaction_end();
}

static uint64_t esp32s3_spi_host_read(void *opaque, hwaddr addr,
                                      unsigned int size)
{
    ESP32S3SpiHostState *s = ESP32S3_SPI_HOST(opaque);
    uint32_t value;

    if (addr >= ESP32S3_SPI_HOST_IO_SIZE || (addr & 3)) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "esp32s3 SPI host: invalid read at 0x%" HWADDR_PRIx "\n",
                      addr);
        return 0;
    }

    value = s->regs[addr / 4];
    trace_esp32s3_spi_host_read(addr, value);
    return value;
}

static void esp32s3_spi_host_write(void *opaque, hwaddr addr,
                                   uint64_t value, unsigned int size)
{
    ESP32S3SpiHostState *s = ESP32S3_SPI_HOST(opaque);
    uint32_t val = value;

    if (addr >= ESP32S3_SPI_HOST_IO_SIZE || (addr & 3)) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "esp32s3 SPI host: invalid write at 0x%" HWADDR_PRIx "\n",
                      addr);
        return;
    }

    trace_esp32s3_spi_host_write(addr, val);

    if (addr == ESP32S3_SPI_HOST_CMD) {
        /* UPDATE only latches configuration and completes synchronously. */
        s->regs[addr / 4] = val & ~(ESP32S3_SPI_HOST_CMD_UPDATE |
                                    ESP32S3_SPI_HOST_CMD_USR);
        if (val & ESP32S3_SPI_HOST_CMD_USR) {
            esp32s3_spi_host_transfer(s);
        }
        return;
    }

    s->regs[addr / 4] = val;
}

static const MemoryRegionOps esp32s3_spi_host_ops = {
    .read = esp32s3_spi_host_read,
    .write = esp32s3_spi_host_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
};

static void esp32s3_spi_host_reset_hold(Object *obj, ResetType type)
{
    ESP32S3SpiHostState *s = ESP32S3_SPI_HOST(obj);

    memset(s->regs, 0, sizeof(s->regs));
    s->regs[ESP32S3_SPI_HOST_USER1 / 4] = (23U << 27) | 7U;
    s->regs[ESP32S3_SPI_HOST_USER2 / 4] = 7U << 28;
    s->regs[ESP32S3_SPI_HOST_MISC / 4] = 0x3f;
    s->regs[ESP32S3_SPI_HOST_DATE / 4] = 0x2101180;
}

static void esp32s3_spi_host_init(Object *obj)
{
    ESP32S3SpiHostState *s = ESP32S3_SPI_HOST(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &esp32s3_spi_host_ops, s,
                          TYPE_ESP32S3_SPI_HOST,
                          ESP32S3_SPI_HOST_IO_SIZE);
    sysbus_init_mmio(sbd, &s->iomem);
    s->spi = ssi_create_bus(DEVICE(s), "spi");
}

static void esp32s3_spi_host_class_init(ObjectClass *klass, void *data)
{
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    rc->phases.hold = esp32s3_spi_host_reset_hold;
}

static const TypeInfo esp32s3_spi_host_info = {
    .name = TYPE_ESP32S3_SPI_HOST,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ESP32S3SpiHostState),
    .instance_init = esp32s3_spi_host_init,
    .class_init = esp32s3_spi_host_class_init,
};

static void esp32s3_spi_host_register_types(void)
{
    type_register_static(&esp32s3_spi_host_info);
}

type_init(esp32s3_spi_host_register_types)
