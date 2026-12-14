#pragma once

#include <stdint.h>

#include <FreeRTOS.h>

// The camera of this app together with its one frame buffer. Both have one owner at a time: the caller whose
// camera_source_open() returned Opened, until it calls camera_source_close().

enum class CameraOpen {
    Opened,
    Busy,   // another owner has the camera
    Failed, // the camera did not start; the reason is in the log
};

enum class Viewer : uint8_t {
    None,
    Web,
    Rtsp,
};

// The present owner, for showing who holds the camera.
struct CameraSession {
    Viewer     viewer; // None while the camera is closed
    uint32_t   peer;   // the viewer's address, host byte order; 0 when unknown
    TickType_t started;
    uint32_t   frames; // frames handed to the viewer so far
};

// `peer` is in host byte order.
CameraOpen camera_source_open(Viewer viewer, uint32_t peer);
void       camera_source_close();

// Copies the next whole frame into the buffer and points *frame at it. Returns the frame size (> 0) or an
// error of camera_read_frame(); a frame too large for the buffer is skipped.
int camera_source_read_frame(const uint8_t **frame, uint32_t timeout_ms);

CameraSession camera_source_session();

// The sensor found by the last open, or nullptr before the first one.
const char *camera_source_sensor();
