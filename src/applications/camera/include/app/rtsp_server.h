#pragma once

// Serves the camera over RTSP on port 554 as RTP/JPEG, carried inside the RTSP connection (RTP over TCP).
// One client at a time; PLAY gets 503 while someone else has the camera. Needs the network stack running.
void rtsp_server_start();
