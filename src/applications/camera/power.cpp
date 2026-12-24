#include "app/power.h"

#ifdef KEY_PWR_PIN

#include <stdint.h>
#include <stdio.h>

#include <FreeRTOS.h>
#include <task.h>

#include "hardware/deep_sleep.h"
#include "wifi/ap.h"
#include "wifi/sta.h"

#include "app/camera_source.h"
#include "app/config.h"
#include "app/ir_led.h"
#include "app/main_task.h"
#include "app/ota.h"

constexpr uint32_t CAMERA_STOP_MS = 5000;
constexpr uint32_t WIFI_STOP_MS   = 6000;

static volatile bool g_powering_off = false;

bool power_off_active() { return g_powering_off; }

// Takes both interfaces down, so clients are told and the radio is idle. Only the running config changes: the
// stored one brings Wi-Fi back at the next boot.
static void stop_wifi() {
    taskENTER_CRITICAL();
    g_config.ap_enabled  = false;
    g_config.sta_enabled = false;
    taskEXIT_CRITICAL();
    main_task_config_changed();

    for (uint32_t waited = 0; waited < WIFI_STOP_MS && (wifi_ap_is_up() || wifi_sta_is_up()); waited += 100) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

void power_off() {
    taskENTER_CRITICAL();
    const bool claimed = !g_powering_off && !ota_active();
    if (claimed) g_powering_off = true;
    taskEXIT_CRITICAL();
    if (!claimed) {
        printf("[power] a firmware update or a power off is running\r\n");
        return;
    }

    printf("[power] switching off, the power key switches on again\r\n");
    ir_led_set(false);
#ifdef CAMERA_I2C
    camera_source_suspend(CAMERA_STOP_MS);
#endif
    // A settings write that began before the flag was set ends within this time. It must not see Wi-Fi switched off.
    vTaskDelay(pdMS_TO_TICKS(1000));

    const bool ap_enabled  = g_config.ap_enabled;
    const bool sta_enabled = g_config.sta_enabled;
    stop_wifi();

    vTaskDelay(pdMS_TO_TICKS(200)); // the console output goes out

    // The flag keeps updates out. Should one run all the same, sleeping would cut it short.
    if (ota_active()) {
        printf("[power] a firmware update is running, staying on\r\n");
        taskENTER_CRITICAL();
        g_config.ap_enabled  = ap_enabled;
        g_config.sta_enabled = sta_enabled;
        taskEXIT_CRITICAL();
        main_task_config_changed();
        g_powering_off = false; // the update resumes the camera when it ends
        return;
    }
    deep_sleep_enter(KEY_PWR_PIN);
}

#endif // KEY_PWR_PIN
