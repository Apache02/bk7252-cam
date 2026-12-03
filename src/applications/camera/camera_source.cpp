#include "app/camera_source.h"

#include "board.h"

// A board without a camera has nothing to open.
#ifdef CAMERA_I2C

#include <errno.h>
#include <stdio.h>

#include <task.h>

#include "device/camera.h"

#define FRAME_MIN_BYTES (24 * 1024)
#define FRAME_MAX_BYTES 47104
#define FRAME_BUF_BYTES (48 * 1024)

alignas(4) static uint8_t g_frame[FRAME_BUF_BYTES];

// Written by the owner, read by anyone through camera_source_session().
static CameraSession g_session;
static const char   *g_sensor;

CameraOpen camera_source_open(const Viewer viewer, const uint32_t peer) {
    const camera_config_t config = {
        .sensor          = nullptr,
        .frame_min_bytes = FRAME_MIN_BYTES,
        .frame_max_bytes = FRAME_MAX_BYTES,
    };
    const int rc = camera_start(&config);
    if (rc == -EBUSY) return CameraOpen::Busy;
    if (rc != 0) {
        printf("[camera] start failed: %s\r\n", camera_strerror(rc));
        return CameraOpen::Failed;
    }

    camera_info_t info;
    if (camera_get_info(&info) == 0) {
        g_sensor = info.sensor;
        printf("[camera] ready, sensor: %s\r\n", info.sensor);
    }

    taskENTER_CRITICAL();
    g_session = {.viewer = viewer, .peer = peer, .started = xTaskGetTickCount(), .frames = 0};
    taskEXIT_CRITICAL();
    return CameraOpen::Opened;
}

void camera_source_close() {
    taskENTER_CRITICAL();
    g_session = {};
    taskEXIT_CRITICAL();
    camera_stop();
}

CameraSession camera_source_session() {
    taskENTER_CRITICAL();
    const CameraSession session = g_session;
    taskEXIT_CRITICAL();
    return session;
}

const char *camera_source_sensor() { return g_sensor; }

int camera_source_read_frame(const uint8_t **frame, const uint32_t timeout_ms) {
    int size;
    do {
        size = camera_read_frame(g_frame, sizeof(g_frame), timeout_ms);
    } while (size == -ENOSPC);

    if (size > 0) {
        *frame = g_frame;
        taskENTER_CRITICAL();
        g_session.frames++;
        taskEXIT_CRITICAL();
    }
    return size;
}

#endif // CAMERA_I2C
