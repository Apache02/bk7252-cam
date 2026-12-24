#include "app/camera_source.h"

#include "board.h"

// A board without a camera has nothing to open.
#ifdef CAMERA_I2C

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <task.h>

#include "device/camera.h"

#include "app/ir_led.h"

#define count_of(x) (sizeof(x) / sizeof(x[0]))

#define FRAME_MIN_BYTES (24 * 1024)
#define FRAME_MAX_BYTES 47104
#define FRAME_BUF_BYTES (48 * 1024)

// The camera keeps running this long after the last viewer, so a viewer that comes back, or a snapshot,
// gets a frame at once instead of after a start of about 2 s.
#define STOP_DELAY_MS 10000

// A camera that sends nothing for this long is stopped and started again.
#define FRAME_WAIT_MS 3000

// After a failed start, the next try waits this long.
#define RETRY_MS 1000

// Index 0 stays free for the tasks' own use; the camera driver takes the last one.
#define NOTIFY_INDEX 1

namespace {

struct Slot {
    bool         used;
    bool         holding; // has the buffer for reading
    ViewerInfo   info;
    bool         owed;    // was waiting when a frame came; the buffer is kept until it takes that frame
    uint32_t     min_seq; // the frame in the buffer at attach; only newer ones are handed out
    TaskHandle_t waiter;  // waits in acquire()
};

alignas(4) uint8_t g_frame[FRAME_BUF_BYTES];

// All below is shared with the task and changed only in a critical section.
Slot        g_slots[CAMERA_VIEWERS_MAX];
uint32_t    g_seq;     // number of the frame in g_frame; 0 before the first
int         g_size;    // size of that frame, 0 while there is none or it is being written
int         g_error;   // why the camera has no frames, handed to waiters; 0 when it works
unsigned    g_readers; // slots holding the buffer
bool        g_writer_waits;
bool        g_suspended;
bool        g_running; // the camera is started, or about to be
const char *g_sensor;

TaskHandle_t g_task;
StaticTask_t g_task_tcb;
StackType_t  g_task_stack[configMINIMAL_STACK_SIZE * 3];

void wake(const TaskHandle_t task) {
    if (task) xTaskNotifyGiveIndexed(task, NOTIFY_INDEX);
}

bool sleep_until_woken(const TickType_t ticks) { return ulTaskNotifyTakeIndexed(NOTIFY_INDEX, pdTRUE, ticks) != 0; }

// Wakes every viewer waiting in acquire(). Called in a critical section.
void wake_waiters(const bool new_frame) {
    for (Slot &slot : g_slots) {
        if (slot.used && slot.waiter) {
            wake(slot.waiter);
            slot.waiter = nullptr;
            slot.owed   = new_frame;
        }
    }
}

// The viewers run at the task's priority, so without this the task would take the buffer back before a
// woken viewer gets to read it. Called in a critical section.
bool buffer_free() {
    if (g_readers != 0) return false;
    for (const Slot &slot : g_slots) {
        if (slot.used && slot.owed) return false;
    }
    return true;
}

// Called in a critical section; true when the task has to be woken.
bool writer_may_go() {
    if (!g_writer_waits || !buffer_free()) return false;
    g_writer_waits = false;
    return true;
}

unsigned viewer_count() {
    taskENTER_CRITICAL();
    unsigned count = 0;
    for (const Slot &slot : g_slots) count += slot.used ? 1 : 0;
    taskEXIT_CRITICAL();
    return count;
}

void publish(const int size, const int error) {
    taskENTER_CRITICAL();
    if (size > 0) {
        g_seq = g_seq + 1 == 0 ? 1 : g_seq + 1;
        g_size = size;
    }
    g_error = error;
    wake_waiters(size > 0);
    taskEXIT_CRITICAL();
}

// Returns once no viewer holds the buffer or still has to take its frame, and marks it as being written.
void take_buffer() {
    for (;;) {
        taskENTER_CRITICAL();
        const bool free = buffer_free();
        if (free) {
            g_size = 0;
        } else {
            g_writer_waits = true;
        }
        taskEXIT_CRITICAL();
        if (free) return;
        sleep_until_woken(portMAX_DELAY);
    }
}

int start_camera() {
    const camera_config_t config = {
        .sensor          = nullptr,
        .frame_min_bytes = FRAME_MIN_BYTES,
        .frame_max_bytes = FRAME_MAX_BYTES,
    };
    const int rc = camera_start(&config);
    if (rc != 0) {
        printf("[camera] start failed: %s\r\n", camera_strerror(rc));
        return rc;
    }

    camera_info_t info;
    if (camera_get_info(&info) == 0) {
        g_sensor = info.sensor;
        printf("[camera] ready, sensor: %s\r\n", info.sensor);
    }
    return 0;
}

void stop_camera() {
    camera_stop();
    taskENTER_CRITICAL();
    g_size = 0;
    taskEXIT_CRITICAL();
}

// The colour filter is useless under infrared light, so the picture goes monochrome with the IR LEDs. The registers
// are what the stock firmware writes. Only for this task, between frames: the I2C bus is gone once the camera stops.
void set_mono(const bool on) {
    if (!g_sensor || strcmp(g_sensor, "gc0309") != 0) return;
    if (on) {
        camera_sensor_write(0xBA, 0x00);
        camera_sensor_write(0xBB, 0x00);
    }
    camera_sensor_write(0x23, on ? 0x02 : 0x00);
}

__dead2 void source_task(__unused void *params) {
    bool       running    = false;
    bool       mono       = false; // what the sensor is set to
    TickType_t idle_since = 0; // when the last viewer left; 0 while there are viewers

    for (;;) {
        const bool       viewers = viewer_count() > 0;
        const TickType_t now     = xTaskGetTickCount();

        if (viewers) {
            idle_since = 0;
        } else if (!running) {
            sleep_until_woken(portMAX_DELAY);
            continue;
        } else if (idle_since == 0 && !g_suspended) {
            idle_since = now;
        } else if (g_suspended || now - idle_since >= pdMS_TO_TICKS(STOP_DELAY_MS)) {
            stop_camera();
            running    = false;
            g_running  = false;
            idle_since = 0;
            printf("[camera] stopped, no viewers\r\n");
            continue;
        }

        if (!running) {
            // One step with the check, so camera_source_suspend() never misses a camera about to start.
            taskENTER_CRITICAL();
            const bool may_start = !g_suspended;
            g_running            = may_start;
            taskEXIT_CRITICAL();
            if (!may_start) {
                sleep_until_woken(pdMS_TO_TICKS(RETRY_MS));
                continue;
            }

            const int rc = start_camera();
            if (rc != 0) {
                g_running = false;
                publish(0, rc);
                sleep_until_woken(pdMS_TO_TICKS(RETRY_MS));
                continue;
            }
            running = true;
            mono    = false; // the start has loaded the sensor's own settings
        }

        if (ir_led_is_on() != mono) {
            mono = !mono;
            set_mono(mono);
        }

        take_buffer();
        int size;
        do {
            size = camera_read_frame(g_frame, sizeof(g_frame), FRAME_WAIT_MS);
        } while (size == -ENOSPC);

        if (size < 0) {
            printf("[camera] no frame: %s, restarting\r\n", camera_strerror(size));
            stop_camera();
            running   = false;
            g_running = false;
            publish(0, size);
            continue;
        }
        publish(size, 0);
    }
}

} // namespace

int camera_source_attach(const Viewer viewer, const uint32_t peer) {
    int id = -EBUSY;

    taskENTER_CRITICAL();
    for (size_t i = 0; i < count_of(g_slots) && !g_suspended; i++) {
        if (!g_slots[i].used) {
            g_slots[i] = {.used    = true,
                          .holding = false,
                          .info    = {.viewer = viewer, .peer = peer, .started = xTaskGetTickCount(), .frames = 0},
                          .owed    = false,
                          .min_seq = g_seq,
                          .waiter  = nullptr};
            id = static_cast<int>(i);
            break;
        }
    }
    // The first viewer creates the task. Until it exists g_task stays null and nobody wakes it: it looks at
    // the slots as soon as it runs.
    static bool claimed = false;
    const bool  create  = id >= 0 && !claimed;
    if (create) claimed = true;
    taskEXIT_CRITICAL();

    if (create) {
        const TaskHandle_t task = xTaskCreateStatic(source_task, "camera", count_of(g_task_stack), nullptr,
                                                    configMAX_PRIORITIES - 3, g_task_stack, &g_task_tcb);
        taskENTER_CRITICAL();
        g_task = task;
        taskEXIT_CRITICAL();
    } else if (id >= 0) {
        wake(g_task);
    }
    return id;
}

void camera_source_detach(const int id) {
    camera_source_release(id);
    taskENTER_CRITICAL();
    g_slots[id] = {};
    taskEXIT_CRITICAL();
    wake(g_task);
}

int camera_source_acquire(const int id, const uint8_t **frame, uint32_t *seq, const uint32_t timeout_ms) {
    const TickType_t start = xTaskGetTickCount();
    const TickType_t limit = pdMS_TO_TICKS(timeout_ms);
    Slot            &slot  = g_slots[id];

    for (;;) {
        taskENTER_CRITICAL();
        const uint32_t after = *seq > slot.min_seq ? *seq : slot.min_seq;
        int            rc    = 0;
        if (g_suspended) {
            rc = -EBUSY;
        } else if (g_size > 0 && g_seq != after) {
            slot.holding = true;
            slot.info.frames++;
            g_readers++;
            *frame = g_frame;
            *seq   = g_seq;
            rc     = g_size;
        } else if (g_error != 0) {
            rc = g_error;
        } else {
            slot.waiter = xTaskGetCurrentTaskHandle();
        }
        if (rc != 0) slot.owed = false;
        const bool wake_writer = rc < 0 && writer_may_go();
        taskEXIT_CRITICAL();
        if (wake_writer) wake(g_task);
        if (rc != 0) return rc;

        const TickType_t waited = xTaskGetTickCount() - start;
        if (waited >= limit || !sleep_until_woken(limit - waited)) {
            taskENTER_CRITICAL();
            slot.waiter = nullptr;
            const bool timed_out = xTaskGetTickCount() - start >= limit;
            if (timed_out) slot.owed = false;
            const bool wake_writer_on_timeout = timed_out && writer_may_go();
            taskEXIT_CRITICAL();
            if (wake_writer_on_timeout) wake(g_task);
            if (timed_out) return -ETIMEDOUT;
        }
    }
}

bool camera_source_timed_out(const int result) { return result == -ETIMEDOUT; }

void camera_source_release(const int id) {
    taskENTER_CRITICAL();
    Slot &slot = g_slots[id];
    bool  wake_writer = false;
    if (slot.holding) {
        slot.holding = false;
        g_readers--;
        wake_writer = writer_may_go();
    }
    taskEXIT_CRITICAL();
    if (wake_writer) wake(g_task);
}

size_t camera_source_viewers(ViewerInfo *out, const size_t max) {
    size_t count = 0;
    taskENTER_CRITICAL();
    for (const Slot &slot : g_slots) {
        if (slot.used && count < max) out[count++] = slot.info;
    }
    taskEXIT_CRITICAL();
    return count;
}

bool camera_source_suspend(const uint32_t timeout_ms) {
    taskENTER_CRITICAL();
    g_suspended = true;
    wake_waiters(false);
    taskEXIT_CRITICAL();
    wake(g_task);

    for (uint32_t waited = 0; viewer_count() > 0 || g_running; waited += 50) {
        if (waited >= timeout_ms) return false;
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    return true;
}

void camera_source_resume() { g_suspended = false; }

const char *camera_source_sensor() { return g_sensor; }

#endif // CAMERA_I2C
