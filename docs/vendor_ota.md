# Vendor OTA Package Format (`bootloader_a9_v720_crc.bin`)

How to build a binary that the vendor A9 bootloader (`V(0.1.3)`,
`bootloaders/bootloader_a9_v720_crc.bin`) will install into the `app`
partition. The bootloader is RT-Thread `rt_ota`. On boot it validates the
firmware header at the end of `app`; when that is missing or stale it upgrades
`app` from a package staged in the `download` partition.

Reverse-engineered from the bootloader image and verified end-to-end in the
BK7252 emulator (profile `BK7252_4M`): a self-built AES256 package was erased
in, written 0→100%, and executed (`go os_addr(0x10000)`).

> **4 MiB only.** The A9 bootloader's partition table is a 4 MiB layout
> (`download` at physical `0x2EC000`). On a 2 MiB chip that address wraps into
> the `app` region, so native OTA corrupts the running app. The whole flow
> below applies only when the installed flash is genuinely 4 MiB. See
> `docs/partitions.md`.

---

## Where the package goes

The package (header + body, laid out below) is written raw to the start of the
`download` partition, physical `0x2EC000` (`beken_onchip`, no CRC interleave).
The bootloader reads it from there, decrypts/decompresses the body, erases
`app`, and writes the plaintext firmware to `app` (logical `0x010000`, stored
CRC-interleaved by hardware). It then writes a fresh RBL header to the end of
`app` so the next boot verifies clean.

## Package = RBL header (0x60 bytes) + body

### RBL header

All fields little-endian. Offsets are from the start of the header.

| Offset | Size | Field       | Value for an `app` package                              |
|--------|------|-------------|---------------------------------------------------------|
| `0x00` | 4    | `magic`     | `"RBL\0"` (`52 42 4C 00`)                                |
| `0x04` | 2    | `algo`      | crypt (low byte) + compress (high byte) — see below     |
| `0x06` | 2    | `algo2`     | `0x0000`                                                 |
| `0x08` | 4    | `timestamp` | unix time, informational                                |
| `0x0C` | 16   | `name`      | `"app"` NUL-padded — must match the target partition    |
| `0x1C` | 24   | `version`   | version string, NUL-padded; must differ from installed  |
| `0x34` | 24   | `sn`        | serial string, informational                            |
| `0x4C` | 4    | `crc32`     | CRC32 of the **stored body** padded to `pkg_size`       |
| `0x50` | 4    | `hash`      | FNV-1a of the **raw** (plaintext) firmware              |
| `0x54` | 4    | `raw_size`  | length of the raw firmware, bytes                       |
| `0x58` | 4    | `pkg_size`  | length of the stored body, bytes                        |
| `0x5C` | 4    | `info_crc`  | CRC32 of header bytes `0x00..0x5C`                       |

### `algo` field (offset `0x04`, `u16`)

- **Low byte — encryption.** `0x00` = none, **rejected** with
  `[E/OTA] none encryption Not allow!`. `0x02` = AES256, **required**.
- **High byte — compression.** `0x00` none, `0x01` GZip, `0x02` QuickLZ,
  `0x03` FastLZ. Only `0x00` (no compression) is verified here; the others are
  named in the bootloader's strings but untested.

An AES256, uncompressed `app` package therefore has `algo = 0x0002`.

### Body

1. Start from the raw firmware image — the plaintext bytes that must end up at
   `app`, i.e. the application's flat binary (not CRC-wrapped; hardware adds the
   XIP CRC on write).
2. `raw_size` = its length. Compute `hash` = FNV-1a over these raw bytes.
3. Pad the raw firmware up to a 16-byte multiple with `0x00`.
4. Encrypt with **AES-256-CBC, no padding**:
   - key = `0123456789ABCDEF0123456789ABCDEF` (32 ASCII bytes)
   - iv = `0123456789ABCDEF` (16 ASCII bytes)

   These are the stock RT-Thread defaults; the vendor left them unchanged. They
   are stored as plain ASCII in the bootloader (logical `0xD1C9` / `0xD1B8`).
5. The encrypted bytes are the stored body. `pkg_size` = its length. Compute
   `crc32` = CRC32 of the stored body padded with `0xFF` up to `pkg_size` (with
   no compression `pkg_size` already equals the encrypted length, so no padding
   is added).

### Checksums — exact definitions

- `hash` (FNV-1a, 32-bit): `h = 0x811C9DC5`, then for each raw byte
  `h = ((h XOR byte) * 0x01000193) mod 2^32`.
- `crc32` and `info_crc`: standard zlib/IEEE CRC32.
- `info_crc` is computed last, over the finished header bytes `0x00..0x5C`.

## Build recipe (pseudocode)

```
raw   = application flat binary
hash  = fnv1a(raw)
praw  = raw + 0x00 * ((16 - len(raw) % 16) % 16)
body  = aes256_cbc_encrypt(key, iv, praw)      # no padding
pkg   = len(body)
hdr[0x00] = "RBL\0"
hdr[0x04] = u16(0x0002)                         # AES256, no compression
hdr[0x0C] = "app"
hdr[0x1C] = version                             # must differ from installed
hdr[0x4C] = crc32(body)                         # body already == pkg_size here
hdr[0x50] = hash
hdr[0x54] = len(raw)
hdr[0x58] = pkg
hdr[0x5C] = crc32(hdr[0x00:0x5C])
package   = hdr + body                          # write to download @ 0x2EC000
```

## What the bootloader prints

A valid package upgrades and boots:

```
[I/OTA] OTA firmware(app) upgrade startup.
[I/OTA] The partition 'app' is erasing.
[I/OTA] The partition 'app' erase success.
[I/OTA] OTA Write: [ ... ] 100%
go os_addr(0x10000)..........
```

Common rejections:

| Message                                             | Cause                                   |
|-----------------------------------------------------|-----------------------------------------|
| `none encryption Not allow!`                        | `algo` crypt byte is `0x00`             |
| `Not supported this encryption algorithm(%ld)`      | crypt byte is neither `0x00` nor AES256 |
| `App verify failed! Need to recovery ...`           | `app` RBL absent/stale and no valid package in `download` |

## Open items

- Compression variants (GZip, QuickLZ, FastLZ) are listed by the bootloader but
  not exercised here.
- Whether the bootloader erases `download` after a successful upgrade is not
  confirmed.
- The version-comparison rule that decides "stale" was not traced; a `version`
  that differs from the installed one forces the upgrade.

---

## WiFi OTA (`A9_CUS2` bootloader)

The bootloader on `A9_CUS2-V1.0` is an older build of the same family (RT-Thread OTA 0.2.4, console text
`V(0.1.1)`). It takes the package format above, with these differences:

- `download` is at physical `0x132000`, length `0xCC000`. **Its last sector is the RF calibration
  (`0x1FD000`)**, so a package may use only `0xCB000` bytes.
- The FAL table entry of `download` is at logical `0xD2CC`. Other builds have it elsewhere, so before every update
  the firmware searches the bootloader for the entry and takes the address and length of the partition from it.
- The table does not tell where the RF calibration is. `OTA_DOWNLOAD_END` in the board's `board.h` does, and a board
  without it refuses updates.
- An update starts when the 96-byte header in `download` differs from the one at the end of `app` (logical
  `0x11FFA0`). There is no version or time ordering, so an older version installs as well.
- Before the app is erased, the body CRC32 is checked, then the whole body is decrypted and its FNV-1a hash
  compared. The word at offset `0x20` of the image has to lie in `0x10000-0x120000`, and a CRC-wrapped image is
  refused. A package that fails any check changes nothing.
- After a successful install only the first sector of `download` is erased. After a failed check the package
  stays; the firmware removes it at boot.
- When power is lost during an install, the next boot starts the install again.

`tools/ota_pack.py` makes the package and can send it to `PUT /ota` on the camera (`src/applications/camera/ota.cpp`).
There is no rollback: a package that is valid but does not run needs a UART flash.
