# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project

Bare-metal / FreeRTOS firmware for a BK7252-based A9 camera (ARM968E-S, thumb-interwork). Cross-compiled with `arm-none-eabi-gcc` (C11 / C++20, `-O2`, `--specs=nano.specs`, `-fno-exceptions`).

## Build

CMake out-of-tree build. Select the board explicitly (without `-DBOARD` the build uses `generic_UART2`: console only, no LED, keys or camera):

```sh
mkdir -p build
(cd build && cmake -DBOARD=A9_B_V1_3 .. && make freertos_shell)
```

Other application targets (see `src/applications/`): `hello`, `blink`, `shell`, `freertos_example`, `freertos_shell`, `ram_loader`, `bootloader`, `bootloader_installer`. Standalone driver/peripheral tests live under `src/tests/` (currently `gdma`, `random`, `security` — building targets named `test_gdma`, `test_random`, `test_security`, the latter also producing `test_aes`/`test_sha`) — they are separate IRAM firmware images, not a unit-test harness.

`src/CMakeLists.txt` auto-globs both `applications/` and `tests/` — dropping a new subdirectory with its own `CMakeLists.txt` into either is enough to register it as a target.

Each firmware target produced by `bk_firmware()` (see `cmake/firmware.cmake`) post-processes the ELF into `<target>.bin` and a CRC-wrapped `<target>_crc.bin`, copying the latter to `build/app_crc.bin`. Targets wrapped with `bk_firmware_iram()` additionally produce an IRAM-linked variant (`<target>--iram`) using `src/linker/iram.lds` and write `build/app_iram.bin`.

Smoke-build the app targets and the IRAM test images in a throwaway directory:

```sh
./smoke_build.sh
```

There is no unit-test framework — `smoke_build.sh` only verifies clean compilation of `blink hello shell freertos_example freertos_shell freertos_wifi camera ram_loader bootloader bootloader_installer--iram` and the `test_<name>--iram` images (`probe random security gdma i2c1_scan uart_tx flash_kv`). A new test or application has to be added to its `TESTS` / `TARGETS` lists by hand.

## Flash / backup / monitor

The board runs this project's own bootloader (`src/applications/bootloader`), not the vendor one. The vendor-protocol tools (`tools/flasher/uartprogram`, `uartreader`) do not work against it — they are kept only for the vendor bootloader (commands in `README.md` and `docs/development.md`). Use `tools/bkloader`:

```sh
tools/bkloader flash build/app_crc.bin   # flash the app partition
tools/bkloader backup                    # dump the app partition into backups/
tools/bkloader iram build/app_iram.bin --capture 10   # run from RAM, no flash write
tio -b 115200 /dev/ttyUSB0
```

Installing the own bootloader on a vendor-bootloader board (see `docs/custom-bootloader.md`): flash `ram_loader` into the app partition with `uartprogram`, then run `bootloader_installer--iram` via `tools/bkloader iram` (it embeds the `bootloader` build and writes it to flash `0x000000`), then restore the vendor app — it works with the own bootloader.

`tools/flasher/` holds Python scripts using `tools/flasher/bkutils/`. Other Python helpers: `tools/crc` (wraps a flat `.bin` with the BK CRC layout — invoked automatically by `bk_firmware()`), `tools/uncrc`, `tools/bkloader`, `tools/console_dump/dump.py`, `tools/symbol_table.py`.

## Architecture

Layered CMake tree under `src/` — each subdir is its own CMake library and gets composed by the application:

- `src/platform/` — chip/runtime layer. Each subdir is one library:
  - `boot/` (`platform_boot`) — ARM vector table + reset handler + `boot_init.c`. All firmware targets link this via `bk_firmware()`.
  - `cpu/` (`platform_cpu`) — low-level ARM CPU primitives (`cpu.S`, exported as `platform/cpu.h`: IRQ/FIQ enable/disable, `WFI`, alignment-fault control).
  - `nosys/` — minimal libc syscall stubs.
  - `freertos/` (`platform_freertos`) — FreeRTOS kernel wrapper + port for this CPU.
  - `port_newlib/`, `port_lwip/`, `port_tlsf/` — adapters between the upstream library (fetched in `dependencies.cmake`: FreeRTOS-Kernel V11.1.0, lwIP STABLE-2_2_0, tlsf) and this firmware (locks, allocators, OS shim).
  - `drivers/` — one library per on-chip peripheral. Apps link only the drivers they use. Current set: `hardware_efuse`, `hardware_flash`, `hardware_gdma`, `hardware_gpio`, `hardware_icu`, `hardware_intc`, `hardware_jpeg`, `hardware_random`, `hardware_sctrl`, `hardware_security`, `hardware_time`, `hardware_timer`, `hardware_uart`, `hardware_wdt`. Each driver is wired by `simple_drivers_library()` which links `platform_soc` transitively — no per-driver CMake boilerplate needed.
  - `soc/` — chip-scoped MMIO register struct headers. Currently one chip: `soc/bk7221u/`. Exposed as a single INTERFACE library `platform_soc` with include root `soc/bk7221u/include/`, so consumers write `#include "soc/<peripheral>.h"` (e.g. `soc/uart.h`) and `#include "platform/soc.h"` for `hw_write_fields()`. The chip name is encoded in the directory path, not the include path. All drivers receive `platform_soc` transitively via `simple_drivers_library()`.
  - `misc/` — small non-driver platform support libraries, one per subdir: `busy_wait` (`utils_busy_wait`), `panic` (`platform_panic`), `stdio` (`platform_stdio` — `printf`/`getchar` backend bound to the UART the board picks with `BOARD_STDIO_UART` in `board.h`; `platform_stdio_none` for an image with no console; note `printf` is built with `--specs=nano.specs` and without float support — `%f`/`%g`/`%e` and 64-bit specifiers `%llu`/`%lld` do not work).
  - `devices/` — composite devices built on several drivers plus board wiring, one library per device. Currently `camera` (`device_camera`): DVP sensor + JPEG encoder + GDMA capture into a fixed 16 KiB ring that is smaller than a frame (`ring.c` keeps the cursors and has no hardware access). A frame is read either as a whole copy (`camera_read_frame()`) or by following it while it is written (`camera_stream_*`); readers never hold up the DMA, and data overwritten before it was copied gives `-ESTALE`. A sensor is one `camera_sensor_t` (I2C address, `probe()`, init table, encoder settings) in `devices/camera/sensors/`, listed in `sensors.c`. And `soft_rtc` (`device_soft_rtc`): software wall-clock layered on a 1Hz timer tick (`rtc_get_uptime()`/`rtc_set_time()`/`rtc_get_time()`, header `device/soft_rtc.h`); no hardware RTC backing, epoch resets every boot.

- `src/shell/` — interactive UART shell, split so an app can pick which command groups it ships:
  - `shell_main` — `Shell`, `Parser`, `History`, `Table` — the engine, no commands.
  - `shell_commands_common` / `_platform` / `_freertos` / `_beken` / `_iram` — independent command-group libraries. An app links the groups it wants. The suffix says what a command is tied to: `common` nothing at all, `platform` this project's own SDK layer (`src/platform/`), `freertos` the kernel but no particular chip, `beken` this chip or its family, `iram` the project's RAM-loading protocol (plus an XModem variant that nothing currently uses). A command belongs in the narrowest group that still holds everything it touches.

- `src/applications/` — final firmware images. Each `add_executable(...)` here calls `bk_firmware(target)` (and optionally `bk_firmware_iram(target)`), wiring `platform_boot`, `platform_stdio`, FreeRTOS heap variant, lwip port, shell engine + command groups, and the specific drivers it needs. `freertos_shell` is the canonical reference for how to compose a real app.

- `src/tests/` — standalone driver smoke tests built as IRAM firmware images (one `add_executable` per subdir, wrapped with `bk_firmware_iram`). Same auto-discovery as `src/applications/`. Loaded via `tools/bkloader iram` without flashing.

- `src/boards/` — board pin/feature headers. `BOARD` CMake var (or `$ENV{BOARD}`, default `generic_UART2`) selects the active board and adds `BOARD_<NAME>` as a compile definition via the `board_config` INTERFACE library; `include/board.h` is the umbrella header consumers include. Only `BOARD_SOC_CHIP` and `BOARD_STDIO_UART` are required; `LED_PIN`, `KEY_PWR_PIN`, `KEY_MODE_PIN` and the `CAMERA_*` macros are optional (a board with `LED_PIN` must also define `LED_PIN_INVERTED`, 1 when the LED lights at level 0), and a board without `CAMERA_I2C` builds without the camera. Also optional: `BOARD_OUTPUT_LOW_PINS` and `BOOT_WATCHDOG_MS` (outputs held low from the start of `main()` and before a reboot, watchdog from before `main()`), and `FLASH_KV_ADDR` (another settings sector).

- `src/linker/` — three linker scripts: `flash.lds` (XIP from flash @ `0x00010000`, RAM @ `0x00400020`), `iram.lds` (load-and-run from RAM block 2 @ `0x00900000`), and `bootloader.lds` (bootloader image from flash @ `0x00000000`). The first 0x20 bytes of RAM are reserved for the bootloader's ARM exception hook table — see `docs/memory_map.md` for the full chip memory map.

- `src/utils/` — generic helpers (`crc`).

- `docs/` — reference documents: `memory_map.md` (chip memory map — address space, flash CRC format, RAM layout, peripheral bases), `known_issues.md` (catalogued firmware bugs / arch issues, prefixed F/A/C/Arch), `bootloader.md`, `partitions.md`, `por_reset_state.md`, `hardware/` (per-block hardware references: chip overview, flash, flash SPI mode, DMA, PWM, Security AES/SHA).

External dependencies are fetched into `libs/` by `dependencies.cmake` via `FetchContent` (FreeRTOS-Kernel, lwIP, tlsf). Don't edit them in place.

## Conventions worth knowing

- All targets are warnings-as-errors (`-Wall -Werror` in `cmake/toolchain.cmake`); a stray warning will fail the build.
- Adding a new shell command: drop a `.cpp` into the relevant `shell_commands_*/commands/` directory — they're picked up by `file(GLOB)`. Per-app commands under `src/applications/freertos_shell/commands/` are likewise glob-included by that target's `CMakeLists.txt`.
- Adding a new application or test: create `src/applications/<name>/CMakeLists.txt` (or `src/tests/<name>/CMakeLists.txt`) with an `add_executable(...)` + `bk_firmware(...)` / `bk_firmware_iram(...)` — `src/CMakeLists.txt` will auto-discover it.
- CRC wrapping (`tools/crc`) is required to produce a flashable image — never flash the raw `*.bin`, always `*_crc.bin` / `app_crc.bin`.
- The IRAM build (`*--iram` target, `app_iram.bin`) is for loading and running directly out of RAM block 2 via `tools/bkloader iram` — useful for fast iteration without writing flash. `tools/bkloader iram` requires a shell with `loadi`, `go`, and `speed` commands running on the chip; `src/applications/ram_loader` is the dedicated app for this purpose.
- All source content (identifiers, comments, strings, docs) must be English-only.
- Do not run the build (`cmake`, `make`, `./smoke_build.sh`) — the user runs builds themselves. Exception: under the `run-on-chip` skill, `make test_<name>--iram` for any target under `src/tests/` (including `test_probe--iram`), and building and flashing an application to test it on the board ("Testing from flash" in the skill). The bootloader partition is never flashed without the user's command.
- `src/tests/probe/` is the scratch template for the `run-on-chip` skill — never commit anything in that directory unless explicitly told to (e.g. when updating the template itself).
- `docs/hardware/*.md` describe silicon/register behavior only — no references to this project's driver function/type/macro names, file paths, or software design choices (those belong in driver source comments, e.g. `src/platform/drivers/*/*.c`); see the `hardware-block-reference` skill.
- `src/linker/*.lds` are preprocessed with the C preprocessor (`cmake/linker_script.cmake`, `-x assembler-with-cpp`) before being handed to `ld`, so they can `#include` headers and use `#define` constants — see `src/platform/boot/include/platform/stacks.h` for the mode-stack size/color macros shared with `boot_reset.S`.
- Linker-provided region-boundary symbols follow `_{region}_begin`/`_{region}_end` (e.g. `_stack_begin`/`_stack_end`, `_empty_ram_begin`/`_empty_ram_end`). Don't reuse a narrower symbol as a stand-in for a wider region's boundary just because the addresses currently coincide (e.g. `_stack_unused` bounds only the ABT/UND stack, not the whole stack area).
