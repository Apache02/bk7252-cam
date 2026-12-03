---
name: run-on-chip
description: Use when testing a hardware hypothesis on the real BK7252 chip — register behaviour, peripheral interaction, driver correctness — or an application on the board. Triggers on "test this on chip", "verify on hardware", "check what this register does", "probe this peripheral", "let me see on real hardware", "flash it and check", "soak test", any task requiring autonomous write→build→flash→capture→iterate in src/tests/probe/, running an existing test from src/tests/ on the chip, or building, flashing and running an application to check a change.
---

# Run-on-Chip

Autonomous hardware testing loop for the BK7252 via `src/tests/probe/`. Use this to confirm or disprove hardware hypotheses before writing documentation or proper driver tests. The same build→flash→capture steps run any existing test under `src/tests/` (see "Running an existing test"). An application, or anything else too big for IRAM, is tested by flashing it (see "Testing from flash").

## Scope

| Zone | Autonomous | Notes |
|---|---|---|
| `src/tests/probe/` | Write, build, flash, iterate | — |
| `src/tests/<name>/` | Build, flash, capture | Writing or editing a test only on user command |
| `src/applications/` | Write code, build, flash, soak | Through "Testing from flash" |
| Bootloader partition | ❌ never | `bootloader_installer` and the bootloader image only on user command |
| `docs/` | — | Explicit command required |

## IRAM or flash

An IRAM image runs from RAM block 2: 256 KiB for code and data together (`src/linker/iram.lds`). Anything bigger, which includes every real application (the camera app is ~380 KiB), is tested only by flashing it into the app partition. Flash also when the result must hold for the flashed build: code from IRAM is slower (no instruction cache) and meets F12 under GDMA load, so timing, streaming and long runs say nothing about flash from IRAM.

## Prerequisite

`tools/bkloader iram` requires a shell with `loadi`, `go`, and `speed` commands running on the chip. `src/applications/ram_loader` is the dedicated app for this, but any firmware with these shell commands works. If the loader fails to connect, ask the user to flash a compatible app first.

## Probe Cycle (max 5 iterations)

1. **State the hypothesis** — one sentence: what you expect and why.
2. **Write `src/tests/probe/probe.cpp`** — rewrite completely; add drivers to `CMakeLists.txt` as needed.
3. **Build:**
   ```sh
   (cd build && make test_probe--iram)
   ```
   If build fails: read errors, fix `probe.cpp` / `CMakeLists.txt`, retry (counts as one iteration).
4. **Flash and capture:**
   Find the port:
   ```sh
   find /dev -maxdepth 1 \( -name 'ttyUSB*' -o -name 'ttyACM*' \) | sort
   ```
   Port selection rules:
   - Single port found → use it.
   - Multiple `ttyACM*` ports → likely the RP2040 bridge: use `ttyACM1` (BK7252 UART). `ttyACM0` is the RP2040 shell — do not use it.
   - Multiple `ttyUSB*` or ambiguous mix → ask the user which port to use.

   Then:
   ```sh
   tools/bkloader iram --speed 921600 --port <PORT> \
       --capture 10 --until "==END==" --until "Bootloader*" build/app_iram.bin
   ```
   `--until` can be given several times; the first match stops the capture. A line matches when it contains the pattern, and `*` matches any text. The second pattern catches the bootloader banner: the chip rebooted mid-run (watchdog reset, panic, assert), so the capture stops early instead of waiting out the timeout.
5. **Interpret output:**
   - The log line `Sentinel found: 'Bootloader*'` → the chip reset before `==END==`. Treat as a failure; look at the output above the banner for the cause.
   - All lines `[ OK ]` and summary shows `N / N passed` → hypothesis confirmed, go to step 6.
   - Any `[FAIL]` or no sentinel → revise hypothesis, return to step 1.
   - After 5 iterations without resolution → stop, report findings to user.

6. **After confirmation** — ask the user:
   - Whether to write a proper test to `src/tests/<name>/` (ask before starting, then proceed autonomously)
   - Whether to write documentation to `docs/hardware/<block>.md` (wait for explicit command)

## Running an existing test

Any directory under `src/tests/` is built as `test_<name>--iram` (for example `test_gdma--iram`, `test_i2c1_scan--iram`). Build and flash it with the same commands as the probe, substituting the target:

```sh
(cd build && make test_<name>--iram)
tools/bkloader iram --speed 921600 --port <PORT> \
    --capture <SECONDS> --until "==END==" --until "Bootloader*" build/app_iram.bin
```

Not every test prints the `==END==` sentinel. If it does not, capture runs until the timeout, so pick `<SECONDS>` from the test's expected runtime. Keep `--until "Bootloader*"` either way: a reboot before the test ends is a failure, and this stops the wait early. If the test finishes by rebooting on purpose, drop that pattern. Read the pass/fail lines from the output. If a test fails, report it and stop; fixing the test or the driver needs the user's go-ahead. The iteration limit of 5 applies only to probe experiments.

## Testing from flash

The scripts are in `.claude/skills/run-on-chip/scripts/`. Set `RUN_ON_CHIP_DIR` to a directory in the scratchpad first: the UART logger keeps its PID and command FIFO there. Logs go to the scratchpad too.

1. **Build** the application with the board the user has, for example:
   ```sh
   (cd build && make camera)
   ```
2. **Flash and boot** it. This stops the logger, runs `tools/bkloader flash`, starts the logger into a new log and sends `reboot`: after a flash the chip waits in the bootloader shell and does not start the app by itself.
   ```sh
   scripts/flash_app.sh /dev/ttyACM1 build/app_crc.bin $RUN_ON_CHIP_DIR/run01.log
   ```
   The logger holds the port. Stop it (`scripts/uart.sh stop`) before `tools/bkloader` or a terminal needs the port, and before handing the port back to the user.
3. **Watch the boot** in the log: the lines carry seconds since the logger started. Wait for the app's own ready lines (for the camera: `[wifi] got address`, `[rtsp] listening`).
4. **Drive it.**
   - `scripts/uart.sh send "COMMAND"` types a shell command over UART; the answer lands in the log. This is the way to reach the shell: every app with a console has it.
   - `scripts/telnet.py HOST COMMAND...` runs shell commands over the network and prints the answers. Only the camera app has a telnet console, and the user can turn it off in the web UI; the setting is stored in flash and survives a reflash. Use it only when the UART is busy, and expect it to be refused.
   - `scripts/soak.sh LOG SECONDS COMMAND...` runs a load (an `ffmpeg` stream, a `curl` loop) until the time is up or the chip resets, and prints `survived`, `RESET after Ns` with the crash dump, or `load exited`.
5. **Leave the board** with the firmware the user expects. Say which build is on it when you stop.

Flashing replaces the user's app, so a flash run is not an iteration of the probe cycle: there is no 5-try limit, but the user may set one.

## probe.cpp invariants

Always uphold these — every experiment, no exceptions:

```cpp
int main() {
    wdt_down();               // FIRST — disables watchdog immediately
    platform_stdio_init();
    busy_wait_ms(20);         // with --speed, the first ~5 ms after go arrive garbled (see F8 in known_issues.md)
    setvbuf(stdout, NULL, _IONBF, 0);  // unbuffered — output visible even on crash

    wdt_set(10000);           // set 10 s period
    wdt_up();                 // start watchdog — wdt_set alone does not activate it

    // --- experiment code ---

    printf("\r\n%u / %u passed\r\n", g_passed, g_total);
    printf("==END==\r\n");   // sentinel — bkloader stops capture here
    wdt_reboot(100);          // clean reset — chip ready for next flash
    return 0;
}
```

The "output visible even on crash" guarantee on line 4 holds only for the unbuffered
`platform_stdio` backend, where every byte goes straight to the TX FIFO. If the
experiment links `platform_buffered_stdio_uart2` instead, output reaches the wire only
when the TX interrupt runs — so anything printed after interrupts are torn down, or
right before `wdt_reboot()`, is lost with the queue and the capture ends mid-experiment
with no hint why. Call `platform_stdio_flush()` before `wdt_reboot()` and after any
`intc_disable_irq_source()`, or link the unbuffered backend when the experiment does not
need the buffered one.

## Timing from IRAM

All probe experiments run from IRAM. The chip's instruction cache covers only the
flash XIP address space — IRAM fetches are always cache misses and pay full memory
latency. Effective code throughput from IRAM is ~57 % of rated CPU speed (stable
4/7 ratio confirmed by `cpu_speed` shell command). The CPU oscillator is unchanged.

Consequences for probe experiments:

- `busy_wait_ms(20)` in the template delivers ~35 ms, not 20 ms — this is fine
  for the post-`go` garbage window (F8) but do not rely on it for precise timing.
- Do not use `busy_wait_*` to measure or create calibrated delays in experiments.
  Use `hardware_time` (`get_absolute_time`, `absolute_time_diff_us`) instead —
  the hardware timer is independent of the CPU fetch path and is accurate.
- The `cpu_speed` shell command run from IRAM reports a lower "CPU freq" than the
  actual oscillator. This is misleading: it reflects reduced throughput due to
  wait states, not a lower clock. Disregard `cpu_speed` output when the chip is
  running IRAM firmware.

## Troubleshooting

| Symptom | Cause | Fix |
|---|---|---|
| `Port … is busy` | tio or another terminal has the port open | Close tio / terminal, retry |
| `Port … not found` | Device not connected or wrong port | Check USB cable; re-run `find /dev -maxdepth 1 \( -name 'ttyUSB*' -o -name 'ttyACM*' \)` |
| `Timed out waiting for shell prompt` | Chip hung or wrong firmware flashed | Power-cycle the board, or briefly connect CEN to GND |
| `Failed to switch baud rate` | Firmware missing `speed` command | Use without `--speed`, or flash `ram_loader` |
| `Permission denied` on `/dev/tty*` | User not in the serial port group | `sudo usermod -aG dialout $USER` (Ubuntu/Debian) or `uucp` (Arch), then re-login |

## Adding drivers to an experiment

Find available drivers under `src/platform/drivers/` — each subdirectory is one library (`hardware_<block>`). Public headers are in `include/hardware/<block>.h` inside that directory.

To use a driver: include its header in `probe.cpp` and add the library name to `target_link_libraries` in `src/tests/probe/CMakeLists.txt`.

## ARM-mode assembly (`probe_arm.S`)

`src/tests/probe/probe_arm.S` is a permanent fixture — always compiled and linked. Use it for any code that must run in ARM mode (not Thumb), such as exception handlers, `SUBS PC, LR, #offset` returns, or code that cannot be expressed in C/Thumb.

- The file uses `.arm` — all functions in it are ARM-mode regardless of the gcc default.
- Declare symbols in `probe.cpp` as `extern "C"` and reference them normally.
- When starting a fresh experiment that doesn't need ARM code: leave the file with a minimal stub (at least one exported symbol so the linker doesn't warn).
- When the experiment needs an exception handler or other ARM-mode routine: write it here.

Key facts for ARM exception handlers on this chip (ARM968E-S, ARMv5TE):

| Exception | LR_mode (ARM state fault) | LR_mode (Thumb state fault) | Return to next instruction | Confirmed |
|---|---|---|---|---|
| Undefined instruction | `fault_addr + 4` | `fault_addr + 2` | `MOVS PC, LR` | **hardware** |
| Prefetch Abort | `fault_addr + 4` | `fault_addr + 4` | `MOVS PC, LR` | spec only |
| Data Abort | `fault_addr + 8` | `fault_addr + 6` | `SUBS PC, LR, #4` | spec only |

Hardware-confirmed UNDEFINED details (probe result, ARM state, fault at `0x000F0000`):
- `LR_und = 0x000F0004` = `fault_addr + 4` ✓
- `SPSR_und = 0x000000D3` = SVC mode, ARM state, IRQ+FIQ masked
- Return to next instruction: `MOVS PC, LR`

Data Abort hookability from IRAM context: the bootloader's DABORT handler at `0x00000628` does read `hook_dabort` at `0x00400014` (confirmed by disassembly of `bootloaders/bootloader_a9_v720_crc.bin` after `tools/uncrc`). However, installing a handler via `hook_dabort` and triggering `0x00200000` (flash mirror CRC abort) did not route to the installed handler in repeated tests from IRAM. Root cause not resolved. Data Abort hooks may work from flashed firmware but are unreliable from IRAM.

Mode switch without CPS (ARMv5, no CPS instruction):
```asm
mrs  r0, cpsr
bic  r0, r0, #0x1F
orr  r0, r0, #0x13   /* 0x13 = SVC, 0x1F = SYS, 0x12 = IRQ, 0x11 = FIQ, 0x17 = ABT */
msr  cpsr_c, r0
```

ABT and UND mode stacks are initialised. Both share the 16-byte UNUSED stack at `0x43E030`–`0x43E03F` (SP = `0x43E040`). The bootloader's dispatch code pushes `{r0, r1}` (8 bytes) before calling the installed handler, so the effective usable space in the handler itself is 8 bytes. Keep handlers register-only (no push/pop) unless you switch to a larger stack first.

UART FIFO drain before triggering exceptions: `printf()` leaves bytes queued in the UART TX FIFO. If an exception handler writes to UART immediately after, the FIFO may be full and writes are silently dropped. Always call `busy_wait_ms(50)` after the last `printf` and before the fault trigger, and poll `wr_ready` (bit 20 of `fifo_status`) inside the handler before each byte write.
