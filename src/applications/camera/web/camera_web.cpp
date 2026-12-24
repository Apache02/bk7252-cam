#include "app/camera_web.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"

#include "platform/http_server.h"
#include "platform/http_server_defaults.h"

#include "board.h"
#include "device/camera.h"
#include "device/soft_rtc.h"

#include "app/battery.h"
#include "app/camera_source.h"
#include "app/config.h"
#include "app/config_json.h"
#include "app/ir_led.h"
#include "app/onvif.h"
#include "app/ota.h"
#include "app/main_task.h"
#include "app/power.h"
#include "app/version.h"
#include "hardware/wdt.h"
#include "wifi/ap.h"
#include "wifi/scan.h"
#include "wifi/sta.h"

#define HTTP_PORT    80
// A stream holds a worker for as long as it lasts; one more for the page, stats and snapshots.
#define HTTP_WORKERS 3
// Without frames nothing is sent, so a closed connection would go unnoticed and hold the stream.
#define FRAME_IDLE_MS 3000
// The first frame waits for the camera to start, about 2 s.
#define FIRST_FRAME_MS 5000

#define BOUNDARY "frame"

// The built frontend, gzipped, generated from frontend/dist/index.html.gz.
extern "C" const unsigned char page_app[];
extern "C" const unsigned      page_app_size;

static void serve_app(__unused const http_request_t *request, http_response_t *response, __unused void *user) {
    http_response_set_content_type(response, "text/html");
    http_response_set_content_encoding(response, "gzip");
    http_respond_binary(response, page_app, page_app_size);
}

#ifdef CAMERA_I2C
// Each part needs its length up front, so a whole frame is copied out of the ring first. The next frame is
// always a fresh one, so a slow client sees the present instead of a growing delay.
static void stream_frames(http_response_t *response, const int viewer) {
    uint32_t         sent    = 0;
    uint32_t         seq     = 0;
    const TickType_t started = xTaskGetTickCount();
    TickType_t       due     = started;

    for (;;) {
        // The deadline advances by whole periods, so the average holds the cap. A late stream starts over
        // from now instead of catching up in a burst.
        const TickType_t now = xTaskGetTickCount();
        if (static_cast<int32_t>(due - now) > 0)
            vTaskDelay(due - now);
        else
            due = now;
        // Read on every frame, so a new setting applies to a running stream.
        const uint8_t fps = g_config.stream_fps;
        due += fps ? pdMS_TO_TICKS(1000 / fps) : 0;

        const uint8_t *frame;
        const int      size = camera_source_acquire(viewer, &frame, &seq, sent == 0 ? FIRST_FRAME_MS : FRAME_IDLE_MS);
        if (size < 0) {
            printf("[http] no frame: %s\r\n", camera_strerror(size));
            break;
        }

        char      part[96];
        const int len = snprintf(part, sizeof(part),
                                 "--" BOUNDARY "\r\n"
                                 "Content-Type: image/jpeg\r\n"
                                 "Content-Length: %u\r\n"
                                 "\r\n",
                                 static_cast<unsigned>(size));

        http_response_set_more(response, true);
        bool ok = http_respond_binary(response, part, len) && http_respond_binary(response, frame, size);
        camera_source_release(viewer);
        http_response_set_more(response, false);
        ok = ok && http_respond_string(response, "\r\n");

        if (!ok) break;
        sent++;
    }

    camera_stats_t stats;
    camera_get_stats(&stats);

    const uint32_t elapsed_ms = pdTICKS_TO_MS(static_cast<uint32_t>(xTaskGetTickCount() - started));
    printf("[http] stream closed after %lu.%03lu s, %lu frames sent, %lu of %lu camera frames lost\r\n",
           elapsed_ms / 1000, elapsed_ms % 1000, sent, static_cast<unsigned long>(stats.frames_lost),
           static_cast<unsigned long>(stats.frames));
}

// One frame taken after the request came, the next one the camera makes.
static void serve_snapshot(const http_request_t *request, http_response_t *response, __unused void *user) {
    const int viewer = camera_source_attach(Viewer::Snapshot, request->peer_address);
    if (viewer < 0) {
        http_response_set_status(response, 503);
        http_respond_string(response, "");
        return;
    }

    const uint8_t *frame;
    uint32_t       seq  = 0;
    const int      size = camera_source_acquire(viewer, &frame, &seq, FIRST_FRAME_MS);
    if (size < 0) {
        http_response_set_status(response, size == -ETIMEDOUT ? 503 : 500);
        http_respond_string(response, "");
    } else {
        http_response_set_content_type(response, "image/jpeg");
        http_respond_binary(response, frame, static_cast<uint32_t>(size));
        camera_source_release(viewer);
    }
    camera_source_detach(viewer);
}

static void serve_stream(const http_request_t *request, http_response_t *response, __unused void *user) {
    const int viewer = camera_source_attach(Viewer::Web, request->peer_address);
    if (viewer < 0) {
        http_response_set_status(response, 503);
        http_respond_string(response, "");
        return;
    }

    http_response_set_content_type(response, "multipart/x-mixed-replace; boundary=" BOUNDARY);
    http_response_omit_content_length(response);
    stream_frames(response, viewer);
    camera_source_detach(viewer);
}
#endif // CAMERA_I2C

// The config as JSON, with room for every field written at its longest.
#define CONFIG_JSON_MAX 1280

static void respond_error(http_response_t *response, int status, const char *message) {
    http_response_set_status(response, status);
    http_response_set_content_type(response, "text/plain");
    http_respond_string(response, message);
}

static void respond_config(http_response_t *response, char *buf) {
    Config snapshot;
    taskENTER_CRITICAL();
    snapshot = g_config;
    taskEXIT_CRITICAL();

    const size_t length = config_to_json(snapshot, buf, CONFIG_JSON_MAX);
    if (length == 0) {
        respond_error(response, 500, "config does not fit");
        return;
    }

    http_response_set_content_type(response, "application/json");
    http_respond_binary(response, buf, static_cast<uint32_t>(length));
}

static void serve_settings_get(__unused const http_request_t *request, http_response_t *response, __unused void *user) {
    char *buf = static_cast<char *>(pvPortMalloc(CONFIG_JSON_MAX));
    if (!buf) {
        respond_error(response, 500, "out of memory");
        return;
    }

    respond_config(response, buf);
    vPortFree(buf);
}

// Replaces g_config with the body, stores it, and tells the main task.
static void serve_settings_put(const http_request_t *request, http_response_t *response, __unused void *user) {
    if (ota_active() || power_off_active()) {
        respond_error(response, 503, "a firmware update or a power off is running");
        return;
    }

    const uint32_t length = request->content_length;
    if (length == 0) {
        respond_error(response, 400, "empty body");
        return;
    }
    if (length >= CONFIG_JSON_MAX) {
        respond_error(response, 413, "body too large");
        return;
    }

    char *buf = static_cast<char *>(pvPortMalloc(CONFIG_JSON_MAX));
    if (!buf) {
        respond_error(response, 500, "out of memory");
        return;
    }

    Config next;
    taskENTER_CRITICAL();
    next = g_config;
    taskEXIT_CRITICAL();

    if (http_request_read_body(request, buf, length) != static_cast<int>(length) ||
        !config_from_json(buf, length, next)) {
        respond_error(response, 400, "invalid config");
        vPortFree(buf);
        return;
    }

    taskENTER_CRITICAL();
    g_config = next;
    taskEXIT_CRITICAL();

    main_task_config_changed();

    const int error = config_save();
    if (error) {
        printf("[http] config not stored: %d\r\n", error);
        respond_error(response, 500, "config applied but not stored");
    } else {
        respond_config(response, buf);
    }
    vPortFree(buf);
}

struct IpText {
    char text[16];
};

// An address in host byte order as dotted decimal.
static IpText format_ip(const uint32_t address) {
    IpText out;
    snprintf(out.text, sizeof(out.text), "%u.%u.%u.%u", static_cast<unsigned>(address >> 24),
             static_cast<unsigned>((address >> 16) & 0xff), static_cast<unsigned>((address >> 8) & 0xff),
             static_cast<unsigned>(address & 0xff));
    return out;
}

// The station address as a JSON object, or "null" while it has none.
#define NETWORK_JSON_MAX 96

static void format_network(char *out, const size_t size) {
    uint32_t ip, mask, gw;
    if (wifi_sta_get_address(&ip, &mask, &gw)) {
        snprintf(out, size, "{\"ip\": \"%s\", \"mask\": \"%s\", \"gw\": \"%s\"}", format_ip(ip).text,
                 format_ip(mask).text, format_ip(gw).text);
    } else {
        snprintf(out, size, "null");
    }
}

// A signed number, or null when `known` is false.
struct NumberText {
    char text[12];
};

static NumberText number_or_null(const bool known, const long value) {
    NumberText out;
    if (known) {
        snprintf(out.text, sizeof(out.text), "%ld", value);
    } else {
        snprintf(out.text, sizeof(out.text), "null");
    }
    return out;
}

static void serve_system_info(__unused const http_request_t *request, http_response_t *response, __unused void *user) {
    char network[NETWORK_JSON_MAX];
    format_network(network, sizeof(network));

    int8_t     rssi        = 0;
    uint8_t    sta_channel = 0;
    const bool joined      = wifi_sta_get_signal(&rssi, &sta_channel);
    const bool ap_up       = wifi_ap_is_up();
    const int  battery_mv  = battery_read_mv();

    char buf[352];
    snprintf(buf, sizeof(buf),
             "{\"version\": \"%s\", \"board\": \"%s\", \"uptime_s\": %lu, \"free_heap\": %lu, \"network\": %s, "
             "\"rssi\": %s, \"sta_channel\": %s, \"ap_channel\": %s, \"battery_mv\": %s}",
             get_version(), get_board_name(), static_cast<unsigned long>(rtc_get_uptime()),
             static_cast<unsigned long>(xPortGetFreeHeapSize()), network, number_or_null(joined, rssi).text,
             number_or_null(joined, sta_channel).text, number_or_null(ap_up, g_config.ap_channel).text,
             number_or_null(battery_mv >= 0, battery_mv).text);

    http_response_set_content_type(response, "application/json");
    http_respond_string(response, buf);
}

#ifdef CAMERA_I2C
// clang-format off
static const char *viewer_name(const Viewer viewer) {
    switch (viewer) {
        case Viewer::None: return nullptr;
        case Viewer::Web: return "web";
        case Viewer::Rtsp: return "rtsp";
        case Viewer::Snapshot: return "snapshot";
    }
    return nullptr;
}
// clang-format on

// A string in quotes, or null.
struct QuotedText {
    char text[40];
};

static QuotedText quoted_or_null(const char *value) {
    QuotedText out;
    if (value) {
        snprintf(out.text, sizeof(out.text), "\"%s\"", value);
    } else {
        snprintf(out.text, sizeof(out.text), "null");
    }
    return out;
}

#ifdef FLASHLIGHT_PIN
#define IR_STATE (ir_led_is_on() ? "true" : "false")

// POST /ir?on=1 or /ir?on=0
static void serve_ir(const http_request_t *request, http_response_t *response, __unused void *user) {
    const bool on = strcmp(request->query, "on=1") == 0;
    if (!on && strcmp(request->query, "on=0") != 0) {
        respond_error(response, 400, "on=0 or on=1 expected");
        return;
    }
    ir_led_set(on);

    http_response_set_content_type(response, "application/json");
    http_respond_string(response, on ? "{\"ir\": true}" : "{\"ir\": false}");
}
#else
#define IR_STATE "null"
#endif // FLASHLIGHT_PIN

// Who holds the camera and how the stream goes. The counts are since the camera was opened.
static void serve_stats(__unused const http_request_t *request, http_response_t *response, __unused void *user) {
    ViewerInfo   viewers[CAMERA_VIEWERS_MAX];
    const size_t count = camera_source_viewers(viewers, CAMERA_VIEWERS_MAX);

    camera_info_t  info;
    const bool     running = camera_get_info(&info) == 0;
    camera_stats_t stats;
    camera_get_stats(&stats);

    char   buf[640];
    size_t used = static_cast<size_t>(
        snprintf(buf, sizeof(buf),
                 "{\"sensor\": %s, \"running\": %s, \"ir\": %s, \"camera_frames\": %lu, \"camera_lost\": %lu, "
                 "\"frame_bytes\": %lu, \"viewers\": [",
                 quoted_or_null(camera_source_sensor()).text, running ? "true" : "false", IR_STATE,
                 static_cast<unsigned long>(stats.frames), static_cast<unsigned long>(stats.frames_lost),
                 static_cast<unsigned long>(stats.last_frame_bytes)));

    const TickType_t now = xTaskGetTickCount();
    for (size_t i = 0; i < count && used < sizeof(buf); i++) {
        const ViewerInfo &v = viewers[i];
        used += static_cast<size_t>(snprintf(
            buf + used, sizeof(buf) - used,
            "%s{\"viewer\": %s, \"peer\": %s, \"elapsed_ms\": %lu, \"frames\": %lu}", i ? ", " : "",
            quoted_or_null(viewer_name(v.viewer)).text, quoted_or_null(v.peer ? format_ip(v.peer).text : nullptr).text,
            static_cast<unsigned long>(pdTICKS_TO_MS(static_cast<uint32_t>(now - v.started))),
            static_cast<unsigned long>(v.frames)));
    }
    if (used < sizeof(buf)) snprintf(buf + used, sizeof(buf) - used, "]}");

    http_response_set_content_type(response, "application/json");
    http_respond_string(response, buf);
}
#endif // CAMERA_I2C

static void set_config(const Config &config) {
    taskENTER_CRITICAL();
    g_config = config;
    taskEXIT_CRITICAL();
}

// How long a new network gets to hand out an address.
#define SETUP_CONNECT_SECONDS 30

// Joins the network named in the body ({"sta_ssid", "sta_password"}) while the access point stays up.
// On success it stores the station config, answers with the new address, and only then takes the
// access point down. On failure the old config comes back and nothing is stored.
static void serve_setup(const http_request_t *request, http_response_t *response, __unused void *user) {
    if (ota_active() || power_off_active()) {
        respond_error(response, 503, "a firmware update or a power off is running");
        return;
    }

    const uint32_t length = request->content_length;
    if (length == 0) {
        respond_error(response, 400, "empty body");
        return;
    }
    if (length >= CONFIG_JSON_MAX) {
        respond_error(response, 413, "body too large");
        return;
    }

    char *buf = static_cast<char *>(pvPortMalloc(CONFIG_JSON_MAX));
    if (!buf) {
        respond_error(response, 500, "out of memory");
        return;
    }

    Config backup;
    taskENTER_CRITICAL();
    backup = g_config;
    taskEXIT_CRITICAL();

    Config     trial = backup;
    const bool ok    = http_request_read_body(request, buf, length) == static_cast<int>(length) &&
                    config_from_json(buf, length, trial) && trial.sta_ssid[0] != '\0';
    vPortFree(buf);
    if (!ok) {
        respond_error(response, 400, "invalid ssid or password");
        return;
    }
    trial.sta_enabled = true;

    if (backup.sta_enabled) {
        // A station that is already up on another network has to be taken down first.
        Config off      = backup;
        off.sta_enabled = false;
        set_config(off);
        main_task_config_changed();
        vTaskDelay(pdMS_TO_TICKS(1000));
        wifi_sta_stop();
    }

    set_config(trial);
    main_task_config_changed();

    for (int i = 0; i < SETUP_CONNECT_SECONDS; i++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        if (!wifi_sta_get_address(nullptr, nullptr, nullptr)) continue;

        trial.ap_enabled = false;
        set_config(trial);
        const int error = config_save();
        if (error) {
            printf("[http] setup not stored: %d\r\n", error);
            trial.ap_enabled = true;
            set_config(trial);
            respond_error(response, 500, "connected but not stored");
            return;
        }

        char network[NETWORK_JSON_MAX];
        format_network(network, sizeof(network));
        char body[NETWORK_JSON_MAX + 40];
        snprintf(body, sizeof(body), "{\"success\": true, \"network\": %s}", network);

        http_response_set_content_type(response, "application/json");
        http_respond_string(response, body);

        // Gives the answer time to reach the client before the access point goes down.
        vTaskDelay(pdMS_TO_TICKS(2000));
        main_task_config_changed();
        return;
    }

    wifi_sta_stop();
    vTaskDelay(pdMS_TO_TICKS(1000));
    set_config(backup);
    main_task_config_changed();
    vTaskDelay(pdMS_TO_TICKS(1000));

    respond_error(response, 504, "could not connect");
}

// The scan JSON with room for 24 networks at their longest.
#define SCAN_JSON_MAX 4096

// Sweeps every channel and answers with the networks found. Blocks this worker for the whole sweep.
static void serve_scan(__unused const http_request_t *request, http_response_t *response, __unused void *user) {
    char *buf = static_cast<char *>(pvPortMalloc(SCAN_JSON_MAX));
    if (!buf) {
        respond_error(response, 500, "out of memory");
        return;
    }

    Shared<Promise<ScanResult>> promise = wifi_scan(nullptr);
    if (promise.empty()) {
        respond_error(response, 503, "scan not started");
        vPortFree(buf);
        return;
    }

    Owned<ScanResult> result = promise->await();
    if (result.empty()) {
        respond_error(response, 500, "scan produced no result");
        vPortFree(buf);
        return;
    }

    const size_t length = scan_to_json(*result, buf, SCAN_JSON_MAX);
    if (length == 0) {
        respond_error(response, 500, "scan does not fit");
    } else {
        http_response_set_content_type(response, "application/json");
        http_respond_binary(response, buf, static_cast<uint32_t>(length));
    }
    vPortFree(buf);
}

static void serve_system_reboot(__unused const http_request_t *request, http_response_t *response,
                                __unused void *user) {
    http_response_set_status(response, 200);
    http_response_set_content_type(response, "application/json");
    http_respond_string(response, "{\"success\": true}");

    printf("\r\nreboot system\r\n");
    vTaskDelay(pdMS_TO_TICKS(200));

    taskENTER_CRITICAL();
    wdt_reboot(1000);
    taskEXIT_CRITICAL();
}

#ifdef KEY_PWR_PIN
static void serve_system_poweroff(__unused const http_request_t *request, http_response_t *response,
                                  __unused void *user) {
    if (ota_active()) {
        respond_error(response, 503, "a firmware update is running");
        return;
    }

    http_response_set_status(response, 200);
    http_response_set_content_type(response, "application/json");
    http_respond_string(response, "{\"success\": true}");
    vTaskDelay(pdMS_TO_TICKS(500));

    power_off();
}
#endif // KEY_PWR_PIN

static void serve_system_reset(__unused const http_request_t *request, http_response_t *response, __unused void *user) {
    const auto success = config_reset() == 0;
    vTaskDelay(pdMS_TO_TICKS(1000));

    http_response_set_status(response, 200);
    http_response_set_content_type(response, "application/json");
    http_respond_string(response, success ? "{\"success\": true}" : "{\"success\": false}");

    vTaskDelay(pdMS_TO_TICKS(200));

    main_task_config_changed();
}

void camera_web_start() {
    static constexpr http_route_t routes[] = {
        {"GET", "/favicon.ico", http_default_404, nullptr},
        // pages
        {"GET", "/", serve_app, nullptr},
        {"GET", "/camera", serve_app, nullptr},
        {"GET", "/system", serve_app, nullptr},
        {"GET", "/join", serve_app, nullptr},
        // api
        {"GET", "/settings.json", serve_settings_get, nullptr},
        // A PUT where a request can switch on the microphone or the IR light, or cut the camera off: a browser lets any
        // web page send a POST here, but not a PUT.
        {"PUT", "/settings", serve_settings_put, nullptr},
        {"GET", "/system.json", serve_system_info, nullptr},
        {"GET", "/scan.json", serve_scan, nullptr},
        {"PUT", "/setup", serve_setup, nullptr},
        {"POST", "/reboot", serve_system_reboot, nullptr},
        {"POST", "/reset", serve_system_reset, nullptr},
#ifdef KEY_PWR_PIN
        {"PUT", "/poweroff", serve_system_poweroff, nullptr},
#endif
        {"PUT", "/ota", ota_service, nullptr},
#ifdef CAMERA_I2C
        // camera stream
        {"GET", "/stream", serve_stream, nullptr},
        {"GET", "/stats.json", serve_stats, nullptr},
        {"GET", "/snapshot.jpg", serve_snapshot, nullptr},
#ifdef FLASHLIGHT_PIN
        {"PUT", "/ir", serve_ir, nullptr},
#endif
        // onvif
        {"POST", "/onvif/device_service", onvif_service, nullptr},
        {"POST", "/onvif/media_service", onvif_service, nullptr},
#endif
        {nullptr, nullptr, nullptr, nullptr},
    };

    constexpr http_server_config_t config = {
        .port        = HTTP_PORT,
        .workers     = HTTP_WORKERS,
        .stack_words = (configMINIMAL_STACK_SIZE * 6),
        .handler     = http_default_handler,
        .user        = const_cast<http_route_t *>(routes),
    };

    if (http_server_start(&config)) {
        printf("[http] listening on *:%u\r\n", HTTP_PORT);
    } else {
        printf("[http] could not start\r\n");
    }
}
