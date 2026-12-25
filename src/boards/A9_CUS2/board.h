#pragma once

// Board print: A9_CUS2-V1.0
// UART1, Camera: GC0309 on I2C2, IR flashlight, 2 buttons, 1 LED. Pins taken from the stock firmware.

#define BOARD_SOC_CHIP bk7221u

// The UART the console (stdio, shell, bootloader) runs on: 1 or 2.
// UART2 shares P0/P1 with I2C2, which the camera uses.
#define BOARD_STDIO_UART (1)

#define LED_PIN                 (4)
#define LED_PIN_INVERTED        (1)
#define FLASHLIGHT_PIN          (6)
#define FLASHLIGHT_PIN_INVERTED (0)
#define KEY_PWR_PIN             (5)
#define KEY_MODE_PIN            (13)

// Half of the battery voltage, inside the chip.
#define BATTERY_ADC_CHANNEL (0)

// The stock firmware powers VDDRAM from its start and never turns it off. It is probably what keeps the
// board on when it runs from the battery, so it is held here too.
#define VDDRAM_HOLD_VOLT SCTRL_VDDRAM_3V3

// The stock firmware turns on both P2 and VDDRAM, so both are used here.
#define CAMERA_POWER_METHOD      "GPIO_UP"
#define CAMERA_POWER_GPIO_PIN    (2)
#define CAMERA_POWER_VDDRAM_VOLT SCTRL_VDDRAM_3V3
#define CAMERA_I2C               "i2c2"
#define CAMERA_RESET_PIN         (17)
#define CAMERA_RESET_ACTIVE_LOW  (1)
