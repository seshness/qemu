/*
 * QTests for the reTerminal E1003 IT8951 display path
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "libqtest.h"
#include "qapi/qmp/qdict.h"

#define GPIO_BASE              0x60004000
#define GPIO_OUT_W1TS          0x08
#define GPIO_OUT_W1TC          0x0c
#define GPIO_ENABLE_W1TS       0x24
#define GPIO_IN                0x3c

#define SPI3_BASE              0x60025000
#define SPI_CMD                0x00
#define SPI_USER               0x10
#define SPI_MS_DLEN            0x1c
#define SPI_W0                 0x98
#define SPI_CMD_USR            BIT(24)
#define SPI_USER_DOUTDIN       BIT(0)
#define SPI_USER_USR_MOSI      BIT(27)
#define SPI_USER_USR_MISO      BIT(28)

#define GPIO_CS                BIT(10)
#define GPIO_PANEL_POWER       BIT(11)
#define GPIO_RESET             BIT(12)
#define GPIO_HRDY              BIT(13)
#define GPIO_CONTROLLER_POWER  BIT(21)

#define IT8951_CMD_REG_RD       0x0010
#define IT8951_CMD_REG_WR       0x0011
#define IT8951_CMD_LD_IMG_AREA  0x0021
#define IT8951_CMD_LD_IMG_END   0x0022
#define IT8951_CMD_DPY_AREA     0x0034
#define IT8951_CMD_GET_DEV_INFO 0x0302
#define IT8951_REG_I80CPCR      0x0004
#define IT8951_REG_LISAR_LOW     0x0208
#define IT8951_REG_LISAR_HIGH    0x020a
#define IT8951_REG_UP1SR_HIGH    0x113a
#define IT8951_REG_LUTAFSR      0x1224
#define IT8951_REG_BGVR          0x1250

#define PANEL_WIDTH             1872
#define PANEL_HEIGHT            1404

static QTestState *it8951_start(void)
{
    QTestState *qts;
    uint32_t pins = GPIO_CS | GPIO_PANEL_POWER | GPIO_RESET |
                    GPIO_CONTROLLER_POWER;

    qts = qtest_init("-M reterminal-e1003 "
                     "-global it8951.refresh-delay-ms=5 -display none");

    /* Avoid an active-low CS edge while the controller powers up. */
    qtest_writel(qts, GPIO_BASE + GPIO_OUT_W1TS, pins);
    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE_W1TS, pins);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IN) & GPIO_HRDY,
                    ==, GPIO_HRDY);
    return qts;
}

static uint16_t spi_word(QTestState *qts, uint16_t word)
{
    uint16_t wire_order = bswap16(word);

    qtest_writel(qts, SPI3_BASE + SPI_USER,
                 SPI_USER_DOUTDIN | SPI_USER_USR_MOSI | SPI_USER_USR_MISO);
    qtest_writel(qts, SPI3_BASE + SPI_MS_DLEN, 15);
    qtest_writel(qts, SPI3_BASE + SPI_W0, wire_order);
    qtest_writel(qts, SPI3_BASE + SPI_CMD, SPI_CMD_USR);
    return bswap16(qtest_readl(qts, SPI3_BASE + SPI_W0));
}

static void transaction_begin(QTestState *qts)
{
    qtest_writel(qts, GPIO_BASE + GPIO_OUT_W1TC, GPIO_CS);
}

static void transaction_end(QTestState *qts)
{
    qtest_writel(qts, GPIO_BASE + GPIO_OUT_W1TS, GPIO_CS);
}

static void write_words(QTestState *qts, const uint16_t *words, size_t count)
{
    transaction_begin(qts);
    for (size_t i = 0; i < count; i++) {
        spi_word(qts, words[i]);
    }
    transaction_end(qts);
}

static void write_command(QTestState *qts, uint16_t command)
{
    const uint16_t words[] = { 0x6000, command };

    write_words(qts, words, ARRAY_SIZE(words));
}

static void write_data(QTestState *qts, const uint16_t *data, size_t count)
{
    transaction_begin(qts);
    spi_word(qts, 0x0000);
    for (size_t i = 0; i < count; i++) {
        spi_word(qts, data[i]);
    }
    transaction_end(qts);
}

static uint16_t read_word(QTestState *qts)
{
    uint16_t value;

    transaction_begin(qts);
    spi_word(qts, 0x1000);
    spi_word(qts, 0x0000);
    value = spi_word(qts, 0x0000);
    transaction_end(qts);
    return value;
}

static uint16_t read_register(QTestState *qts, uint16_t reg)
{
    write_command(qts, IT8951_CMD_REG_RD);
    write_data(qts, &reg, 1);
    return read_word(qts);
}

static void write_register(QTestState *qts, uint16_t reg, uint16_t value)
{
    const uint16_t args[] = { reg, value };

    write_command(qts, IT8951_CMD_REG_WR);
    write_data(qts, args, ARRAY_SIZE(args));
}

static void test_device_info(void)
{
    QTestState *qts = it8951_start();

    write_command(qts, IT8951_CMD_GET_DEV_INFO);
    g_assert_cmpuint(read_word(qts), ==, PANEL_WIDTH);
    g_assert_cmpuint(read_word(qts), ==, PANEL_HEIGHT);
    g_assert_cmphex(read_word(qts), ==, 0x0000);
    g_assert_cmphex(read_word(qts), ==, 0x0010);

    qtest_quit(qts);
}

static void test_register_and_refresh(void)
{
    QTestState *qts = it8951_start();
    const uint16_t write_args[] = { IT8951_REG_I80CPCR, 0x1234 };
    const uint16_t refresh_args[] = { 0, 0, 1, 1, 2 };

    write_command(qts, IT8951_CMD_REG_WR);
    write_data(qts, write_args, ARRAY_SIZE(write_args));
    g_assert_cmphex(read_register(qts, IT8951_REG_I80CPCR), ==, 0x1234);

    write_command(qts, IT8951_CMD_DPY_AREA);
    write_data(qts, refresh_args, ARRAY_SIZE(refresh_args));
    g_assert_cmphex(read_register(qts, IT8951_REG_LUTAFSR), ==, 0xffff);
    qtest_clock_step(qts, 6 * 1000 * 1000);
    g_assert_cmphex(read_register(qts, IT8951_REG_LUTAFSR), ==, 0x0000);

    qtest_quit(qts);
}

static const uint8_t *ppm_pixels(const char *contents, size_t length)
{
    const char *header = "P6\n1872 1404\n255\n";
    size_t header_len = strlen(header);

    g_assert_cmpuint(length, ==,
                     header_len + PANEL_WIDTH * PANEL_HEIGHT * 3);
    g_assert_cmpmem(contents, header_len, header, header_len);
    return (const uint8_t *)contents + header_len;
}

static void test_image_refresh(void)
{
    QTestState *qts = it8951_start();
    g_autofree char *contents = NULL;
    g_autofree char *path = NULL;
    gsize length;
    const uint8_t *pixels;
    const uint16_t image_args[] = {
        2 << 4, 0, 0, 4, 1,
        0x1ef0,
    };
    const uint16_t refresh_args[] = { 0, 0, 4, 1, 2 };
    QDict *response;
    int fd;

    write_command(qts, IT8951_CMD_LD_IMG_AREA);
    write_data(qts, image_args, ARRAY_SIZE(image_args));
    write_command(qts, IT8951_CMD_LD_IMG_END);
    write_command(qts, IT8951_CMD_DPY_AREA);
    write_data(qts, refresh_args, ARRAY_SIZE(refresh_args));

    fd = g_file_open_tmp("it8951-qtest-XXXXXX.ppm", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    response = qtest_qmp(qts,
                         "{ 'execute': 'screendump', 'arguments': "
                         "{ 'filename': %s, 'format': 'ppm' } }", path);
    g_assert_false(qdict_haskey(response, "error"));
    qobject_unref(response);
    g_assert_true(g_file_get_contents(path, &contents, &length, NULL));
    unlink(path);

    pixels = ppm_pixels(contents, length);
    for (size_t component = 0; component < 3; component++) {
        g_assert_cmpuint(pixels[component], ==, 0x11);
        g_assert_cmpuint(pixels[3 + component], ==, 0xee);
        g_assert_cmpuint(pixels[6 + component], ==, 0xff);
        g_assert_cmpuint(pixels[9 + component], ==, 0x00);
    }

    qtest_quit(qts);
}

static void test_1bpp_byte_order(void)
{
    QTestState *qts = it8951_start();
    g_autofree char *contents = NULL;
    g_autofree char *path = NULL;
    gsize length;
    const uint8_t *pixels;
    const uint16_t image_args[] = {
        3 << 4, 0, 0, 2, 1,
        0x8001,
    };
    const uint16_t refresh_args[] = { 0, 0, 16, 1, 2 };
    QDict *response;
    int fd;

    write_register(qts, IT8951_REG_UP1SR_HIGH, 4);
    write_register(qts, IT8951_REG_BGVR, 0x00ff);
    write_command(qts, IT8951_CMD_LD_IMG_AREA);
    write_data(qts, image_args, ARRAY_SIZE(image_args));
    write_command(qts, IT8951_CMD_LD_IMG_END);
    write_command(qts, IT8951_CMD_DPY_AREA);
    write_data(qts, refresh_args, ARRAY_SIZE(refresh_args));

    fd = g_file_open_tmp("it8951-1bpp-qtest-XXXXXX.ppm", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    response = qtest_qmp(qts,
                         "{ 'execute': 'screendump', 'arguments': "
                         "{ 'filename': %s, 'format': 'ppm' } }", path);
    g_assert_false(qdict_haskey(response, "error"));
    qobject_unref(response);
    g_assert_true(g_file_get_contents(path, &contents, &length, NULL));
    unlink(path);

    pixels = ppm_pixels(contents, length);
    for (size_t component = 0; component < 3; component++) {
        g_assert_cmpuint(pixels[component], ==, 0xff);
        g_assert_cmpuint(pixels[3 + component], ==, 0x00);
        g_assert_cmpuint(pixels[14 * 3 + component], ==, 0x00);
        g_assert_cmpuint(pixels[15 * 3 + component], ==, 0xff);
    }

    qtest_quit(qts);
}

static void assert_first_pixels(QTestState *qts, const uint8_t values[4])
{
    g_autofree char *contents = NULL;
    g_autofree char *path = NULL;
    gsize length;
    const uint8_t *pixels;
    QDict *response;
    int fd;

    fd = g_file_open_tmp("it8951-ram-qtest-XXXXXX.ppm", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    response = qtest_qmp(qts,
                         "{ 'execute': 'screendump', 'arguments': "
                         "{ 'filename': %s, 'format': 'ppm' } }", path);
    g_assert_false(qdict_haskey(response, "error"));
    qobject_unref(response);
    g_assert_true(g_file_get_contents(path, &contents, &length, NULL));
    unlink(path);

    pixels = ppm_pixels(contents, length);
    for (size_t pixel = 0; pixel < 4; pixel++) {
        for (size_t component = 0; component < 3; component++) {
            g_assert_cmpuint(pixels[pixel * 3 + component], ==,
                             values[pixel] * 17);
        }
    }
}

static void test_image_base_and_endian(void)
{
    QTestState *qts = it8951_start();
    const uint16_t default_image[] = {
        2 << 4, 0, 0, 4, 1, 0x1234,
    };
    const uint16_t alternate_image[] = {
        (1 << 8) | (2 << 4), 0, 0, 4, 1, 0xdcba,
    };
    const uint16_t refresh_args[] = { 0, 0, 4, 1, 2 };
    const uint8_t default_pixels[] = { 1, 2, 3, 4 };
    const uint8_t alternate_pixels[] = { 0xb, 0xa, 0xd, 0xc };

    write_command(qts, IT8951_CMD_LD_IMG_AREA);
    write_data(qts, default_image, ARRAY_SIZE(default_image));
    write_command(qts, IT8951_CMD_LD_IMG_END);

    write_register(qts, IT8951_REG_LISAR_LOW, 0x0000);
    write_register(qts, IT8951_REG_LISAR_HIGH, 0x0020);
    write_command(qts, IT8951_CMD_LD_IMG_AREA);
    write_data(qts, alternate_image, ARRAY_SIZE(alternate_image));
    write_command(qts, IT8951_CMD_LD_IMG_END);
    write_command(qts, IT8951_CMD_DPY_AREA);
    write_data(qts, refresh_args, ARRAY_SIZE(refresh_args));
    assert_first_pixels(qts, alternate_pixels);

    write_register(qts, IT8951_REG_LISAR_LOW, 0x0000);
    write_register(qts, IT8951_REG_LISAR_HIGH, 0x0010);
    write_command(qts, IT8951_CMD_DPY_AREA);
    write_data(qts, refresh_args, ARRAY_SIZE(refresh_args));
    assert_first_pixels(qts, default_pixels);

    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/it8951/device-info", test_device_info);
    qtest_add_func("/it8951/register-refresh", test_register_and_refresh);
    qtest_add_func("/it8951/image-refresh", test_image_refresh);
    qtest_add_func("/it8951/1bpp-byte-order", test_1bpp_byte_order);
    qtest_add_func("/it8951/image-base-endian", test_image_base_and_endian);
    return g_test_run();
}
