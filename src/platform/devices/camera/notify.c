#include "notify.h"

#include "platform/cpu.h"

#ifdef PLATFORM_FREERTOS

#include <FreeRTOS.h>
#include <task.h>

// The last notification index, so index 0 stays free for the task's own code.
#define NOTIFY_INDEX (configTASK_NOTIFICATION_ARRAY_ENTRIES - 1)

static TaskHandle_t volatile g_waiter;

void notify_wait(const uint32_t max_ms) {
    if (xTaskGetSchedulerState() != taskSCHEDULER_RUNNING) {
        WFI();
        return;
    }

    const TickType_t ticks = pdMS_TO_TICKS(max_ms);
    g_waiter               = xTaskGetCurrentTaskHandle();
    ulTaskNotifyTakeIndexed(NOTIFY_INDEX, pdTRUE, ticks > 0 ? ticks : 1);
    g_waiter = NULL;
}

void notify_post(void) {
    const TaskHandle_t waiter = g_waiter;
    if (waiter == NULL) return;

    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveIndexedFromISR(waiter, NOTIFY_INDEX, &woken);
    portYIELD_FROM_ISR(woken);
}

#else

void notify_wait(const uint32_t max_ms) {
    (void)max_ms;
    WFI();
}

void notify_post(void) {}

#endif
