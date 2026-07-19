/*
 * IT8951 e-paper timing controller
 *
 * This implements the 16-bit SPI/I80 bridge protocol used by Seeed_GFX.
 * Controller RAM and the retained e-paper image are intentionally separate.
 *
 * Copyright (c) 2026
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/display/it8951.h"
#include "hw/irq.h"
#include "hw/qdev-properties.h"
#include "migration/vmstate.h"
#include "qapi/error.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "ui/console.h"
#include "trace.h"

#define IT8951_DEFAULT_WIDTH       1872
#define IT8951_DEFAULT_HEIGHT      1404
#define IT8951_IMAGE_BASE          0x00100000
#define IT8951_RAM_SIZE            (16 * 1024 * 1024)

#define IT8951_CMD_SYS_RUN         0x0001
#define IT8951_CMD_STANDBY         0x0002
#define IT8951_CMD_SLEEP           0x0003
#define IT8951_CMD_REG_RD          0x0010
#define IT8951_CMD_REG_WR          0x0011
#define IT8951_CMD_LD_IMG          0x0020
#define IT8951_CMD_LD_IMG_AREA     0x0021
#define IT8951_CMD_LD_IMG_END      0x0022
#define IT8951_CMD_VCOM            0x0039
#define IT8951_CMD_TEMPERATURE     0x0040
#define IT8951_CMD_DPY_AREA        0x0034
#define IT8951_CMD_GET_DEV_INFO    0x0302

#define IT8951_REG_I80CPCR         0x0004
#define IT8951_REG_LISAR           0x0208
#define IT8951_REG_UP1SR           0x1138
#define IT8951_REG_LUTAFSR         0x1224
#define IT8951_REG_BGVR            0x1250

typedef enum IT8951WireState {
    WIRE_PREAMBLE,
    WIRE_COMMAND,
    WIRE_DATA,
    WIRE_READ_DUMMY,
    WIRE_READ,
} IT8951WireState;

struct IT8951State {
    SSIPeripheral parent_obj;

    QemuConsole *con;
    QEMUTimer *refresh_timer;
    qemu_irq hrdy;

    uint32_t width;
    uint32_t height;
    uint32_t refresh_delay_ms;
    bool byte_transfer;
    bool retain_ram_on_reset;

    bool reset_level;
    bool power_level;
    bool enable_level;
    bool asleep;
    bool refreshing;

    IT8951WireState wire_state;
    uint8_t wire_byte;
    bool have_wire_byte;
    uint16_t byte_response;

    uint16_t command;
    uint16_t args[8];
    unsigned arg_count;
    uint16_t read_fifo[32];
    unsigned read_count;
    unsigned read_pos;

    uint16_t i80cpcr;
    uint32_t lisar;
    uint32_t up1sr;
    uint16_t bgvr;
    uint16_t vcom;
    uint16_t temperature;

    bool image_loading;
    uint16_t image_format;
    uint16_t image_endian;
    uint16_t image_x;
    uint16_t image_y;
    uint16_t image_width;
    uint16_t image_height;
    uint32_t image_word;

    uint8_t *image_ram;
    uint32_t image_ram_size;
    uint8_t *visible;
    bool dirty;
    uint32_t dirty_x;
    uint32_t dirty_y;
    uint32_t dirty_w;
    uint32_t dirty_h;
    uint32_t pixel_count;
};

static bool it8951_ready(IT8951State *s)
{
    return s->reset_level && s->enable_level;
}

static void it8951_update_hrdy(IT8951State *s)
{
    qemu_set_irq(s->hrdy, it8951_ready(s));
}

static void it8951_clear_controller(IT8951State *s)
{
    s->wire_state = WIRE_PREAMBLE;
    s->have_wire_byte = false;
    s->command = 0;
    s->arg_count = 0;
    s->read_count = 0;
    s->read_pos = 0;
    s->i80cpcr = 0;
    s->lisar = IT8951_IMAGE_BASE;
    s->up1sr = 0;
    s->bgvr = 0x00ff;
    s->vcom = 1400;
    s->temperature = 25;
    s->asleep = false;
    s->image_loading = false;
    s->image_word = 0;
    if (s->image_ram && !s->retain_ram_on_reset) {
        memset(s->image_ram, 0xff, s->image_ram_size);
    }
}

static void it8951_gpio_reset(void *opaque, int n, int level)
{
    IT8951State *s = opaque;

    if (s->reset_level && !level) {
        it8951_clear_controller(s);
    }
    s->reset_level = level;
    trace_it8951_gpio("reset", level);
    it8951_update_hrdy(s);
}

static void it8951_gpio_power(void *opaque, int n, int level)
{
    IT8951State *s = opaque;

    s->power_level = level;
    trace_it8951_gpio("power", level);
    it8951_update_hrdy(s);
}

static void it8951_gpio_enable(void *opaque, int n, int level)
{
    IT8951State *s = opaque;

    if (s->enable_level && !level) {
        it8951_clear_controller(s);
    }
    s->enable_level = level;
    trace_it8951_gpio("enable", level);
    it8951_update_hrdy(s);
}

static uint16_t it8951_reg_read(IT8951State *s, uint16_t reg)
{
    uint16_t value;

    switch (reg) {
    case IT8951_REG_I80CPCR:
        value = s->i80cpcr;
        break;
    case IT8951_REG_LISAR:
        value = s->lisar;
        break;
    case IT8951_REG_LISAR + 2:
        value = s->lisar >> 16;
        break;
    case IT8951_REG_UP1SR:
        value = s->up1sr;
        break;
    case IT8951_REG_UP1SR + 2:
        value = s->up1sr >> 16;
        break;
    case IT8951_REG_BGVR:
        value = s->bgvr;
        break;
    case IT8951_REG_LUTAFSR:
        value = s->refreshing ? 0xffff : 0;
        break;
    default:
        value = 0;
        trace_it8951_unknown_register("read", reg, value);
        break;
    }
    trace_it8951_register_read(reg, value);
    return value;
}

static void it8951_reg_write(IT8951State *s, uint16_t reg, uint16_t value)
{
    switch (reg) {
    case IT8951_REG_I80CPCR:
        s->i80cpcr = value;
        break;
    case IT8951_REG_LISAR:
        s->lisar = (s->lisar & 0xffff0000) | value;
        break;
    case IT8951_REG_LISAR + 2:
        s->lisar = (s->lisar & 0xffff) | ((uint32_t)value << 16);
        break;
    case IT8951_REG_UP1SR:
        s->up1sr = (s->up1sr & 0xffff0000) | value;
        break;
    case IT8951_REG_UP1SR + 2:
        s->up1sr = (s->up1sr & 0xffff) | ((uint32_t)value << 16);
        break;
    case IT8951_REG_BGVR:
        s->bgvr = value;
        break;
    default:
        trace_it8951_unknown_register("write", reg, value);
        break;
    }
    trace_it8951_register_write(reg, value);
}

static void it8951_read_push(IT8951State *s, uint16_t value)
{
    if (s->read_count < ARRAY_SIZE(s->read_fifo)) {
        s->read_fifo[s->read_count++] = value;
    }
}

static void it8951_push_string(IT8951State *s, const char *str)
{
    unsigned i;

    for (i = 0; i < 8; i++) {
        uint8_t lo = str[i * 2] ? str[i * 2] : 0;
        uint8_t hi = lo && str[i * 2 + 1] ? str[i * 2 + 1] : 0;
        it8951_read_push(s, lo | (hi << 8));
        if (!lo || !hi) {
            i++;
            while (i < 8) {
                it8951_read_push(s, 0);
                i++;
            }
            break;
        }
    }
}

static void it8951_prepare_dev_info(IT8951State *s)
{
    s->read_count = s->read_pos = 0;
    it8951_read_push(s, s->width);
    it8951_read_push(s, s->height);
    it8951_read_push(s, IT8951_IMAGE_BASE & 0xffff);
    it8951_read_push(s, IT8951_IMAGE_BASE >> 16);
    it8951_push_string(s, "QEMU-IT8951-1.0");
    it8951_push_string(s, "QEMU-LUT-1.0");
}

static void it8951_finish_refresh(void *opaque)
{
    IT8951State *s = opaque;

    s->refreshing = false;
}

static void it8951_mark_dirty(IT8951State *s, uint32_t x, uint32_t y,
                              uint32_t w, uint32_t h)
{
    uint32_t x2 = x + w;
    uint32_t y2 = y + h;

    if (!w || !h) {
        return;
    }
    if (s->dirty) {
        x2 = MAX(x2, s->dirty_x + s->dirty_w);
        y2 = MAX(y2, s->dirty_y + s->dirty_h);
        x = MIN(x, s->dirty_x);
        y = MIN(y, s->dirty_y);
    }
    s->dirty = true;
    s->dirty_x = x;
    s->dirty_y = y;
    s->dirty_w = x2 - x;
    s->dirty_h = y2 - y;
}

static uint8_t it8951_ram_read(IT8951State *s, uint64_t address)
{
    return address < s->image_ram_size ? s->image_ram[address] : 0xff;
}

static void it8951_ram_write(IT8951State *s, uint64_t address, uint8_t value)
{
    if (address < s->image_ram_size) {
        s->image_ram[address] = value;
    }
}

static void it8951_refresh(IT8951State *s)
{
    uint32_t x = MIN((uint32_t)s->args[0], s->width);
    uint32_t y = MIN((uint32_t)s->args[1], s->height);
    uint32_t w = MIN((uint32_t)s->args[2], s->width - x);
    uint32_t h = MIN((uint32_t)s->args[3], s->height - y);
    uint32_t row;

    if (!s->power_level) {
        trace_it8951_refresh(x, y, w, h, s->args[4], 0);
        return;
    }

    for (row = 0; row < h; row++) {
        uint8_t *dst = s->visible + (y + row) * s->width + x;
        uint32_t col;

        if (s->up1sr & (1U << 18)) {
            uint8_t fg = (s->bgvr & 0xff) >> 4;
            uint8_t bg = (s->bgvr >> 8) >> 4;
            uint32_t stride = DIV_ROUND_UP(s->width, 8);

            for (col = 0; col < w; col++) {
                uint32_t pixel = x + col;
                uint64_t address = s->lisar + (uint64_t)(y + row) * stride +
                                   pixel / 8;
                uint8_t packed = it8951_ram_read(s, address);

                dst[col] = packed & (0x80 >> (pixel % 8)) ? fg : bg;
            }
        } else {
            uint32_t stride = DIV_ROUND_UP(s->width, 2);

            for (col = 0; col < w; col++) {
                uint32_t pixel = x + col;
                uint64_t address = s->lisar + (uint64_t)(y + row) * stride +
                                   pixel / 2;
                uint8_t packed = it8951_ram_read(s, address);

                dst[col] = pixel & 1 ? packed & 0xf : packed >> 4;
            }
        }
    }
    it8951_mark_dirty(s, x, y, w, h);
    s->refreshing = s->refresh_delay_ms != 0;
    if (s->refreshing) {
        timer_mod(s->refresh_timer,
                  qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) +
                  s->refresh_delay_ms);
    }
    trace_it8951_refresh(x, y, w, h, s->args[4], s->refresh_delay_ms);
}

static void it8951_store_byte_1bpp(IT8951State *s, uint32_t byte_index,
                                   uint8_t value)
{
    uint32_t row_bytes = s->image_width;
    uint32_t row = byte_index / row_bytes;
    uint32_t col_byte = byte_index % row_bytes;
    uint32_t y = (uint32_t)s->image_y + row;
    uint32_t stride = DIV_ROUND_UP(s->width, 8);
    uint64_t address;

    if (y >= s->height || s->image_x + col_byte >= stride) {
        return;
    }
    address = s->lisar + (uint64_t)y * stride + s->image_x + col_byte;
    it8951_ram_write(s, address, value);
}

static void it8951_store_byte_4bpp(IT8951State *s, uint32_t byte_index,
                                   uint8_t value)
{
    uint32_t row_bytes = DIV_ROUND_UP(s->image_width, 2);
    uint32_t row = byte_index / row_bytes;
    uint32_t col = (byte_index % row_bytes) * 2;
    uint32_t x = s->image_x + col;
    uint32_t y = s->image_y + row;
    uint32_t stride = DIV_ROUND_UP(s->width, 2);
    uint64_t address;
    uint8_t packed;

    if (y >= s->height || x >= s->width) {
        return;
    }
    address = s->lisar + (uint64_t)y * stride + x / 2;
    packed = it8951_ram_read(s, address);
    if (x & 1) {
        packed = (packed & 0xf0) | (value >> 4);
    } else {
        packed = (packed & 0x0f) | (value & 0xf0);
    }
    it8951_ram_write(s, address, packed);
    if (col + 1 < s->image_width && x + 1 < s->width) {
        x++;
        address = s->lisar + (uint64_t)y * stride + x / 2;
        packed = it8951_ram_read(s, address);
        if (x & 1) {
            packed = (packed & 0xf0) | (value & 0x0f);
        } else {
            packed = (packed & 0x0f) | ((value & 0x0f) << 4);
        }
        it8951_ram_write(s, address, packed);
    }
}

static void it8951_image_word(IT8951State *s, uint16_t value)
{
    uint32_t row_bytes;
    uint32_t words_per_row;
    uint32_t row;
    uint32_t word_in_row;
    uint32_t byte_base;

    if (s->image_format == 3) {
        row_bytes = s->image_width;
    } else if (s->image_format == 2) {
        row_bytes = DIV_ROUND_UP(s->image_width, 2);
    } else {
        return;
    }
    words_per_row = DIV_ROUND_UP(row_bytes, 2);
    row = s->image_word / words_per_row;
    word_in_row = s->image_word % words_per_row;
    if (row >= s->image_height) {
        return;
    }

    if (s->image_endian) {
        value = bswap16(value);
    }

    /* Seeed_GFX reverses the uint16_t words in every row before upload. */
    byte_base = row * row_bytes + (words_per_row - 1 - word_in_row) * 2;
    if (byte_base + 1 < (row + 1) * row_bytes) {
        if (s->image_format == 3) {
            it8951_store_byte_1bpp(s, byte_base, value >> 8);
            it8951_store_byte_1bpp(s, byte_base + 1, value);
        } else {
            it8951_store_byte_4bpp(s, byte_base, value >> 8);
            it8951_store_byte_4bpp(s, byte_base + 1, value);
        }
    } else {
        if (s->image_format == 3) {
            it8951_store_byte_1bpp(s, byte_base, value >> 8);
        } else {
            it8951_store_byte_4bpp(s, byte_base, value >> 8);
        }
    }
    s->image_word++;
}

static void it8951_start_image(IT8951State *s)
{
    s->image_endian = s->args[0] >> 8;
    s->image_format = (s->args[0] >> 4) & 3;
    s->image_x = s->args[1];
    s->image_y = s->args[2];
    s->image_width = s->args[3];
    s->image_height = s->args[4];
    s->image_word = 0;
    s->image_loading = true;
    trace_it8951_image_load_start(s->image_x, s->image_y, s->image_width,
                                  s->image_height, s->image_format,
                                  s->image_endian, s->lisar);
}

static unsigned it8951_expected_args(uint16_t command)
{
    switch (command) {
    case IT8951_CMD_REG_RD:
        return 1;
    case IT8951_CMD_REG_WR:
        return 2;
    case IT8951_CMD_LD_IMG:
        return 1;
    case IT8951_CMD_LD_IMG_AREA:
    case IT8951_CMD_DPY_AREA:
        return 5;
    default:
        return 0;
    }
}

static void it8951_command(IT8951State *s, uint16_t command)
{
    s->command = command;
    s->arg_count = 0;
    s->read_count = s->read_pos = 0;
    trace_it8951_command(command);

    switch (command) {
    case IT8951_CMD_SYS_RUN:
        s->asleep = false;
        break;
    case IT8951_CMD_STANDBY:
    case IT8951_CMD_SLEEP:
        s->asleep = true;
        break;
    case IT8951_CMD_LD_IMG_END:
        trace_it8951_image_load_end(s->image_word);
        s->image_loading = false;
        break;
    case IT8951_CMD_GET_DEV_INFO:
        it8951_prepare_dev_info(s);
        break;
    case IT8951_CMD_REG_RD:
    case IT8951_CMD_REG_WR:
    case IT8951_CMD_LD_IMG:
    case IT8951_CMD_LD_IMG_AREA:
    case IT8951_CMD_DPY_AREA:
    case IT8951_CMD_VCOM:
    case IT8951_CMD_TEMPERATURE:
        break;
    default:
        trace_it8951_unknown_command(command);
        break;
    }
}

static void it8951_data(IT8951State *s, uint16_t value)
{
    unsigned expected = it8951_expected_args(s->command);

    if (s->image_loading && s->command == IT8951_CMD_LD_IMG_AREA &&
        s->arg_count >= 5) {
        it8951_image_word(s, value);
        return;
    }
    if (s->arg_count < ARRAY_SIZE(s->args)) {
        s->args[s->arg_count++] = value;
    }

    if (expected && s->arg_count == expected) {
        switch (s->command) {
        case IT8951_CMD_REG_RD:
            it8951_read_push(s, it8951_reg_read(s, s->args[0]));
            break;
        case IT8951_CMD_REG_WR:
            it8951_reg_write(s, s->args[0], s->args[1]);
            break;
        case IT8951_CMD_LD_IMG:
            s->image_endian = s->args[0] >> 8;
            s->image_format = (s->args[0] >> 4) & 3;
            break;
        case IT8951_CMD_LD_IMG_AREA:
            it8951_start_image(s);
            break;
        case IT8951_CMD_DPY_AREA:
            it8951_refresh(s);
            break;
        default:
            break;
        }
    } else if (s->command == IT8951_CMD_VCOM) {
        if (s->arg_count == 1 && value == 0) {
            it8951_read_push(s, s->vcom);
        } else if (s->arg_count == 2 && s->args[0] == 2) {
            s->vcom = value;
        }
    } else if (s->command == IT8951_CMD_TEMPERATURE) {
        if (s->arg_count == 1 && value == 0) {
            it8951_read_push(s, s->temperature);
        } else if (s->arg_count == 2 && s->args[0] == 1) {
            s->temperature = value;
        }
    }
}

static uint16_t it8951_response(IT8951State *s)
{
    if (s->wire_state == WIRE_READ && s->read_pos < s->read_count) {
        return s->read_fifo[s->read_pos++];
    }
    return 0;
}

static void it8951_wire_word(IT8951State *s, uint16_t value)
{
    switch (s->wire_state) {
    case WIRE_PREAMBLE:
        switch (value) {
        case 0x6000:
            s->wire_state = WIRE_COMMAND;
            break;
        case 0x0000:
            s->wire_state = WIRE_DATA;
            break;
        case 0x1000:
            s->wire_state = WIRE_READ_DUMMY;
            break;
        default:
            trace_it8951_malformed("bad preamble", value);
            break;
        }
        break;
    case WIRE_COMMAND:
        it8951_command(s, value);
        s->wire_state = WIRE_PREAMBLE;
        break;
    case WIRE_DATA:
        it8951_data(s, value);
        break;
    case WIRE_READ_DUMMY:
        s->wire_state = WIRE_READ;
        break;
    case WIRE_READ:
        break;
    }
}

static uint32_t it8951_transfer(SSIPeripheral *dev, uint32_t value)
{
    IT8951State *s = IT8951(dev);
    uint16_t response;

    if (!it8951_ready(s)) {
        return s->byte_transfer ? 0xff : 0xffff;
    }
    if (!s->byte_transfer) {
        response = it8951_response(s);
        it8951_wire_word(s, value);
        return response;
    }

    if (!s->have_wire_byte) {
        s->wire_byte = value;
        s->byte_response = it8951_response(s);
        s->have_wire_byte = true;
        return s->byte_response >> 8;
    }
    s->have_wire_byte = false;
    it8951_wire_word(s, ((uint16_t)s->wire_byte << 8) | (value & 0xff));
    return s->byte_response & 0xff;
}

static int it8951_set_cs(SSIPeripheral *dev, bool level)
{
    IT8951State *s = IT8951(dev);

    /* SSI passes the electrical level; this device has active-low CS. */
    if (!level) {
        s->wire_state = WIRE_PREAMBLE;
        s->have_wire_byte = false;
        trace_it8951_transaction("start");
    } else {
        if (s->have_wire_byte || (s->wire_state == WIRE_COMMAND)) {
            trace_it8951_malformed("partial transaction", s->wire_state);
        }
        trace_it8951_transaction("end");
        s->have_wire_byte = false;
    }
    return 0;
}

static void it8951_gfx_update(void *opaque)
{
    IT8951State *s = opaque;
    DisplaySurface *surface = qemu_console_surface(s->con);
    uint32_t x, y;

    if (!s->dirty || surface_bits_per_pixel(surface) != 32) {
        return;
    }
    for (y = s->dirty_y; y < s->dirty_y + s->dirty_h; y++) {
        uint32_t *dst = (uint32_t *)(surface_data(surface) +
                                    y * surface_stride(surface));
        for (x = s->dirty_x; x < s->dirty_x + s->dirty_w; x++) {
            uint8_t gray = (s->visible[y * s->width + x] & 0xf) * 17;
            dst[x] = (gray << 16) | (gray << 8) | gray;
        }
    }
    dpy_gfx_update(s->con, s->dirty_x, s->dirty_y,
                   s->dirty_w, s->dirty_h);
    s->dirty = false;
}

static void it8951_invalidate(void *opaque)
{
    IT8951State *s = opaque;

    s->dirty = true;
    s->dirty_x = s->dirty_y = 0;
    s->dirty_w = s->width;
    s->dirty_h = s->height;
}

static const GraphicHwOps it8951_gfx_ops = {
    .invalidate = it8951_invalidate,
    .gfx_update = it8951_gfx_update,
};

static void it8951_reset(DeviceState *dev)
{
    IT8951State *s = IT8951(dev);

    timer_del(s->refresh_timer);
    s->refreshing = false;
    s->reset_level = false;
    s->power_level = false;
    s->enable_level = false;
    it8951_clear_controller(s);
    it8951_update_hrdy(s);
}

static void it8951_realize(SSIPeripheral *dev, Error **errp)
{
    IT8951State *s = IT8951(dev);
    DeviceState *d = DEVICE(dev);
    size_t pixels;

    if (!s->width || !s->height || s->width > UINT16_MAX ||
        s->height > UINT16_MAX ||
        (uint64_t)s->width * s->height > UINT32_MAX) {
        error_setg(errp, "invalid IT8951 panel dimensions %ux%u",
                   s->width, s->height);
        return;
    }
    pixels = (size_t)s->width * s->height;
    s->pixel_count = pixels;
    s->image_ram_size = IT8951_RAM_SIZE;
    s->image_ram = g_malloc(s->image_ram_size);
    s->visible = g_malloc(pixels);
    memset(s->image_ram, 0xff, s->image_ram_size);
    memset(s->visible, 0xf, pixels);

    s->refresh_timer = timer_new_ms(QEMU_CLOCK_VIRTUAL,
                                    it8951_finish_refresh, s);
    s->con = graphic_console_init(d, 0, &it8951_gfx_ops, s);
    qemu_console_resize(s->con, s->width, s->height);

    qdev_init_gpio_in_named(d, it8951_gpio_reset, IT8951_GPIO_RESET, 1);
    qdev_init_gpio_in_named(d, it8951_gpio_power, IT8951_GPIO_POWER, 1);
    qdev_init_gpio_in_named(d, it8951_gpio_enable, IT8951_GPIO_ENABLE, 1);
    qdev_init_gpio_out_named(d, &s->hrdy, IT8951_GPIO_HRDY, 1);
    it8951_clear_controller(s);
    it8951_invalidate(s);
}

static void it8951_unrealize(DeviceState *dev)
{
    IT8951State *s = IT8951(dev);

    timer_free(s->refresh_timer);
    g_free(s->image_ram);
    g_free(s->visible);
}

static int it8951_post_load(void *opaque, int version_id)
{
    IT8951State *s = opaque;

    if (s->pixel_count != (uint64_t)s->width * s->height ||
        s->image_ram_size != IT8951_RAM_SIZE) {
        return -EINVAL;
    }
    /* Timed refresh state is not architecturally visible beyond LUTAFSR. */
    s->refreshing = false;
    it8951_update_hrdy(s);
    it8951_invalidate(s);
    return 0;
}

static const VMStateDescription vmstate_it8951 = {
    .name = TYPE_IT8951,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = it8951_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_SSI_PERIPHERAL(parent_obj, IT8951State),
        VMSTATE_BOOL(asleep, IT8951State),
        VMSTATE_BOOL(reset_level, IT8951State),
        VMSTATE_BOOL(power_level, IT8951State),
        VMSTATE_BOOL(enable_level, IT8951State),
        VMSTATE_UINT16(i80cpcr, IT8951State),
        VMSTATE_UINT32(lisar, IT8951State),
        VMSTATE_UINT32(up1sr, IT8951State),
        VMSTATE_UINT16(bgvr, IT8951State),
        VMSTATE_UINT16(vcom, IT8951State),
        VMSTATE_UINT16(temperature, IT8951State),
        VMSTATE_UINT32(image_ram_size, IT8951State),
        VMSTATE_UINT32(pixel_count, IT8951State),
        VMSTATE_VBUFFER_UINT32(image_ram, IT8951State, 1, NULL,
                               image_ram_size),
        VMSTATE_VBUFFER_UINT32(visible, IT8951State, 1, NULL,
                               pixel_count),
        VMSTATE_END_OF_LIST()
    },
};

static const Property it8951_properties[] = {
    DEFINE_PROP_UINT32("width", IT8951State, width, IT8951_DEFAULT_WIDTH),
    DEFINE_PROP_UINT32("height", IT8951State, height, IT8951_DEFAULT_HEIGHT),
    DEFINE_PROP_UINT32("refresh-delay-ms", IT8951State, refresh_delay_ms, 0),
    DEFINE_PROP_BOOL("byte-transfer", IT8951State, byte_transfer, true),
    DEFINE_PROP_BOOL("retain-ram-on-reset", IT8951State,
                     retain_ram_on_reset, false),
};

static void it8951_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    SSIPeripheralClass *ssc = SSI_PERIPHERAL_CLASS(klass);

    ssc->realize = it8951_realize;
    ssc->transfer = it8951_transfer;
    ssc->set_cs = it8951_set_cs;
    ssc->cs_polarity = SSI_CS_LOW;
    dc->unrealize = it8951_unrealize;
    dc->vmsd = &vmstate_it8951;
    device_class_set_legacy_reset(dc, it8951_reset);
    device_class_set_props(dc, it8951_properties);
    set_bit(DEVICE_CATEGORY_DISPLAY, dc->categories);
}

static const TypeInfo it8951_info = {
    .name = TYPE_IT8951,
    .parent = TYPE_SSI_PERIPHERAL,
    .instance_size = sizeof(IT8951State),
    .class_init = it8951_class_init,
};

static void it8951_register_types(void)
{
    type_register_static(&it8951_info);
}

type_init(it8951_register_types)
