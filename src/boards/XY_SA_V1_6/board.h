#pragma once

// Board print: XY-SA_V1.6 (lightbulb pan/tilt camera)
// UART2, Camera: GC0329 on I2C1, IR flashlight, 1 button, 1 LED. Pins taken from the stock firmware.
// The motors, the white LEDs, the light sensor and the speaker have no driver yet; their outputs are held low.

#define BOARD_SOC_CHIP bk7221u

// The UART the console (stdio, shell, bootloader) runs on: 1 or 2.
// UART1 cannot be used: P10 is the speaker amplifier enable.
#define BOARD_STDIO_UART (2)

// Held low from the start of main(): pan motor P2-P5, tilt motor P15 P18 P24 P26, IR P6 P7,
// speaker amplifier P10, white LEDs P23. All of them are active high.
#define BOARD_OUTPUT_LOW_PINS {2, 3, 4, 5, 15, 18, 24, 26, 6, 7, 10, 23}

// The watchdog runs from before main() with this period, so a hang during the start still resets
// the chip into the bootloader. The watchdog task takes over with its own shorter period.
#define BOOT_WATCHDOG_MS (30000)

#define LED_PIN                 (13)
#define LED_PIN_INVERTED        (1)
// The stock firmware switches P6 together with P7. Here P6 stays low.
#define FLASHLIGHT_PIN          (7)
#define FLASHLIGHT_PIN_INVERTED (0)
// No KEY_PWR_PIN: the board has no power key.
#define KEY_MODE_PIN            (19)

#define CAMERA_POWER_METHOD      "VDDRAM"
#define CAMERA_POWER_VDDRAM_VOLT SCTRL_VDDRAM_3V3
#define CAMERA_I2C               "i2c1"

// 0x1FF000 holds the device ID and keys of the stock firmware. This sector is outside every
// partition of the bootloader and blank from the factory.
#define FLASH_KV_ADDR 0x140000u
