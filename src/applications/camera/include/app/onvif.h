#pragma once

#include "platform/http_server.h"

// ONVIF, just enough for a video recorder to find the camera and add it: WS-Discovery, and the
// device and media services on the HTTP server. One profile, JPEG, streamed by the RTSP server. No
// authentication, as everywhere else on the camera.

// Answers WS-Discovery probes on UDP port 3702. Needs the network stack running.
void onvif_discovery_start();

// POST handler for both /onvif/device_service and /onvif/media_service: each takes every operation.
// An operation it does not know gets a SOAP fault.
void onvif_service(const http_request_t *request, http_response_t *response, void *user);
