/*
 * QTests for the ESP32-S3 GPIO and general-purpose SPI3 peripherals
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define GPIO_BASE              0x60004000
#define GPIO_OUT               0x004
#define GPIO_OUT_W1TS          0x008
#define GPIO_OUT_W1TC          0x00c
#define GPIO_OUT1              0x010
#define GPIO_OUT1_W1TS         0x014
#define GPIO_OUT1_W1TC         0x018
#define GPIO_ENABLE            0x020
#define GPIO_ENABLE_W1TS       0x024
#define GPIO_ENABLE_W1TC       0x028
#define GPIO_ENABLE1           0x02c
#define GPIO_ENABLE1_W1TS      0x030
#define GPIO_ENABLE1_W1TC      0x034
#define GPIO_STRAP             0x038
#define GPIO_IN                0x03c
#define GPIO_IN1               0x040

#define SPI3_BASE              0x60025000
#define SPI_CMD                0x000
#define SPI_CTRL               0x008
#define SPI_USER               0x010
#define SPI_USER1              0x014
#define SPI_USER2              0x018
#define SPI_MS_DLEN            0x01c
#define SPI_MISC               0x020
#define SPI_W0                 0x098
#define SPI_W15                0x0d4
#define SPI_DATE               0x0f0

#define SPI_CMD_USR            (1U << 24)
#define SPI_CMD_UPDATE         (1U << 23)

static QTestState *esp32s3_qtest_init(void)
{
    return qtest_init("-M esp32s3");
}

static void test_gpio_output_set_clear(void)
{
    QTestState *qts = esp32s3_qtest_init();

    qtest_writel(qts, GPIO_BASE + GPIO_OUT, 0x00000c00);
    qtest_writel(qts, GPIO_BASE + GPIO_OUT_W1TS, 0x00201000);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_OUT), ==,
                    0x00201c00);

    qtest_writel(qts, GPIO_BASE + GPIO_OUT_W1TC, 0x00001400);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_OUT), ==,
                    0x00200800);

    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE, 0x00000400);
    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE_W1TS, 0x00201800);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_ENABLE), ==,
                    0x00201c00);

    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE_W1TC, 0x00001400);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_ENABLE), ==,
                    0x00200800);

    qtest_quit(qts);
}

static void test_gpio_high_bank_and_input(void)
{
    QTestState *qts = esp32s3_qtest_init();

    qtest_writel(qts, GPIO_BASE + GPIO_OUT1, 0x00010001);
    qtest_writel(qts, GPIO_BASE + GPIO_OUT1_W1TS, 0x00000006);
    qtest_writel(qts, GPIO_BASE + GPIO_OUT1_W1TC, 0x00000002);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_OUT1), ==,
                    0x00010005);

    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE1, 0x00000001);
    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE1_W1TS, 0x00010004);
    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE1_W1TC, 0x00000004);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_ENABLE1), ==,
                    0x00010001);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IN1), ==,
                    0x00010001);

    qtest_set_irq_in(qts, "/machine/soc/gpio", "gpio-in", 5, 1);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IN), ==, 1U << 5);

    qtest_writel(qts, GPIO_BASE + GPIO_OUT, 0);
    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE_W1TS, 1U << 5);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IN), ==, 0);

    qtest_writel(qts, GPIO_BASE + GPIO_OUT_W1TS, 1U << 5);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IN), ==, 1U << 5);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_STRAP), ==, 0x4);

    qtest_quit(qts);
}

static void test_spi3_registers_and_command_completion(void)
{
    QTestState *qts = esp32s3_qtest_init();

    g_assert_cmphex(qtest_readl(qts, SPI3_BASE + SPI_USER1), ==,
                    (23U << 27) | 7U);
    g_assert_cmphex(qtest_readl(qts, SPI3_BASE + SPI_USER2), ==,
                    7U << 28);
    g_assert_cmphex(qtest_readl(qts, SPI3_BASE + SPI_MISC), ==, 0x3f);
    g_assert_cmphex(qtest_readl(qts, SPI3_BASE + SPI_DATE), ==, 0x2101180);

    qtest_writel(qts, SPI3_BASE + SPI_CTRL, 0x12345678);
    qtest_writel(qts, SPI3_BASE + SPI_USER, 0);
    qtest_writel(qts, SPI3_BASE + SPI_MS_DLEN, 15);
    qtest_writel(qts, SPI3_BASE + SPI_W0, 0xa55a6000);
    qtest_writel(qts, SPI3_BASE + SPI_W15, 0xdeadbeef);

    g_assert_cmphex(qtest_readl(qts, SPI3_BASE + SPI_CTRL), ==, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, SPI3_BASE + SPI_MS_DLEN), ==, 15);
    g_assert_cmphex(qtest_readl(qts, SPI3_BASE + SPI_W0), ==, 0xa55a6000);
    g_assert_cmphex(qtest_readl(qts, SPI3_BASE + SPI_W15), ==, 0xdeadbeef);

    qtest_writel(qts, SPI3_BASE + SPI_CMD, SPI_CMD_UPDATE);
    g_assert_cmphex(qtest_readl(qts, SPI3_BASE + SPI_CMD), ==, 0);

    qtest_writel(qts, SPI3_BASE + SPI_CMD, SPI_CMD_USR);
    g_assert_cmphex(qtest_readl(qts, SPI3_BASE + SPI_CMD), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SPI3_BASE + SPI_W0), ==, 0xa55a6000);

    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/esp32s3/gpio/output-set-clear",
                   test_gpio_output_set_clear);
    qtest_add_func("/esp32s3/gpio/high-bank-input",
                   test_gpio_high_bank_and_input);
    qtest_add_func("/esp32s3/spi3/registers-command",
                   test_spi3_registers_and_command_completion);

    return g_test_run();
}
