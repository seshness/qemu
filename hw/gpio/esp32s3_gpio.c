/*
 * ESP32-S3 GPIO emulation
 *
 * Copyright (c) 2023 Espressif Systems (Shanghai) Co. Ltd.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 or
 * (at your option) any later version.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/error-report.h"
#include "qapi/error.h"
#include "hw/hw.h"
#include "hw/sysbus.h"
#include "hw/registerfields.h"
#include "hw/irq.h"
#include "hw/qdev-properties.h"
#include "hw/gpio/esp32s3_gpio.h"

#define ESP32S3_GPIO_HIGH_MASK ((1ULL << (ESP32S3_GPIO_PIN_COUNT - 32)) - 1)
#define ESP32S3_GPIO_ALL_MASK  ((1ULL << ESP32S3_GPIO_PIN_COUNT) - 1)

static void esp32s3_gpio_update_outputs(ESP32S3GPIOState *s)
{
    uint64_t level = s->output & s->output_enable;
    uint64_t changed = level ^ s->driven_level;

    while (changed) {
        unsigned int pin = ctz64(changed);

        qemu_set_irq(s->output_lines[pin], extract64(level, pin, 1));
        changed &= changed - 1;
    }
    s->driven_level = level;
}

static uint64_t esp32s3_gpio_read(void *opaque, hwaddr addr,
                                  unsigned int size)
{
    ESP32S3GPIOState *s = ESP32S3_GPIO(opaque);
    uint64_t pin_level = (s->input & ~s->output_enable) |
                         (s->output & s->output_enable);

    switch (addr) {
    case A_ESP32S3_GPIO_OUT:
        return (uint32_t)s->output;
    case A_ESP32S3_GPIO_OUT1:
        return (s->output >> 32) & ESP32S3_GPIO_HIGH_MASK;
    case A_ESP32S3_GPIO_ENABLE:
        return (uint32_t)s->output_enable;
    case A_ESP32S3_GPIO_ENABLE1:
        return (s->output_enable >> 32) & ESP32S3_GPIO_HIGH_MASK;
    case A_GPIO_STRAP:
        return s->parent.strap_mode;
    case A_ESP32S3_GPIO_IN:
        return (uint32_t)pin_level;
    case A_ESP32S3_GPIO_IN1:
        return (pin_level >> 32) & ESP32S3_GPIO_HIGH_MASK;
    default:
        return 0;
    }
}

static void esp32s3_gpio_write(void *opaque, hwaddr addr,
                               uint64_t value, unsigned int size)
{
    ESP32S3GPIOState *s = ESP32S3_GPIO(opaque);
    uint64_t high_value = (value & ESP32S3_GPIO_HIGH_MASK) << 32;

    switch (addr) {
    case A_ESP32S3_GPIO_OUT:
        s->output = deposit64(s->output, 0, 32, value);
        break;
    case A_ESP32S3_GPIO_OUT_W1TS:
        s->output |= (uint32_t)value;
        break;
    case A_ESP32S3_GPIO_OUT_W1TC:
        s->output &= ~(uint64_t)(uint32_t)value;
        break;
    case A_ESP32S3_GPIO_OUT1:
        s->output = deposit64(s->output, 32,
                              ESP32S3_GPIO_PIN_COUNT - 32, value);
        break;
    case A_ESP32S3_GPIO_OUT1_W1TS:
        s->output |= high_value;
        break;
    case A_ESP32S3_GPIO_OUT1_W1TC:
        s->output &= ~high_value;
        break;
    case A_ESP32S3_GPIO_ENABLE:
        s->output_enable = deposit64(s->output_enable, 0, 32, value);
        break;
    case A_ESP32S3_GPIO_ENABLE_W1TS:
        s->output_enable |= (uint32_t)value;
        break;
    case A_ESP32S3_GPIO_ENABLE_W1TC:
        s->output_enable &= ~(uint64_t)(uint32_t)value;
        break;
    case A_ESP32S3_GPIO_ENABLE1:
        s->output_enable = deposit64(s->output_enable, 32,
                                     ESP32S3_GPIO_PIN_COUNT - 32, value);
        break;
    case A_ESP32S3_GPIO_ENABLE1_W1TS:
        s->output_enable |= high_value;
        break;
    case A_ESP32S3_GPIO_ENABLE1_W1TC:
        s->output_enable &= ~high_value;
        break;
    default:
        return;
    }

    s->output &= ESP32S3_GPIO_ALL_MASK;
    s->output_enable &= ESP32S3_GPIO_ALL_MASK;
    esp32s3_gpio_update_outputs(s);
}

static const MemoryRegionOps esp32s3_gpio_ops = {
    .read = esp32s3_gpio_read,
    .write = esp32s3_gpio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
};

static void esp32s3_gpio_set_input(void *opaque, int pin, int level)
{
    ESP32S3GPIOState *s = ESP32S3_GPIO(opaque);

    s->input = deposit64(s->input, pin, 1, !!level);
}

static void esp32s3_gpio_reset_hold(Object *obj, ResetType type)
{
    ESP32S3GPIOState *s = ESP32S3_GPIO(obj);

    s->output = 0;
    s->output_enable = 0;
    esp32s3_gpio_update_outputs(s);
}

static void esp32s3_gpio_init(Object *obj)
{
    ESP32S3GPIOState *s = ESP32S3_GPIO(obj);

    /* Set the default value for the property */
    object_property_set_int(obj, "strap_mode", ESP32S3_STRAP_MODE_FLASH_BOOT,
                            &error_fatal);

    /* The parent creates this region; install the S3-specific register map. */
    s->parent.iomem.ops = &esp32s3_gpio_ops;
    s->parent.iomem.opaque = s;

    qdev_init_gpio_in_named(DEVICE(obj), esp32s3_gpio_set_input,
                            ESP32S3_GPIO_INPUT, ESP32S3_GPIO_PIN_COUNT);
    qdev_init_gpio_out_named(DEVICE(obj), s->output_lines,
                             ESP32S3_GPIO_OUTPUT, ESP32S3_GPIO_PIN_COUNT);
}

/* If we need to override any function from the parent (reset, realize, ...), it shall be done
 * in this class_init function */
static void esp32s3_gpio_class_init(ObjectClass *klass, void *data)
{
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    rc->phases.hold = esp32s3_gpio_reset_hold;
}

static const TypeInfo esp32s3_gpio_info = {
    .name = TYPE_ESP32S3_GPIO,
    .parent = TYPE_ESP32_GPIO,
    .instance_size = sizeof(ESP32S3GPIOState),
    .instance_init = esp32s3_gpio_init,
    .class_init = esp32s3_gpio_class_init,
    .class_size = sizeof(ESP32S3GPIOClass),
};

static void esp32s3_gpio_register_types(void)
{
    type_register_static(&esp32s3_gpio_info);
}

type_init(esp32s3_gpio_register_types)
