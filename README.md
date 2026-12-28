# BK7252 Camera Firmware

Alternative firmware for cameras built on the BK7252U chip (the "A9" mini camera module and a lightbulb
camera), written without the vendor SDK. Work in progress.

After flashing, the camera starts its own Wi-Fi network named `Beken-xxxxxx` (open, no password).
Connect to it and open <http://192.168.4.1/> in a browser. The page has three tabs:

- **Settings** (opens first) — the camera name, its own network (on/off and name), the Wi-Fi network
  it should join (on/off, name and password), the telnet console and the LED. The camera's MAC
  address is shown here.
- **Camera** — live video.
- **System** — firmware version, reboot, reset the settings.

The video is also served over RTSP at `rtsp://<camera address>/`, carried over TCP or UDP, for
example `ffplay rtsp://192.168.4.1/`. Several viewers can watch at the same time, for example a
browser and a player, but only one of them over RTSP.

---

## What you need

- One of these camera boards. The name is the one used in the firmware file names.

  | Board | Printed on the board | Console UART |
  |---|---|---|
  | `A9_B_V1_3` | `A9_B / V1.3_2205i6` | UART2 |
  | `A9_20211124` | `20211124` | UART1 |
  | `HB6_V1_0D211115` | `HB6 / V1.0D211115` | UART1 |
  | `A9_CUS2` | `A9_CUS2-V1.0` | UART1 |
  | `XY_SA_V1_6` | `XY-SA_V1.6` | UART2 |

  Supported camera sensors: HI704, GC0309, GC0310, GC0311, GC0329.
- A 3.3 V USB–UART adapter connected to the console UART of the board (TX, RX, GND).
- A Linux shell with Python 3 (on Windows: WSL2). The Python packages are listed in
  `tools/flasher/requirements.txt`.
- The flashing tools from this repository:
  ```sh
  git clone https://github.com/Apache02/bk7252-cam.git
  cd bk7252-cam
  ```
- The firmware image for your board, `camera-<board>-<version>_crc.bin`, from the
  [releases page](https://github.com/Apache02/bk7252-cam/releases).

The camera keeps its factory bootloader, and flashing replaces only the application. The new
firmware also keeps its settings in the last 4 KB of the first 2 MB of flash (`0x1FF000`), where the
factory firmware may have its own data. On `XY_SA_V1_6` they are at `0x140000` instead, which the factory
firmware leaves blank. So back up the whole flash too, not only the application.

---

## Flashing

`<port>` is the serial port of the adapter. It depends on the system, usually it is `/dev/ttyUSB0`.
The tools use that one by default, so `--port` is only needed when the port is different.

**1. Back up the factory firmware.** This is the only way back, so do not skip it. Keep both files:
the application, and the first 2 MB of flash with the factory data.

```sh
mkdir -p backups
tools/flasher/uartreader --port <port> --segment app -o backups/app_original_crc.bin
tools/flasher/uartreader --port <port> --segment full2m -o backups/full_original_crc.bin
```

**2. Flash the camera firmware.**

```sh
tools/flasher/uartprogram --port <port> --segment app camera-<board>-<version>_crc.bin
```

**3. Open the camera's Wi-Fi network** `Beken-xxxxxx` and go to <http://192.168.4.1/>. The video is
on the **Camera** tab.

### Lightbulb camera (`XY_SA_V1_6`)

**Never connect the UART adapter while the camera is on mains power.** Unplug it from the lamp socket,
disconnect the two-wire plug of the lamp base from `5V` / `GND` on the board, and power the board from a
5 V supply there. The console is on the `DEBUG` holes: `G` is GND, `T` goes to RX of the adapter and `R`
to TX.

Only the video works on this board so far. The motors, the lights, the light sensor, the speaker and the SD
card are not supported.

### Going back to the factory firmware

```sh
tools/flasher/uartprogram --port <port> --segment app backups/app_original_crc.bin
```

Both tools work with the factory bootloader only. If you installed this project's bootloader
(see [`docs/custom-bootloader.md`](docs/custom-bootloader.md)), use `tools/bkloader flash <file>`
and `tools/bkloader backup` instead.

---

## For developers

Building, running code from RAM, the source layout and the custom bootloader are in
[`docs/development.md`](docs/development.md).

---

## License

MIT — see [`LICENSE`](LICENSE). Vendor binaries and code taken from other projects
keep their own terms; see [`NOTICE`](NOTICE).
