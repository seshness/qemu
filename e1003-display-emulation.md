# Software Requirements Specification

## reTerminal E1003 Display Emulation in Espressif QEMU

**Version:** 1.0
**Date:** July 19, 2026
**Status:** Implementation specification

---

## 1. Objective

Extend Espressif’s ESP32-S3 QEMU implementation so that an **unmodified firmware image built for the Seeed reTerminal E1003** can boot in QEMU and display its rendered e-paper output in a host window.

The target firmware is the Seeed example:

```text
Seeed-Projects/OSHW-reTerminal-Series-E-D
examples/official/LVGLePaperStatusPanel
environment: reterminal_e1003
```

The firmware must run without:

* Source-code changes
* QEMU-specific preprocessor definitions
* Replacement display drivers
* A modified Seeed_GFX library
* Calls to QEMU’s synthetic `esp_lcd_qemu_rgb` framebuffer
* A separate desktop build of the application

The same firmware binary must remain flashable onto a physical reTerminal E1003.

---

## 2. Repository ownership

### 2.1 Required repository

#### `espressif/qemu`

This is the primary and, for the functional MVP, only upstream repository that must be extended.

Required additions include:

* ESP32-S3 general-purpose SPI3 peripheral emulation
* The necessary ESP32-S3 GPIO register behavior
* An IT8951-compatible SPI peripheral
* A reTerminal E1003 board/machine configuration
* A host display surface representing the e-paper panel
* Automated tests and documentation

The current ESP32-S3 machine instantiates only an `ESP32S3SpiState spi1`; SPI1 is attached to flash and PSRAM. It does not instantiate the general-purpose SPI2 or SPI3 controllers used for external peripherals.

The existing `esp32s3_spi.c` implementation is specifically a SPI-memory controller model oriented around flash commands and SPI_MEM registers, rather than the ESP32-S3 general-purpose SPI host required by the E1003.

### 2.2 Repository not required for the MVP

#### `espressif/esp-idf`

No functional change to ESP-IDF is required to emulate the E1003.

The production application is built under PlatformIO using the Arduino framework, not as an ESP-IDF project. Its PlatformIO configuration selects the XIAO ESP32-S3 board, Arduino framework, OPI PSRAM, Seeed_GFX, and LVGL.

ESP-IDF’s existing QEMU tooling may later receive an optional documentation or launcher enhancement, but that is not necessary for the emulator itself. The existing synthetic QEMU framebuffer requires guest software to use `esp_lcd_qemu_rgb`; unmodified Seeed_GFX firmware does not use that interface.

### 2.3 Repositories that must remain unchanged

#### `Seeed-Studio/Seeed_GFX`

No emulator-specific changes are permitted for the primary acceptance test.

#### `Seeed-Projects/OSHW-reTerminal-Series-E-D`

No firmware source changes are permitted. It may be referenced as a pinned test fixture and built externally by CI.

### 2.4 Recommended integration repository

Create a small separate repository or directory containing:

* Pinned firmware dependency versions
* PlatformIO build commands
* Flash-image assembly tooling
* QEMU launch scripts
* Golden screenshots
* End-to-end CI tests

This repository is a test harness, not a replacement firmware implementation.

---

## 3. Definition of “unmodified firmware”

The test firmware shall satisfy all of the following:

1. It is built from the selected upstream source commit without patching source files.
2. It uses the regular `reterminal_e1003` PlatformIO environment.
3. It uses the regular Seeed_GFX E1003 configuration.
4. It produces the same application and flash artifacts that could be loaded onto physical hardware.
5. It contains no QEMU detection or emulator-specific display path.
6. QEMU-specific behavior exists exclusively in the emulated hardware and machine configuration.
7. Flash-image packaging outside the firmware build is allowed.

The initial fixture shall pin:

* The firmware repository commit
* PlatformIO platform version
* Arduino-ESP32 version
* Seeed_GFX commit
* LVGL version
* Flash size and partition layout

The current example specifies LVGL `^9.2.0` but does not pin the PlatformIO Espressif platform or Seeed_GFX commit, so the integration harness must freeze those versions before implementation begins.

---

## 4. Existing firmware behavior

### 4.1 LVGL-to-e-paper path

The firmware creates two independent objects:

```cpp
static EPaper epaper;
static lv_display_t *lvgl_display;
```

LVGL renders RGB565 pixel strips. Its flush callback converts and copies those pixels into the Seeed_GFX `EPaper` sprite using `epaper.drawPixel()`.

After LVGL finishes rendering, the application calls:

```cpp
epaper.update();
```

This causes Seeed_GFX to transmit the image through the IT8951 interface.

Therefore, the QEMU display must be driven by emulated hardware transactions below Seeed_GFX, not by intercepting LVGL.

### 4.2 E1003 hardware configuration

The E1003 Seeed_GFX configuration selects:

* ED103TC2 panel
* 1872 × 1404 resolution
* IT8951/TCON mode
* ESP32-S3 HSPI, corresponding to SPI3

The configured pins are:

| Signal               | ESP32-S3 GPIO |
| -------------------- | ------------: |
| SPI clock            |             7 |
| MISO                 |             8 |
| MOSI                 |             9 |
| Chip select          |            10 |
| Display power enable |            11 |
| Reset                |            12 |
| HRDY/busy            |            13 |
| IT8951 enable        |            21 |

On ESP32-S3, Seeed_GFX maps `USE_HSPI_PORT` to SPI3 and directly accesses the SPI peripheral’s command, user, length, and data registers.

Chip-select transitions are performed through direct GPIO set/clear register writes rather than through the SPI controller’s hardware CS output.

### 4.3 IT8951 protocol behavior

Seeed_GFX communicates in 16-bit SPI words and uses three transaction preambles:

| Preamble | Meaning       |
| -------: | ------------- |
| `0x6000` | Write command |
| `0x0000` | Write data    |
| `0x1000` | Read data     |

The code polls GPIO 13 before sending protocol words and uses `SPIClass::transfer16()` for transfers.

The driver uses IT8951 commands and registers for:

* Device information

* Register reads and writes

* Image-area uploads

* Image-upload completion

* Display-area refresh

* Sleep and wake

* VCOM

* Temperature

* LUT busy status

---

## 5. Proposed architecture

```text
PlatformIO-built E1003 flash image
                │
                ▼
       ESP32-S3 QEMU machine
                │
                ├── Flash and PSRAM
                ├── Existing CPU/timers/UART
                ├── New general-purpose SPI3 model
                └── Extended GPIO model
                          │
                          ▼
                 QEMU SSI/SPI bus
                          │
                          ▼
                 New IT8951 device
                 ├── SPI protocol parser
                 ├── Register state
                 ├── Image memory
                 ├── HRDY output
                 ├── Reset/power inputs
                 └── Refresh state machine
                          │
                          ▼
                QEMU display surface
                  1872 × 1404 pixels
                  16 grayscale levels
```

The board model shall hardwire the E1003’s logical hardware connections. It is not necessary to implement the complete ESP32-S3 GPIO matrix before the first working version.

Guest writes configuring the GPIO matrix may be accepted or ignored where safe, while the board machine connects SPI3 directly to the IT8951 SSI bus.

---

## 6. Functional requirements

### FR-001: Exact guest firmware execution

QEMU shall boot the complete flash image generated from the unmodified PlatformIO firmware build.

The boot path shall support:

* Bootloader
* Partition table
* Application partition
* Required filesystem/data partitions
* Configured flash size
* 8 MB OPI PSRAM, or the exact PSRAM size used by the pinned fixture

No ELF-only shortcut may be the sole supported path for the end-to-end acceptance test.

### FR-002: E1003 machine type

Add a QEMU machine type representing the reTerminal E1003, for example:

```text
-M reterminal-e1003
```

The machine shall instantiate:

* ESP32-S3 SoC
* SPI flash
* PSRAM
* General-purpose SPI3
* IT8951
* E1003 panel/display surface
* Required GPIO connections

The generic `esp32s3` machine must remain functional.

### FR-003: General-purpose SPI3 model

Implement the ESP32-S3 SPI3 peripheral at the correct MMIO base address.

The model shall support the register behavior exercised by the pinned Arduino-ESP32 and Seeed_GFX build, including at minimum:

* SPI command register
* `SPI_USR`
* `SPI_UPDATE`
* SPI user configuration register
* MOSI bit-length register
* MISO bit-length register
* Data registers `W0` through `W15`
* Clock/configuration writes needed during initialization
* Full-duplex transfers
* 8-bit and 16-bit transfer behavior
* Correct byte and word order
* Completion and clearing of command bits
* An exposed QEMU SSI bus

The implementation shall be a general-purpose ESP32-S3 SPI host model, not an IT8951-specific MMIO shortcut.

### FR-004: SPI non-DMA baseline

The first implementation shall support the firmware’s non-DMA SPI transfer path.

Before development proceeds, the agent shall instrument or inspect the exact pinned firmware to determine whether `DMA_Enabled` becomes true during the example.

If the untouched fixture enables DMA, GDMA support becomes part of the MVP. Otherwise, GDMA integration is deferred but shall be documented as an unsupported path.

Seeed_GFX conditionally uses DMA for large image chunks but falls back to ordinary `pushPixels()` when runtime DMA is disabled.

### FR-005: GPIO output registers

Extend ESP32-S3 GPIO emulation to support the low-bank GPIO registers used by Arduino and Seeed_GFX, including at minimum:

* GPIO output value
* Output write-one-to-set
* Output write-one-to-clear
* Output enable
* Output-enable write-one-to-set
* Output-enable write-one-to-clear
* GPIO input value

The current base GPIO model only exposes the strap register and has an empty write handler.

The implementation shall expose QEMU GPIO lines for at least:

* GPIO 10: IT8951 chip select
* GPIO 11: display power enable
* GPIO 12: IT8951 reset
* GPIO 13: IT8951 HRDY input
* GPIO 21: IT8951 enable

### FR-006: Chip-select transaction boundaries

GPIO 10 shall control the IT8951 device’s SSI chip-select input.

The IT8951 model shall:

* Reset its current transaction parser when CS is asserted
* Accumulate words while CS remains asserted
* Finalize the transaction when CS is deasserted
* Reject or log malformed partial transactions
* Return an idle MISO value while not selected

This is required because Seeed_GFX toggles CS through GPIO MMIO instead of the SPI peripheral’s hardware-controlled CS line.

### FR-007: IT8951 HRDY behavior

The IT8951 model shall drive GPIO 13 as its HRDY output.

At minimum:

* HRDY shall be high when the device can accept a word.
* HRDY shall be low while reset is asserted.
* HRDY may briefly go low while processing commands.
* HRDY shall not cause firmware polling loops to hang.
* An optional timing model may introduce realistic word-level delays.

The driver repeatedly calls `digitalRead(TFT_BUSY)` until HRDY becomes high.

### FR-008: IT8951 reset and enable inputs

The IT8951 model shall accept:

* Reset from GPIO 12
* Display power enable from GPIO 11
* IT8951 enable from GPIO 21

The model shall define and document:

* Active polarity
* Controller state after reset
* Register reset values
* Image-memory reset behavior
* Whether the retained visible panel image survives controller reset
* Behavior while either enable input is inactive

Initial polarity shall be derived from the E1003 firmware and schematic behavior. The panel initialization toggles reset low and then high before polling HRDY.

### FR-009: SPI word protocol

The IT8951 SSI device shall parse 16-bit protocol words and support:

* Command-write preamble `0x6000`
* Data-write preamble `0x0000`
* Data-read preamble `0x1000`
* Required dummy read word
* Single-word reads
* Burst reads
* Burst writes

The parser shall operate correctly regardless of whether QEMU’s SSI layer delivers each 16-bit transfer as:

* One 16-bit value, or
* Two sequential 8-bit transfers

The byte assembly behavior must match ESP32-S3 SPI3 wire order.

### FR-010: Device information command

Implement `USDEF_I80_CMD_GET_DEV_INFO` (`0x0302`).

The returned structure shall contain:

* Width: `1872`
* Height: `1404`
* A valid nonzero image-buffer base address
* A deterministic firmware-version string
* A deterministic LUT-version string

The structure layout must match `I80TCONDevInfo`.

The returned panel dimensions must pass Seeed_GFX’s initialization validation.

### FR-011: IT8951 command subset

The emulator shall implement the commands exercised by the pinned fixture:

* `IT8951_TCON_SYS_RUN`
* `IT8951_TCON_STANDBY`
* `IT8951_TCON_SLEEP`
* `IT8951_TCON_REG_RD`
* `IT8951_TCON_REG_WR`
* `IT8951_TCON_LD_IMG`
* `IT8951_TCON_LD_IMG_AREA`
* `IT8951_TCON_LD_IMG_END`
* `USDEF_I80_CMD_DPY_AREA`
* `USDEF_I80_CMD_GET_DEV_INFO`
* VCOM command `0x0039`
* Temperature command `0x0040`

Unknown commands shall be logged through a QEMU trace event and shall not crash QEMU.

### FR-012: IT8951 register subset

Implement at least the registers used by Seeed_GFX:

* `I80CPCR`
* `LISAR`
* `LISAR + 2`
* `UP1SR`
* `UP1SR + 2`
* `BGVR`
* `LUTAFSR`

Register reads shall return previously written values where applicable.

`LUTAFSR` shall report busy while a simulated refresh is active and zero when complete.

### FR-013: Image memory

The IT8951 model shall maintain a controller-side image-memory region large enough for:

* A complete 1872 × 1404, 4-bit grayscale image
* The address returned by `GET_DEV_INFO`
* Area uploads and offsets used by Seeed_GFX

A sparse or dynamically allocated representation is acceptable.

The model shall respect the image base address written through `LISAR`.

### FR-014: 1-bit image upload

Implement the exact packed 1-bit upload behavior generated by Seeed_GFX.

This implementation shall be based on observed driver behavior, not solely on a generic interpretation of the IT8951 documentation.

For its 1-bit path, Seeed_GFX:

* Declares an 8-bpp IT8951 load mode
* Scales the upload X coordinate and width by eight
* Transfers packed source data
* Programs foreground/background values through `BGVR`

The emulator shall reconstruct the intended black-and-white pixels and place them at the correct screen coordinates.

### FR-015: 4-bit grayscale upload

Support the Seeed_GFX 4-bpp image path:

* Pixel format `IT8951_4BPP`
* Upload-area coordinates
* Width and height
* Endianness setting
* Rotation zero
* Packed grayscale nibble decoding
* Image base-address selection

Seeed_GFX uses this path when multigrayscale mode is active.

### FR-016: Display-area refresh

On `USDEF_I80_CMD_DPY_AREA`, the emulator shall:

1. Read the requested rectangle from IT8951 image memory.
2. Apply the selected 1-bit foreground/background mapping or grayscale data.
3. Update the corresponding host display rectangle.
4. Set `LUTAFSR` busy.
5. Schedule completion on a QEMU timer.
6. Clear `LUTAFSR` when complete.

The display shall not visually update merely because image data was uploaded. It shall update only when the guest issues a display-area command.

### FR-017: E-paper image retention

The host display shall retain its most recently refreshed image when:

* The IT8951 enters sleep
* The ESP32 firmware stops drawing
* The ESP32 enters a simulated low-power state
* The display controller is powered down, unless explicitly configured otherwise
* The guest firmware reboots

Controller RAM and the visible panel image shall be represented separately so controller reset behavior does not automatically erase the simulated e-paper surface.

### FR-018: Refresh timing

Support two refresh-timing modes:

#### Fast mode

* Default for development and CI
* Refresh completes immediately or within a few virtual milliseconds
* No artificial multi-second delay

#### Realistic mode

A machine/device property shall allow a configurable delay, for example:

```text
-global it8951.refresh-delay-ms=3000
```

While the delay is active:

* `LUTAFSR` reports busy
* The guest remains able to poll the register
* QEMU must not block the host thread

### FR-019: Host display

Create a QEMU graphical display surface with:

* Native logical resolution: 1872 × 1404
* Sixteen representable grayscale levels
* Pixel aspect ratio of 1:1
* Stable image retention
* Rectangle-based updates
* No per-pixel host-window refresh calls

The implementation shall use QEMU’s display-console APIs and support available QEMU display backends such as SDL, Cocoa, or GTK.

The guest must not be modified to write QEMU’s existing synthetic RGB framebuffer.

### FR-020: Headless screenshot support

The panel surface shall work under a headless display backend and support screenshot capture through QEMU, such as:

```text
screendump output.ppm
```

The integration test shall be able to capture the rendered panel without human interaction.

### FR-021: Diagnostic tracing

Add QEMU trace events for:

* SPI3 transaction start/end
* SPI3 transfer length
* GPIO CS/reset/enable changes
* IT8951 command receipt
* Register reads and writes
* Image-load start/end
* Display refresh area and mode
* Unknown or malformed protocol input

Verbose tracing shall be disabled by default.

Do not print one log line per pixel or per image byte in normal operation.

### FR-022: Graceful unsupported behavior

Unsupported SPI modes, IT8951 commands, or register accesses shall:

* Produce an optional trace or guest-error log
* Return deterministic values
* Avoid host crashes
* Avoid infinite guest polling where practical

---

## 7. Nonfunctional requirements

### NFR-001: Determinism

Given the same flash image and QEMU arguments, the rendered screenshot shall be deterministic.

### NFR-002: Performance

With refresh delays disabled, the status-panel fixture should reach its first completed display refresh in under 15 seconds on a typical current development workstation.

The emulator shall process image uploads in blocks rather than issuing graphical updates for every SPI word.

### NFR-003: Separation of concerns

The implementation shall separate:

1. ESP32-S3 SPI3 MMIO emulation
2. ESP32-S3 GPIO MMIO emulation
3. Generic IT8951 protocol/controller behavior
4. E1003 board wiring
5. Host display rendering

The IT8951 model must not directly inspect ESP32 registers.

### NFR-004: Reusability

The SPI3 implementation shall be usable by other ESP32-S3 SPI peripherals.

The IT8951 device shall be attachable to another QEMU SSI bus and configurable for panel width and height.

### NFR-005: Upstream suitability

Code shall follow existing QEMU style and include:

* QOM device types
* Migration/reset state where appropriate
* Meson/Kconfig registration
* Trace events
* qtests or unit tests
* Documentation

### NFR-006: No guest-side emulation shortcuts

The emulator shall not identify specific firmware symbols, application addresses, LVGL objects, or Seeed_GFX buffers.

All visible behavior must result from emulated hardware interactions.

---

## 8. Suggested QEMU source organization

Exact names may be adjusted to match maintainer conventions.

```text
include/hw/ssi/esp32s3_gspi.h
hw/ssi/esp32s3_gspi.c

include/hw/ssi/it8951.h
hw/ssi/it8951.c

include/hw/display/eink_panel.h          # optional
hw/display/eink_panel.c                  # optional

hw/xtensa/esp32s3.c                     # add SPI3 support/refactor
hw/xtensa/reterminal_e1003.c             # preferred board machine

include/hw/gpio/esp32_gpio.h
hw/gpio/esp32_gpio.c
hw/gpio/esp32s3_gpio.c

hw/ssi/meson.build
hw/ssi/Kconfig
hw/xtensa/meson.build
hw/xtensa/Kconfig

tests/qtest/esp32s3-gspi-test.c
tests/qtest/it8951-test.c
tests/qtest/reterminal-e1003-test.c

docs/system/target-xtensa.rst
docs/system/xtensa/reterminal-e1003.rst
```

A distinct E1003 machine file is preferred over embedding board-specific IT8951 behavior into the generic ESP32-S3 machine.

---

## 9. Development phases

### Phase 0: Freeze and characterize the firmware

1. Pin all build dependencies.
2. Build the untouched firmware.
3. Record:

   * Firmware ELF
   * Firmware binary
   * Bootloader
   * Partition table
   * Flash offsets
   * Flash size
   * PSRAM configuration
4. Generate a complete flash image.
5. Run it against current QEMU.
6. Enable unsupported-MMIO logging.
7. Record all unsupported register ranges.
8. Determine whether the display path enables SPI DMA.
9. Record expected serial output.

This phase shall produce a reproducible baseline before QEMU source changes begin.

### Phase 1: ESP32-S3 GPIO subset

Implement and test:

* Output set/clear/value
* Output enable
* Input state
* QEMU per-pin input/output lines
* Pins required by the E1003

Use a minimal guest test before attempting the full firmware.

### Phase 2: ESP32-S3 SPI3

Implement enough general-purpose SPI3 behavior to run a small SPI loopback or synthetic SSI peripheral test.

Verify:

* MMIO register mapping
* Command-bit lifecycle
* Data-register transfer
* Transfer lengths
* Byte order
* 16-bit `SPIClass::transfer16()`
* CS-independent SSI transfers

### Phase 3: Standalone IT8951 model

Implement the IT8951 as a separately testable QEMU SSI device.

Tests shall feed known SPI sequences directly into the device without an ESP32 guest.

### Phase 4: E1003 machine integration

Wire:

* ESP32-S3 SPI3 to IT8951
* GPIO 10 to CS
* GPIO 12 to reset
* GPIO 13 from HRDY
* GPIO 11 and 21 to enable inputs
* IT8951 display output to the host console

### Phase 5: Unmodified firmware acceptance test

Boot the pinned complete flash image and verify:

* Firmware initialization completes
* `GET_DEV_INFO` succeeds
* No panel-size error is printed
* LVGL renders
* `epaper.update()` completes
* A visible status panel appears
* A headless screenshot matches the golden image

### Phase 6: Optional upstream integration

After the QEMU implementation is stable:

* Add broader QEMU documentation.
* Consider an optional ESP-IDF documentation PR explaining the new machine.
* Consider optional `idf.py qemu` convenience arguments only if maintainers want them.
* Do not make ESP-IDF tooling a prerequisite for PlatformIO firmware execution.

---

## 10. Test requirements

### 10.1 GPIO tests

Test:

* Write-one-to-set
* Write-one-to-clear
* Output value reads
* Output enable
* External input state
* GPIO callbacks on state transitions
* GPIO 10 CS transitions
* GPIO 13 HRDY reads

### 10.2 SPI3 tests

Test:

* One-byte transfer
* Two-byte transfer
* 16-bit transfer ordering
* MOSI-only transfer
* Full-duplex transfer
* MISO-only read
* Transfers crossing multiple `Wn` registers
* `SPI_UPDATE` completion
* `SPI_USR` completion
* Consecutive transactions
* Reset behavior

### 10.3 IT8951 protocol tests

Test:

* Command preamble
* Data-write preamble
* Data-read preamble
* Dummy read word
* Device-information structure
* Register write followed by read
* Sleep and wake
* Reset
* VCOM write/read
* Temperature write/read
* Unknown command handling
* Malformed transaction handling

### 10.4 Image tests

Test:

* 1-bit all-white screen
* 1-bit all-black screen
* 1-bit checkerboard
* 1-bit non-byte-aligned update region
* 4-bit grayscale ramp
* Partial-area upload
* Multiple image-base addresses
* Image upload without refresh
* Refresh after upload
* Overlapping refresh regions
* Image retention across sleep
* Controller reset versus retained panel image

### 10.5 End-to-end test

The integration test shall:

1. Check out the pinned firmware source.
2. Verify the working tree is clean.
3. Build `reterminal_e1003`.
4. Assemble the full flash image from generated flash metadata.
5. Launch the E1003 QEMU machine headlessly.
6. Wait for the expected completion serial message.
7. Capture a screenshot.
8. Compare it to a golden image.
9. Fail on timeout, QEMU crash, invalid panel-size message, or screenshot mismatch.
10. Verify that the firmware repository remains unmodified.

Expected serial messages from the fixture include:

```text
Seeed ePaper LVGL status panel starting.
LVGL status panel rendered.
```

Screenshot comparison may use either:

* Exact pixel comparison, when output is fully deterministic, or
* A tightly bounded perceptual/image-difference threshold

---

## 11. Illustrative developer workflow

The exact flash assembly command shall be derived from PlatformIO’s generated flash metadata rather than hardcoded offsets.

```bash
# Build untouched firmware
pio run -e reterminal_e1003

# Merge bootloader, partition table, application, and data partitions
python tools/merge_platformio_flash.py \
  --environment reterminal_e1003 \
  --output build/reterminal-e1003-flash.bin

# Start the extended emulator
qemu-system-xtensa \
  -M reterminal-e1003 \
  -m 8M \
  -drive file=build/reterminal-e1003-flash.bin,if=mtd,format=raw \
  -display default \
  -serial mon:stdio
```

A headless CI invocation may resemble:

```bash
qemu-system-xtensa \
  -M reterminal-e1003 \
  -m 8M \
  -drive file=build/reterminal-e1003-flash.bin,if=mtd,format=raw \
  -display none \
  -monitor unix:/tmp/e1003-monitor.sock,server,nowait \
  -serial file:build/serial.log
```

The test harness can issue a `screendump` command through the monitor after the firmware reports completion.

---

## 12. Acceptance criteria

The project is complete when all of the following are true:

1. The pinned PlatformIO E1003 firmware builds without source modifications.
2. The resulting complete flash image boots in QEMU.
3. QEMU runs the real Arduino and Seeed_GFX code path.
4. Seeed_GFX uses the emulated SPI3 and GPIO peripherals.
5. The emulated IT8951 returns valid device information.
6. The firmware uploads its image through the real IT8951 SPI protocol.
7. The firmware issues a display-area refresh command.
8. A host window displays the expected 1872 × 1404 status panel.
9. The image remains visible after the IT8951 enters sleep.
10. A headless test captures the panel image.
11. The captured image matches the golden result.
12. The firmware source tree remains byte-for-byte unmodified.
13. The existing generic ESP32-S3 QEMU machine continues to pass its tests.
14. New GPIO, SPI3, IT8951, and board-machine tests pass.
15. No changes to `espressif/esp-idf` are required to run the acceptance test.

---

## 13. Risks and open questions

### 13.1 Arduino and Seeed_GFX version drift

The example does not fully pin its dependencies. Different Arduino-ESP32 or Seeed_GFX revisions may access different SPI registers.

**Mitigation:** Freeze all dependency versions before characterizing MMIO requirements.

### 13.2 SPI DMA

Seeed_GFX contains both DMA and non-DMA paths. The example may or may not enable DMA at runtime.

**Mitigation:** Trace the pinned fixture first. Implement GDMA integration only if the untouched test artifact exercises it.

### 13.3 PSRAM compatibility

The application allocates the LVGL draw buffer from PSRAM when available.

QEMU’s existing OPI PSRAM support may reveal unrelated compatibility gaps.

**Mitigation:** Treat any required correction as QEMU work; do not alter the application to avoid PSRAM.

### 13.4 GPIO matrix

Current QEMU marks the ESP32-S3 I/O mux as unimplemented.

A complete GPIO-matrix implementation would substantially enlarge the project.

**Mitigation:** Hardwire SPI3 to the IT8951 within the E1003 machine while implementing only the GPIO register behavior needed for CS, reset, enable, and HRDY.

### 13.5 Exact 1-bit packing

Seeed_GFX’s 1-bit path is encoded through an unusual scaled 8-bpp IT8951 upload.

**Mitigation:** Write tests from the actual Seeed_GFX byte stream and validate against screenshots from physical hardware once available.

### 13.6 IT8951E versus IT8951E/DX behavior

The emulator only needs the protocol subset observed from the E1003 firmware, not exhaustive undocumented controller behavior.

**Mitigation:** Implement commands incrementally and record unsupported commands through trace events.

### 13.7 Real e-paper fidelity

The host display will not reproduce:

* Waveform transitions
* Ghosting
* Temperature-dependent refresh
* Physical contrast
* Actual power consumption

These are explicitly outside the emulator’s functional acceptance criteria.

---

## 14. Deliverables

1. QEMU ESP32-S3 GPIO extension
2. QEMU ESP32-S3 general-purpose SPI3 controller
3. QEMU IT8951 SSI peripheral
4. QEMU E1003 machine type
5. QEMU e-paper display surface
6. Unit and qtests
7. End-to-end PlatformIO firmware harness
8. Pinned firmware dependency manifest
9. Flash-image assembly script
10. Golden display screenshot
11. Developer documentation
12. Compatibility and known-limitations document

---

## 15. Recommended implementation boundary

The coding agent should initially submit work only against:

```text
espressif/qemu, branch esp-develop
```

It should not modify:

```text
espressif/esp-idf
Seeed-Studio/Seeed_GFX
Seeed-Projects/OSHW-reTerminal-Series-E-D
```

A later ESP-IDF pull request may document or expose the new QEMU machine through convenience tooling, but it is not part of the display-emulation implementation.
