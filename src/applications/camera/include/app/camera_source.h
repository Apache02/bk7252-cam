#pragma once

#include <stddef.h>
#include <stdint.h>

#include <FreeRTOS.h>

// The camera of this app as a source of frames for any number of viewers at once. A task of its own reads
// the camera into one frame buffer, and every viewer reads that buffer:
//
//     const int id = camera_source_attach(Viewer::Web, peer);
//     uint32_t seq = 0;
//     for (;;) {
//         const uint8_t *frame;
//         const int size = camera_source_acquire(id, &frame, &seq, timeout_ms);
//         if (size < 0) break;
//         ... send frame ...
//         camera_source_release(id);
//     }
//     camera_source_detach(id);
//
// The task overwrites the buffer only when no viewer holds it, so the slowest viewer sets the pace for all.
// The camera starts with the first viewer and stops a while after the last one leaves.

enum class Viewer : uint8_t {
    None,
    Web,
    Rtsp,
    Snapshot,
};

constexpr size_t CAMERA_VIEWERS_MAX = 4;

struct ViewerInfo {
    Viewer     viewer;
    uint32_t   peer; // host byte order; 0 when unknown
    TickType_t started;
    uint32_t   frames; // frames acquired so far
};

// `peer` is in host byte order. Returns an id, or -EBUSY when CAMERA_VIEWERS_MAX viewers are attached.
int  camera_source_attach(Viewer viewer, uint32_t peer);
void camera_source_detach(int id);

// Waits for a frame newer than *seq and newer than the attach, holds it, and points *frame at it; *seq
// becomes its number. Returns the size (> 0), -ETIMEDOUT, or the error the camera failed with (it is tried
// again while viewers stay). Every frame returned has to be released before the next acquire.
int  camera_source_acquire(int id, const uint8_t **frame, uint32_t *seq, uint32_t timeout_ms);
void camera_source_release(int id);

// True for the -ETIMEDOUT of camera_source_acquire(), for code that has lwIP's errno numbers instead of newlib's.
bool camera_source_timed_out(int result);

// The attached viewers; returns how many were written.
size_t camera_source_viewers(ViewerInfo *out, size_t max);

// Stops the camera and turns viewers away until camera_source_resume(). Attached viewers get -EBUSY from
// acquire. Returns false when the camera has not stopped in time; it is then still suspended.
bool camera_source_suspend(uint32_t timeout_ms);
void camera_source_resume();

// The sensor of the last start, or nullptr before the first one.
const char *camera_source_sensor();
