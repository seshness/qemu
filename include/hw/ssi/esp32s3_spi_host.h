/*
 * ESP32-S3 general-purpose SPI host
 *
 * Copyright (c) 2026
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 or later.
 */

#ifndef HW_SSI_ESP32S3_SPI_HOST_H
#define HW_SSI_ESP32S3_SPI_HOST_H

#include "hw/sysbus.h"
#include "hw/ssi/ssi.h"

#define TYPE_ESP32S3_SPI_HOST "ssi.esp32s3.spi-host"
OBJECT_DECLARE_SIMPLE_TYPE(ESP32S3SpiHostState, ESP32S3_SPI_HOST)

#define ESP32S3_SPI_HOST_IO_SIZE 0x100
#define ESP32S3_SPI_HOST_REGS (ESP32S3_SPI_HOST_IO_SIZE / sizeof(uint32_t))
#define ESP32S3_SPI_HOST_BUF_WORDS 16

struct ESP32S3SpiHostState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    SSIBus *spi;
    uint32_t regs[ESP32S3_SPI_HOST_REGS];
};

/* ESP32-S3 GP-SPI register offsets used by CPU-controlled transfers. */
#define ESP32S3_SPI_HOST_CMD       0x000
#define ESP32S3_SPI_HOST_ADDR      0x004
#define ESP32S3_SPI_HOST_CTRL      0x008
#define ESP32S3_SPI_HOST_CLOCK     0x00c
#define ESP32S3_SPI_HOST_USER      0x010
#define ESP32S3_SPI_HOST_USER1     0x014
#define ESP32S3_SPI_HOST_USER2     0x018
#define ESP32S3_SPI_HOST_MS_DLEN   0x01c
#define ESP32S3_SPI_HOST_MISC      0x020
#define ESP32S3_SPI_HOST_DMA_CONF  0x030
#define ESP32S3_SPI_HOST_W0        0x098
#define ESP32S3_SPI_HOST_W15       0x0d4
#define ESP32S3_SPI_HOST_SLAVE     0x0e0
#define ESP32S3_SPI_HOST_CLK_GATE  0x0e8
#define ESP32S3_SPI_HOST_DATE      0x0f0

#define ESP32S3_SPI_HOST_CMD_USR    (1U << 24)
#define ESP32S3_SPI_HOST_CMD_UPDATE (1U << 23)

#endif
