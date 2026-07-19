Seeed reTerminal E1003
======================

The ``reterminal-e1003`` machine models the ESP32-S3 based Seeed reTerminal
E1003 and its 1872 by 1404 ED103TC2 e-paper panel.  The panel is connected to
the ESP32-S3 SPI3 controller through an IT8951-compatible controller.  GPIO
10 drives chip select, GPIO 11 enables the panel high-voltage drive, GPIO 12
drives reset, GPIO 13 reads HRDY, and GPIO 21 enables the IT8951 logic power.

The visible panel is a QEMU display console, so it works with graphical
backends and with monitor commands such as ``screendump``.  Controller reset,
sleep, and guest reboot retain the visible e-paper image.

Firmware image
--------------

QEMU boots a complete 8 MiB flash image through its MTD drive.  For the
PlatformIO ``reterminal_e1003`` environment, merge these build artifacts:

.. list-table::
   :header-rows: 1

   * - Offset
     - Image
   * - ``0x0000``
     - ``bootloader.bin``
   * - ``0x8000``
     - ``partitions.bin``
   * - ``0xe000``
     - Arduino ``boot_app0.bin``
   * - ``0x10000``
     - ``firmware.bin``

For example, PlatformIO's bundled esptool can create and pad the image with:

.. code-block:: console

  $ esptool.py --chip esp32s3 merge_bin -o reterminal-e1003-flash.bin \
      --flash_mode qio --flash_freq 80m --flash_size 8MB \
      --fill-flash-size 8MB 0x0 bootloader.bin 0x8000 partitions.bin \
      0xe000 boot_app0.bin 0x10000 firmware.bin

Run the firmware with 8 MiB of emulated OPI PSRAM:

.. code-block:: console

  $ qemu-system-xtensa -M reterminal-e1003 -m 8M \
      -drive file=reterminal-e1003-flash.bin,if=mtd,format=raw \
      -serial mon:stdio

Refresh timing
--------------

Display refreshes complete immediately by default.  A nonzero delay can be
selected with the IT8951 ``refresh-delay-ms`` property.  The guest sees the
LUT status register as busy during this delay without blocking QEMU:

.. code-block:: console

  $ qemu-system-xtensa ... -global it8951.refresh-delay-ms=3000

The current SPI3 model implements the CPU-controlled, non-DMA transfer path.
The characterized LVGL status panel firmware leaves Seeed_GFX
``DMA_Enabled`` false and uses this path.  SPI3 GDMA transfers are not yet
supported.
