# Running reTerminal E1003 firmware in QEMU

These commands use the `LVGLePaperStatusPanel` PlatformIO build already present
on this machine.

## 1. Build QEMU

Run from the QEMU source directory:

```sh
cd $HOME/HouseOfCode/espressif-qemu

./configure \
  --python=$HOME/.pyenv/versions/3.12.11/bin/python3 \
  --target-list=xtensa-softmmu \
  --enable-debug \
  --disable-werror \
  --disable-fdt \
  --enable-gcrypt \
  --disable-gnutls

ninja -C build qemu-system-xtensa
```

The existing configured build can instead be rebuilt with only:

```sh
cd $HOME/HouseOfCode/espressif-qemu
ninja -C build qemu-system-xtensa
```

## 2. Merge the firmware into an 8 MiB flash image

The application binary alone is not a complete bootable ESP32-S3 flash
image. Merge the bootloader, partition table, Arduino boot application, and
application at their required offsets:

```sh
cd $HOME/HouseOfCode/espressif-qemu

FW=$HOME/HouseOfCode/OSHW-reTerminal-Series-E-D/examples/official/LVGLePaperStatusPanel/.pio/build/reterminal_e1003
PIO=$HOME/.platformio
FLASH=/tmp/reterminal-e1003-flash.bin

"$PIO/penv/bin/python" \
  "$PIO/packages/tool-esptoolpy/esptool.py" \
  --chip esp32s3 merge_bin \
  -o "$FLASH" \
  --flash_mode qio \
  --flash_freq 80m \
  --flash_size 8MB \
  --fill-flash-size 8MB \
  0x0000 "$FW/bootloader.bin" \
  0x8000 "$FW/partitions.bin" \
  0xe000 "$PIO/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin" \
  0x10000 "$FW/firmware.bin"
```

Confirm that the merged image is exactly 8 MiB:

```sh
ls -lh /tmp/reterminal-e1003-flash.bin
```

## 3. Run with the graphical e-paper display

```sh
cd $HOME/HouseOfCode/espressif-qemu

build/qemu-system-xtensa \
  -M reterminal-e1003 \
  -m 8M \
  -drive file=/tmp/reterminal-e1003-flash.bin,if=mtd,format=raw \
  -display cocoa \
  -serial none \
  -monitor stdio
```

The QEMU window is the 1872 by 1404 e-paper panel. The sample firmware uses
USB CDC rather than a UART, so `-serial stdio` will not show its application
logging.

At the `(qemu)` monitor prompt, save the current panel image with:

```text
screendump /tmp/reterminal-e1003-panel.ppm
```

Stop the emulator with:

```text
quit
```

## 4. Run headless with IT8951 tracing

This command prints image-upload and refresh completion events without opening
a graphical window:

```sh
cd $HOME/HouseOfCode/espressif-qemu

build/qemu-system-xtensa \
  -M reterminal-e1003 \
  -m 8M \
  -drive file=/tmp/reterminal-e1003-flash.bin,if=mtd,format=raw \
  -display none \
  -serial none \
  -monitor stdio \
  -trace it8951_image_load_start \
  -trace it8951_image_load_end \
  -trace it8951_refresh
```

A successful run of the supplied firmware includes events equivalent to:

```text
it8951_image_load_start x=0 y=0 w=234 h=1404 format=3 endian=0 address=0x00100000
it8951_image_load_end words=164268
it8951_refresh x=0 y=0 w=1872 h=1404 mode=2 delay-ms=0
```

## 5. Debug with the accompanying ELF

Start QEMU paused with its GDB server listening on port 1234:

```sh
cd $HOME/HouseOfCode/espressif-qemu

build/qemu-system-xtensa \
  -M reterminal-e1003 \
  -m 8M \
  -drive file=/tmp/reterminal-e1003-flash.bin,if=mtd,format=raw \
  -display cocoa \
  -serial none \
  -monitor none \
  -S \
  -gdb tcp::1234
```

In a second terminal, connect the PlatformIO Xtensa debugger:

```sh
FW=$HOME/HouseOfCode/OSHW-reTerminal-Series-E-D/examples/official/LVGLePaperStatusPanel/.pio/build/reterminal_e1003

$HOME/.platformio/packages/toolchain-xtensa-esp32s3/bin/xtensa-esp32s3-elf-gdb \
  "$FW/firmware.elf"
```

Then enter these commands at the GDB prompt:

```text
target remote :1234
break setup
continue
```

## Rebuilding the PlatformIO firmware

If the source firmware changes, rebuild it first and repeat the flash merge:

```sh
cd $HOME/HouseOfCode/OSHW-reTerminal-Series-E-D/examples/official/LVGLePaperStatusPanel
$HOME/.platformio/penv/bin/platformio run -e reterminal_e1003
```

After rebuilding, rerun sections 2 and 3. QEMU does not load
`firmware.elf` for normal boot; the ELF is used only for debugger symbols.
