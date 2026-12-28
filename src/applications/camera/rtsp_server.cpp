#include "app/rtsp_server.h"

#include "board.h"

// A board without a camera has nothing to serve.
#ifdef CAMERA_I2C

// No <errno.h>: lwIP brings its own errno numbers, which clash with newlib's. Nothing here needs either.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <FreeRTOS.h>
#include <task.h>

#include "lwip/sockets.h"

#include "device/camera.h"

#include "app/camera_source.h"
#include "app/rtp_jpeg.h"
#include "app/rtp_udp.h"

#define count_of(x) (sizeof(x) / sizeof(x[0]))

constexpr uint16_t RTSP_PORT       = 554;
constexpr int      RECV_TIMEOUT_MS = 1000;
constexpr int      SEND_TIMEOUT_S  = 5;
constexpr int      IDLE_TIMEOUT_S  = 60;
// Without frames nothing is sent, so a client that vanished would go unnoticed and hold the camera.
constexpr uint32_t FRAME_WAIT_MS = 3000;
// The first frame waits for the camera to start, about 2 s.
constexpr uint32_t FIRST_FRAME_MS = 5000;
constexpr size_t   RX_SIZE       = 768;
constexpr size_t   TX_SIZE       = 768;

// RTP timestamps run at 90 kHz.
static_assert(90000 % configTICK_RATE_HZ == 0, "the tick must divide 90 kHz");
constexpr uint32_t RTP_PER_TICK = 90000 / configTICK_RATE_HZ;

namespace {

struct Session {
    int      fd;
    char     local_text[16];
    uint32_t peer; // the client's address, in network order; RTP over UDP goes only there

    char   rx[RX_SIZE + 1]; // one more for the NUL that ends a request head
    size_t rx_len;
    size_t skip; // bytes of an interleaved packet still to throw away

    bool    setup;
    bool    playing;
    bool    paused;
    int     viewer;  // of camera_source, while playing
    bool    udp;     // RTP goes over `link`, not over the RTSP connection
    uint8_t channel; // the RTP channel of the '$' framing
    RtpUdp  link;
    char    id[12];

    TickType_t last_rx;

    RtpJpegSender sender;
};

Session g_session;
char    g_tx[TX_SIZE];

bool send_all(const int fd, const void *data, const size_t length) {
    return lwip_send(fd, data, length, 0) == static_cast<ssize_t>(length);
}

// Finds `needle` in `hay`, ignoring case.
const char *find_nocase(const char *hay, const char *needle) {
    const size_t length = strlen(needle);
    for (; *hay; hay++) {
        if (strncasecmp(hay, needle, length) == 0) return hay;
    }
    return nullptr;
}

// Copies the value of a header of the request head. Returns false when the head has no such header.
bool header(const char *head, const char *name, char *out, const size_t size) {
    const size_t name_length = strlen(name);

    // Skips the request line.
    const char *line = strstr(head, "\r\n");
    while (line) {
        line += 2;
        if (strncasecmp(line, name, name_length) == 0 && line[name_length] == ':') {
            const char *value = line + name_length + 1;
            while (*value == ' ') value++;

            size_t n = 0;
            while (value[n] && value[n] != '\r' && value[n] != '\n' && n + 1 < size) {
                out[n] = value[n];
                n++;
            }
            out[n] = '\0';
            return true;
        }
        line = strstr(line, "\r\n");
    }
    return false;
}

// Sends a response. `headers` is zero or more complete header lines.
bool respond(Session &s, const int cseq, const int code, const char *reason, const char *headers = "",
             const char *body = nullptr) {
    int n = snprintf(g_tx, sizeof(g_tx), "RTSP/1.0 %d %s\r\nCSeq: %d\r\nServer: bk7252-cam\r\n%s", code, reason, cseq,
                     headers);
    if (n < 0 || static_cast<size_t>(n) >= sizeof(g_tx)) return false;

    int m;
    if (body) {
        m = snprintf(g_tx + n, sizeof(g_tx) - n, "Content-Length: %u\r\n\r\n%s", static_cast<unsigned>(strlen(body)),
                     body);
    } else {
        m = snprintf(g_tx + n, sizeof(g_tx) - n, "\r\n");
    }
    if (m < 0 || static_cast<size_t>(n + m) >= sizeof(g_tx)) return false;

    return send_all(s.fd, g_tx, static_cast<size_t>(n + m));
}

bool send_packet(void *context, uint8_t *packet, const size_t length) {
    auto *s = static_cast<Session *>(context);
    if (s->udp) return rtp_udp_send(s->link, packet, length);

    // The framing of RTP over TCP: '$', the channel and the length.
    uint8_t *frame = packet - RTP_PREFIX;
    frame[0]       = '$';
    frame[1]       = s->channel;
    frame[2]       = static_cast<uint8_t>(length >> 8);
    frame[3]       = static_cast<uint8_t>(length);
    return send_all(s->fd, frame, length + RTP_PREFIX);
}

bool describe(Session &s, const int cseq, const char *head) {
    // The URL of the request is the base the client resolves "track1" against.
    char        url[96] = "";
    const char *begin   = strchr(head, ' ');
    const char *end     = begin ? strchr(begin + 1, ' ') : nullptr;
    if (end && static_cast<size_t>(end - begin) < sizeof(url) - 1) {
        const size_t length = static_cast<size_t>(end - begin - 1);
        memcpy(url, begin + 1, length);
        url[length] = '\0';
        if (length > 0 && url[length - 1] != '/') strcat(url, "/");
    }

    char sdp[200];
    snprintf(sdp, sizeof(sdp),
             "v=0\r\n"
             "o=- 0 0 IN IP4 %s\r\n"
             "s=BK7252 camera\r\n"
             "c=IN IP4 0.0.0.0\r\n"
             "t=0 0\r\n"
             "a=control:*\r\n"
             "m=video 0 RTP/AVP 26\r\n"
             "a=control:track1\r\n",
             s.local_text);

    char headers[160];
    snprintf(headers, sizeof(headers), "Content-Base: %s\r\nContent-Type: application/sdp\r\n", url);
    return respond(s, cseq, 200, "OK", headers, sdp);
}

// One transport of the list a client offers.
struct Offer {
    bool     tcp;
    unsigned first;  // the RTP channel or port
    unsigned second; // the RTCP one
};

// Reads "<name>=<a>[-<b>]"; without <b> it is a + 1.
bool pair_param(const char *spec, const char *name, unsigned &a, unsigned &b) {
    const char *value = find_nocase(spec, name);
    if (!value) return false;

    char *end;
    a = static_cast<unsigned>(strtoul(value + strlen(name), &end, 10));
    b = *end == '-' ? static_cast<unsigned>(strtoul(end + 1, nullptr, 10)) : a + 1;
    return true;
}

// Takes the first transport of the client's list that is served: unicast RTP/AVP over TCP, with interleaved
// channels, or over UDP, to the client's ports.
bool pick_transport(const char *list, Offer &offer) {
    while (*list) {
        const char *end = strchr(list, ',');
        if (!end) end = list + strlen(list);

        char         spec[96];
        const size_t length = static_cast<size_t>(end - list) < sizeof(spec) - 1 ? end - list : sizeof(spec) - 1;
        memcpy(spec, list, length);
        spec[length] = '\0';

        const char *profile = spec;
        while (*profile == ' ') profile++;

        if (!find_nocase(spec, "multicast")) {
            if (strncasecmp(profile, "RTP/AVP/TCP", 11) == 0) {
                // Without interleaved= the server picks 0-1.
                offer = {.tcp = true, .first = 0, .second = 1};
                pair_param(spec, "interleaved=", offer.first, offer.second);
                if (offer.first <= 255 && offer.second <= 255) return true;
            } else if (strncasecmp(profile, "RTP/AVP/UDP", 11) == 0 || strncasecmp(profile, "RTP/AVP;", 8) == 0) {
                offer = {.tcp = false, .first = 0, .second = 0};
                if (pair_param(spec, "client_port=", offer.first, offer.second) && offer.first > 0 &&
                    offer.first <= 0xFFFF && offer.second > 0 && offer.second <= 0xFFFF) {
                    return true;
                }
            }
        }

        list = *end ? end + 1 : end;
    }
    return false;
}

bool setup(Session &s, const int cseq, const char *head) {
    if (s.playing) return respond(s, cseq, 455, "Method Not Valid in This State");

    char  transport[192];
    Offer offer;
    if (!header(head, "Transport", transport, sizeof(transport)) || !pick_transport(transport, offer)) {
        return respond(s, cseq, 461, "Unsupported Transport");
    }

    if (s.udp) {
        rtp_udp_close(s.link);
        s.udp = false;
    }

    char line[96];
    if (offer.tcp) {
        s.channel = static_cast<uint8_t>(offer.first);
        snprintf(line, sizeof(line), "RTP/AVP/TCP;unicast;interleaved=%u-%u", offer.first, offer.second);
    } else {
        if (!rtp_udp_open(s.link, s.peer, static_cast<uint16_t>(offer.first), static_cast<uint16_t>(offer.second))) {
            return respond(s, cseq, 500, "Internal Server Error");
        }
        s.udp = true;
        snprintf(line, sizeof(line), "RTP/AVP;unicast;client_port=%u-%u;server_port=%u-%u", offer.first,
                 offer.second, RTP_UDP_SERVER_PORT, RTP_UDP_SERVER_PORT + 1);
    }

    s.setup = true;
    if (s.id[0] == '\0') snprintf(s.id, sizeof(s.id), "%08lX", static_cast<unsigned long>(xTaskGetTickCount()));

    char headers[160];
    snprintf(headers, sizeof(headers), "Transport: %s\r\nSession: %s;timeout=%d\r\n", line, s.id, IDLE_TIMEOUT_S);
    return respond(s, cseq, 200, "OK", headers);
}

bool play(Session &s, const int cseq, const char *session_header) {
    if (!s.setup) return respond(s, cseq, 455, "Method Not Valid in This State");
    if (s.playing) {
        s.paused = false;
        return respond(s, cseq, 200, "OK", session_header);
    }

    s.viewer = camera_source_attach(Viewer::Rtsp, lwip_ntohl(s.peer));
    if (s.viewer < 0) return respond(s, cseq, 503, "Service Unavailable");

    char headers[96];
    snprintf(headers, sizeof(headers), "%sRange: npt=0.000-\r\n", session_header);
    s.playing = true; // the viewer is detached with the session, whatever happens to the response
    return respond(s, cseq, 200, "OK", headers);
}

// Answers one request. Returns false when the session is over.
bool handle_request(Session &s, const char *head) {
    // A response from the client is never answered: two peers answering each other's errors never stop.
    if (strncmp(head, "RTSP/", 5) == 0) return true;

    char        method[16];
    const char *space = strchr(head, ' ');
    if (!space || static_cast<size_t>(space - head) >= sizeof(method)) {
        respond(s, 0, 400, "Bad Request");
        return false;
    }
    memcpy(method, head, space - head);
    method[space - head] = '\0';

    char value[16];
    int  cseq = 0;
    if (header(head, "CSeq", value, sizeof(value))) cseq = atoi(value);

    char session_header[40] = "";
    if (s.setup) snprintf(session_header, sizeof(session_header), "Session: %s;timeout=%d\r\n", s.id, IDLE_TIMEOUT_S);

    if (strcasecmp(method, "OPTIONS") == 0) {
        return respond(s, cseq, 200, "OK",
                       "Public: OPTIONS, DESCRIBE, SETUP, PLAY, PAUSE, TEARDOWN, GET_PARAMETER, SET_PARAMETER\r\n");
    }
    // The camera keeps running while paused, so PLAY resumes at once.
    if (strcasecmp(method, "PAUSE") == 0) {
        if (!s.playing) return respond(s, cseq, 455, "Method Not Valid in This State");
        s.paused = true;
        return respond(s, cseq, 200, "OK", session_header);
    }
    if (strcasecmp(method, "DESCRIBE") == 0) return describe(s, cseq, head);
    if (strcasecmp(method, "SETUP") == 0) return setup(s, cseq, head);
    if (strcasecmp(method, "PLAY") == 0) return play(s, cseq, session_header);
    if (strcasecmp(method, "TEARDOWN") == 0) {
        respond(s, cseq, 200, "OK", session_header);
        return false;
    }
    // Both are what clients send to keep a session alive.
    if (strcasecmp(method, "GET_PARAMETER") == 0 || strcasecmp(method, "SET_PARAMETER") == 0) {
        return respond(s, cseq, 200, "OK", session_header);
    }
    return respond(s, cseq, 501, "Not Implemented");
}

void drop(Session &s, const size_t count) {
    memmove(s.rx, s.rx + count, s.rx_len - count);
    s.rx_len -= count;
}

// Goes through what has been received: requests are answered, interleaved packets (the client's RTCP
// reports) are thrown away. Returns false when the session is over.
bool process(Session &s) {
    for (;;) {
        if (s.skip > 0) {
            const size_t count = s.skip < s.rx_len ? s.skip : s.rx_len;
            drop(s, count);
            s.skip -= count;
            if (s.skip > 0) return true;
            continue;
        }

        if (s.rx_len == 0) return true;

        if (s.rx[0] == '\r' || s.rx[0] == '\n') {
            drop(s, 1);
            continue;
        }

        if (s.rx[0] == '$') {
            if (s.rx_len < 4) return true;
            s.skip = 4 + ((static_cast<uint8_t>(s.rx[2]) << 8) | static_cast<uint8_t>(s.rx[3]));
            continue;
        }

        s.rx[s.rx_len]  = '\0';
        const char *end = strstr(s.rx, "\r\n\r\n");
        if (!end) return s.rx_len < RX_SIZE; // a head that does not fit is not one we serve

        const size_t head_length = static_cast<size_t>(end - s.rx) + 4;

        // The head ends here for header(), whatever follows it.
        const char next   = s.rx[head_length];
        s.rx[head_length] = '\0';

        char   value[16];
        size_t body_length = 0;
        if (header(s.rx, "Content-Length", value, sizeof(value))) body_length = strtoul(value, nullptr, 10);
        if (head_length + body_length > RX_SIZE) return false;

        if (s.rx_len < head_length + body_length) {
            s.rx[head_length] = next;
            return true;
        }

        const bool keep   = handle_request(s, s.rx);
        s.rx[head_length] = next;
        drop(s, head_length + body_length);
        if (!keep) return false;
    }
}

// Reads what the client sent and processes it; waits up to RECV_TIMEOUT_MS unless `wait` is false. Returns
// false when the session is over: the client left, sent nonsense, was silent too long or asked to tear down.
bool pump_input(Session &s, const bool wait) {
    fd_set readable;
    FD_ZERO(&readable);
    FD_SET(s.fd, &readable);
    struct timeval timeout = {.tv_sec = 0, .tv_usec = wait ? RECV_TIMEOUT_MS * 1000 : 0};

    const int ready = lwip_select(s.fd + 1, &readable, nullptr, nullptr, &timeout);
    if (ready < 0) return false;

    if (ready > 0) {
        if (s.rx_len >= RX_SIZE) return false;

        const int n = lwip_recv(s.fd, s.rx + s.rx_len, RX_SIZE - s.rx_len, 0);
        if (n <= 0) return false;

        s.rx_len += static_cast<size_t>(n);
        s.last_rx = xTaskGetTickCount();
        if (!process(s)) return false;
    }

    // Over UDP the client's RTCP reports show it is there too.
    const TickType_t now   = xTaskGetTickCount();
    TickType_t       quiet = now - s.last_rx;
    if (s.udp) {
        const TickType_t rtcp_quiet = now - rtp_udp_last_heard(s.link);
        if (rtcp_quiet < quiet) quiet = rtcp_quiet;
    }
    return quiet < pdMS_TO_TICKS(IDLE_TIMEOUT_S * 1000);
}

void stream_frames(Session &s) {
    uint32_t         sent    = 0;
    uint32_t         skipped = 0;
    uint32_t         seq     = 0;
    const TickType_t started = xTaskGetTickCount();

    // While paused only the client is listened to, with a wait instead of a frame to pace the loop.
    while (pump_input(s, s.paused)) {
        if (s.paused) {
            // A paused session waits for no frame, so it would keep a firmware update from starting.
            if (camera_source_suspended()) break;
            continue;
        }

        const uint8_t *frame;
        const int      size = camera_source_acquire(s.viewer, &frame, &seq, seq == 0 ? FIRST_FRAME_MS : FRAME_WAIT_MS);
        if (size < 0) {
            printf("[rtsp] no frame: %s\r\n", camera_strerror(size));
            break;
        }

        const uint32_t timestamp = static_cast<uint32_t>(xTaskGetTickCount()) * RTP_PER_TICK;
        const RtpSend  result    = rtp_jpeg_send_frame(s.sender, frame, static_cast<size_t>(size), timestamp);
        camera_source_release(s.viewer);
        if (result == RtpSend::Failed) break;
        if (result == RtpSend::Unsupported) {
            if (skipped++ == 0) printf("[rtsp] a frame is not in a form RTP/JPEG carries, skipped\r\n");
        } else {
            sent++;
        }
    }

    camera_stats_t stats;
    camera_get_stats(&stats);

    const uint32_t elapsed_ms = pdTICKS_TO_MS(static_cast<uint32_t>(xTaskGetTickCount() - started));
    printf("[rtsp] stream closed after %lu.%03lu s, %lu frames sent, %lu skipped, %lu of %lu camera frames lost\r\n",
           elapsed_ms / 1000, elapsed_ms % 1000, static_cast<unsigned long>(sent),
           static_cast<unsigned long>(skipped), static_cast<unsigned long>(stats.frames_lost),
           static_cast<unsigned long>(stats.frames));
}

void run_session(const int fd) {
    Session &s = g_session;
    memset(&s, 0, sizeof(s));
    s.fd = fd;

    const struct timeval send_timeout = {.tv_sec = SEND_TIMEOUT_S, .tv_usec = 0};
    const int            on           = 1;
    lwip_setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &send_timeout, sizeof(send_timeout));
    lwip_setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));

    struct sockaddr_in local;
    socklen_t          local_length = sizeof(local);
    if (lwip_getsockname(fd, reinterpret_cast<struct sockaddr *>(&local), &local_length) == 0) {
        inet_ntoa_r(local.sin_addr, s.local_text, sizeof(s.local_text));
    }

    struct sockaddr_in peer;
    socklen_t          peer_length = sizeof(peer);
    if (lwip_getpeername(fd, reinterpret_cast<struct sockaddr *>(&peer), &peer_length) == 0) {
        s.peer = peer.sin_addr.s_addr;
    }

    s.last_rx         = xTaskGetTickCount();
    s.sender.send     = send_packet;
    s.sender.context  = &s;
    s.sender.ssrc     = 0x424B3732; // "BK72"
    s.sender.sequence = static_cast<uint16_t>(xTaskGetTickCount());

    printf("[rtsp] client connected\r\n");

    while (!s.playing && pump_input(s, true)) {
    }
    if (s.playing) {
        stream_frames(s);
        camera_source_detach(s.viewer);
    }
    if (s.udp) rtp_udp_close(s.link);

    lwip_close(fd);
    printf("[rtsp] client left\r\n");
}

int open_listener() {
    const int fd = lwip_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) return -1;

    const int          reuse = 1;
    struct sockaddr_in any   = {
          .sin_len    = sizeof(any),
          .sin_family = AF_INET,
          .sin_port   = lwip_htons(RTSP_PORT),
          .sin_addr   = {.s_addr = PP_HTONL(INADDR_ANY)},
          .sin_zero   = {0},
    };

    if (lwip_setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) < 0 ||
        lwip_bind(fd, reinterpret_cast<struct sockaddr *>(&any), sizeof(any)) < 0 || lwip_listen(fd, 1) < 0) {
        lwip_close(fd);
        return -1;
    }
    return fd;
}

__dead2 void rtsp_task(__unused void *params) {
    int listener;
    while ((listener = open_listener()) < 0) vTaskDelay(pdMS_TO_TICKS(1000));
    printf("[rtsp] listening on *:%u\r\n", RTSP_PORT);

    for (;;) {
        const int fd = lwip_accept(listener, nullptr, nullptr);
        if (fd < 0) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        run_session(fd);
    }
}

StaticTask_t g_task_tcb;
StackType_t  g_task_stack[configMINIMAL_STACK_SIZE * 6];

} // namespace

void rtsp_server_start() {
    // clang-format off
    xTaskCreateStatic(
        rtsp_task,
        "rtsp",
        count_of(g_task_stack),
        nullptr,
        configMAX_PRIORITIES - 3,
        g_task_stack,
        &g_task_tcb
    );
    // clang-format on
}

#else

void rtsp_server_start() {}

#endif // CAMERA_I2C
