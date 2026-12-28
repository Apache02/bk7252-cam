#pragma once

#include "platform/http_server.h"

// Firmware update over the network, for the vendor bootloader, on a board that defines OTA_DOWNLOAD_END. The body of the PUT
// is a package made by tools/ota_pack.py. It goes to the `download` partition, and the bootloader installs
// it at the next boot; see "WiFi OTA" in docs/vendor_ota.md. No authentication, as everywhere else on the
// camera.

// PUT handler for /ota. Answers 200 and reboots when the package is stored, otherwise says why not. The method
// has to stay PUT: a browser lets any web page send a POST here, but asks the camera first for a PUT, and the
// camera does not allow it.
void ota_service(const http_request_t *request, http_response_t *response, void *user);

// True while an update uses the flash. The flash driver has no lock, so nothing else may write then.
bool ota_active();

// Removes a package the bootloader has not removed itself. Call it once at boot. Left in place, it would
// be installed over an application flashed over UART later.
void ota_discard_stale();
