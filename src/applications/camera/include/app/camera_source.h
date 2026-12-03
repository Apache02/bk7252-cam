#pragma once

#include <stdint.h>

// The camera of this app together with its one frame buffer. Both have one owner at a time: the caller whose
// camera_source_open() returned Opened, until it calls camera_source_close().

enum class CameraOpen {
    Opened,
    Busy,   // another owner has the camera
    Failed, // the camera did not start; the reason is in the log
};

CameraOpen camera_source_open();
void       camera_source_close();

// Copies the next whole frame into the buffer and points *frame at it. Returns the frame size (> 0) or an
// error of camera_read_frame(); a frame too large for the buffer is skipped.
int camera_source_read_frame(const uint8_t **frame, uint32_t timeout_ms);
