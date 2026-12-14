#include "app/onvif.h"

#include "board.h"

// A board without a camera has nothing to offer.
#ifdef CAMERA_I2C

// No <errno.h>: lwIP brings its own errno numbers, which clash with newlib's.
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <FreeRTOS.h>
#include <task.h>

#include "lwip/sockets.h"

#include "device/soft_rtc.h"
#include "wifi/ap.h"
#include "wifi/sta.h"

#include "app/config.h"
#include "app/version.h"

#define count_of(x) (sizeof(x) / sizeof(x[0]))

// What the profile says about the stream: the sensors give VGA.
constexpr int VIDEO_WIDTH  = 640;
constexpr int VIDEO_HEIGHT = 480;
constexpr int VIDEO_FPS    = 15;

// The access point's own address, as set in port_wifi's ap.cpp.
constexpr uint32_t AP_ADDRESS = 0xC0A80401u; // 192.168.4.1

constexpr size_t REQUEST_MAX  = 2048;
constexpr size_t RESPONSE_MAX = 3072;

namespace {

struct IpText {
    char text[16];
};

IpText ip_text(const uint32_t address) {
    IpText ip;
    snprintf(ip.text, sizeof(ip.text), "%u.%u.%u.%u", static_cast<unsigned>(address >> 24),
             static_cast<unsigned>((address >> 16) & 0xFF), static_cast<unsigned>((address >> 8) & 0xFF),
             static_cast<unsigned>(address & 0xFF));
    return ip;
}

// The address the camera has on the network `peer` is on.
uint32_t address_for(const uint32_t peer) {
    uint32_t station, mask;
    if (wifi_sta_get_address(&station, &mask, nullptr) && ((peer ^ station) & mask) == 0) return station;
    return AP_ADDRESS;
}

// True when `text` has `name` as an element name: <ns:Name ...> or <Name ...>.
bool has_element(const char *text, const char *name) {
    const size_t length = strlen(name);
    for (const char *p = strstr(text, name); p; p = strstr(p + length, name)) {
        if (p == text || (p[-1] != ':' && p[-1] != '<')) continue;
        const char next = p[length];
        if (next == '>' || next == '/' || next == ' ' || next == '\r' || next == '\n' || next == '\t') return true;
    }
    return false;
}

// What WS-Discovery announces and GetScopes returns, besides the name.
const char *const SCOPES[] = {
    "onvif://www.onvif.org/type/video_encoder",
    "onvif://www.onvif.org/Profile/Streaming",
};

struct NameScope {
    char text[sizeof("onvif://www.onvif.org/name/") + 3 * CONFIG_NAME_MAX];
};

// The name scope; a scope is a URI, so anything but letters, digits and "-._~" is percent-encoded.
NameScope name_scope() {
    NameScope scope;
    size_t    n = static_cast<size_t>(snprintf(scope.text, sizeof(scope.text), "onvif://www.onvif.org/name/"));
    for (const char *c = g_config.name; *c && n + 4 <= sizeof(scope.text); c++) {
        const unsigned char ch = static_cast<unsigned char>(*c);
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || strchr("-._~", ch)) {
            scope.text[n++] = static_cast<char>(ch);
        } else {
            n += static_cast<size_t>(snprintf(scope.text + n, sizeof(scope.text) - n, "%%%02X", ch));
        }
    }
    scope.text[n] = '\0';
    return scope;
}

// ---- SOAP ------------------------------------------------------------------

struct Xml {
    char  *buf;
    size_t size;
    size_t used;
    bool   ok;

    __attribute__((format(printf, 2, 3))) void add(const char *format, ...) {
        if (!ok) return;
        va_list args;
        va_start(args, format);
        const int n = vsnprintf(buf + used, size - used, format, args);
        va_end(args);
        if (n < 0 || static_cast<size_t>(n) >= size - used) {
            ok = false;
            return;
        }
        used += static_cast<size_t>(n);
    }
};

// Prefixes: s the envelope, tds the device service, trt the media service, tt the common types.
const char ENVELOPE[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                        "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\""
                        " xmlns:tds=\"http://www.onvif.org/ver10/device/wsdl\""
                        " xmlns:trt=\"http://www.onvif.org/ver10/media/wsdl\""
                        " xmlns:tt=\"http://www.onvif.org/ver10/schema\""
                        " xmlns:ter=\"http://www.onvif.org/ver10/error\"><s:Body>";
const char ENVELOPE_END[] = "</s:Body></s:Envelope>";

using Operation = void (*)(Xml &x, const char *ip);

struct Route {
    const char *name;
    Operation   handler;
};

void respond_text(http_response_t *response, const int status, const char *text) {
    http_response_set_status(response, status);
    http_respond_string(response, text);
}

// Finds the operation the request body names among `routes`, and sends its answer.
void dispatch(const http_request_t *request, http_response_t *response, const Route *routes, const size_t count) {
    if (request->content_length == 0 || request->content_length >= REQUEST_MAX) {
        respond_text(response, 413, "");
        return;
    }

    char *body = static_cast<char *>(pvPortMalloc(REQUEST_MAX));
    char *out  = static_cast<char *>(pvPortMalloc(RESPONSE_MAX));
    if (!body || !out) {
        vPortFree(body);
        vPortFree(out);
        respond_text(response, 503, "");
        return;
    }

    size_t got = 0;
    while (got < request->content_length) {
        const int n = http_request_read_body(request, body + got, request->content_length - got);
        if (n <= 0) break;
        got += static_cast<size_t>(n);
    }
    body[got] = '\0';

    const Route *found = nullptr;
    for (size_t i = 0; i < count && !found; i++) {
        if (has_element(body, routes[i].name)) found = &routes[i];
    }
    vPortFree(body);

    const uint32_t address = request->local_address ? request->local_address : AP_ADDRESS;
    Xml            x       = {.buf = out, .size = RESPONSE_MAX, .used = 0, .ok = true};
    x.add("%s", ENVELOPE);
    if (found) {
        found->handler(x, ip_text(address).text);
    } else {
        x.add("<s:Fault><s:Code><s:Value>s:Sender</s:Value><s:Subcode><s:Value>ter:ActionNotSupported</s:Value>"
              "</s:Subcode></s:Code><s:Reason><s:Text xml:lang=\"en\">Action not supported</s:Text></s:Reason>"
              "</s:Fault>");
    }
    x.add("%s", ENVELOPE_END);

    if (x.ok) {
        http_response_set_status(response, found ? 200 : 500);
        http_response_set_content_type(response, "application/soap+xml; charset=utf-8");
        http_respond_binary(response, out, static_cast<uint32_t>(x.used));
    } else {
        respond_text(response, 500, "");
    }
    vPortFree(out);
}

// ---- Device service --------------------------------------------------------

void get_system_date_and_time(Xml &x, const char *) {
    struct rtc_datetime now;
    rtc_get_datetime(&now);
    x.add("<tds:GetSystemDateAndTimeResponse><tds:SystemDateAndTime>"
          "<tt:DateTimeType>NTP</tt:DateTimeType><tt:DaylightSavings>false</tt:DaylightSavings>"
          "<tt:TimeZone><tt:TZ>UTC0</tt:TZ></tt:TimeZone>"
          "<tt:UTCDateTime><tt:Time><tt:Hour>%u</tt:Hour><tt:Minute>%u</tt:Minute><tt:Second>%u</tt:Second></tt:Time>"
          "<tt:Date><tt:Year>%u</tt:Year><tt:Month>%u</tt:Month><tt:Day>%u</tt:Day></tt:Date></tt:UTCDateTime>"
          "</tds:SystemDateAndTime></tds:GetSystemDateAndTimeResponse>",
          now.hour, now.minute, now.second, now.year, now.month, now.day);
}

void get_device_information(Xml &x, const char *) {
    const uint8_t *mac = g_config.mac;
    x.add("<tds:GetDeviceInformationResponse><tds:Manufacturer>bk7252-cam</tds:Manufacturer>"
          "<tds:Model>%s</tds:Model><tds:FirmwareVersion>%s</tds:FirmwareVersion>"
          "<tds:SerialNumber>%02X%02X%02X%02X%02X%02X</tds:SerialNumber><tds:HardwareId>BK7252</tds:HardwareId>"
          "</tds:GetDeviceInformationResponse>",
          get_board_name(), get_version(), mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

void get_capabilities(Xml &x, const char *ip) {
    x.add("<tds:GetCapabilitiesResponse><tds:Capabilities>"
          "<tt:Device><tt:XAddr>http://%s/onvif/device_service</tt:XAddr></tt:Device>"
          "<tt:Media><tt:XAddr>http://%s/onvif/media_service</tt:XAddr>"
          "<tt:StreamingCapabilities><tt:RTPMulticast>false</tt:RTPMulticast><tt:RTP_TCP>true</tt:RTP_TCP>"
          "<tt:RTP_RTSP_TCP>true</tt:RTP_RTSP_TCP></tt:StreamingCapabilities></tt:Media>"
          "</tds:Capabilities></tds:GetCapabilitiesResponse>",
          ip, ip);
}

void get_services(Xml &x, const char *ip) {
    x.add("<tds:GetServicesResponse>"
          "<tds:Service><tds:Namespace>http://www.onvif.org/ver10/device/wsdl</tds:Namespace>"
          "<tds:XAddr>http://%s/onvif/device_service</tds:XAddr>"
          "<tds:Version><tt:Major>2</tt:Major><tt:Minor>0</tt:Minor></tds:Version></tds:Service>"
          "<tds:Service><tds:Namespace>http://www.onvif.org/ver10/media/wsdl</tds:Namespace>"
          "<tds:XAddr>http://%s/onvif/media_service</tds:XAddr>"
          "<tds:Version><tt:Major>2</tt:Major><tt:Minor>0</tt:Minor></tds:Version></tds:Service>"
          "</tds:GetServicesResponse>",
          ip, ip);
}

void get_scopes(Xml &x, const char *) {
    x.add("<tds:GetScopesResponse>");
    for (const char *scope : SCOPES) {
        x.add("<tds:Scopes><tt:ScopeDef>Fixed</tt:ScopeDef><tt:ScopeItem>%s</tt:ScopeItem></tds:Scopes>", scope);
    }
    x.add("<tds:Scopes><tt:ScopeDef>Fixed</tt:ScopeDef>"
          "<tt:ScopeItem>onvif://www.onvif.org/hardware/%s</tt:ScopeItem></tds:Scopes>",
          get_board_name());
    x.add("<tds:Scopes><tt:ScopeDef>Configurable</tt:ScopeDef><tt:ScopeItem>%s</tt:ScopeItem></tds:Scopes>",
          name_scope().text);
    x.add("</tds:GetScopesResponse>");
}

// ---- Media service ---------------------------------------------------------

void add_profile(Xml &x, const char *element) {
    x.add("<%s fixed=\"true\" token=\"profile1\"><tt:Name>profile1</tt:Name>"
          "<tt:VideoSourceConfiguration token=\"vsc1\"><tt:Name>vsc1</tt:Name><tt:UseCount>1</tt:UseCount>"
          "<tt:SourceToken>vs1</tt:SourceToken><tt:Bounds x=\"0\" y=\"0\" width=\"%d\" height=\"%d\"/>"
          "</tt:VideoSourceConfiguration>"
          "<tt:VideoEncoderConfiguration token=\"vec1\"><tt:Name>vec1</tt:Name><tt:UseCount>1</tt:UseCount>"
          "<tt:Encoding>JPEG</tt:Encoding>"
          "<tt:Resolution><tt:Width>%d</tt:Width><tt:Height>%d</tt:Height></tt:Resolution><tt:Quality>5</tt:Quality>"
          "<tt:RateControl><tt:FrameRateLimit>%d</tt:FrameRateLimit><tt:EncodingInterval>1</tt:EncodingInterval>"
          "<tt:BitrateLimit>4000</tt:BitrateLimit></tt:RateControl>"
          "<tt:Multicast><tt:Address><tt:Type>IPv4</tt:Type><tt:IPv4Address>0.0.0.0</tt:IPv4Address></tt:Address>"
          "<tt:Port>0</tt:Port><tt:TTL>1</tt:TTL><tt:AutoStart>false</tt:AutoStart></tt:Multicast>"
          "<tt:SessionTimeout>PT60S</tt:SessionTimeout></tt:VideoEncoderConfiguration></%s>",
          element, VIDEO_WIDTH, VIDEO_HEIGHT, VIDEO_WIDTH, VIDEO_HEIGHT, VIDEO_FPS, element);
}

void get_profiles(Xml &x, const char *) {
    x.add("<trt:GetProfilesResponse>");
    add_profile(x, "trt:Profiles");
    x.add("</trt:GetProfilesResponse>");
}

void get_profile(Xml &x, const char *) {
    x.add("<trt:GetProfileResponse>");
    add_profile(x, "trt:Profile");
    x.add("</trt:GetProfileResponse>");
}

void get_stream_uri(Xml &x, const char *ip) {
    x.add("<trt:GetStreamUriResponse><trt:MediaUri><tt:Uri>rtsp://%s/</tt:Uri>"
          "<tt:InvalidAfterConnect>false</tt:InvalidAfterConnect><tt:InvalidAfterReboot>false</tt:InvalidAfterReboot>"
          "<tt:Timeout>PT0S</tt:Timeout></trt:MediaUri></trt:GetStreamUriResponse>",
          ip);
}

void get_snapshot_uri(Xml &x, const char *ip) {
    x.add("<trt:GetSnapshotUriResponse><trt:MediaUri><tt:Uri>http://%s/snapshot.jpg</tt:Uri>"
          "<tt:InvalidAfterConnect>false</tt:InvalidAfterConnect><tt:InvalidAfterReboot>false</tt:InvalidAfterReboot>"
          "<tt:Timeout>PT0S</tt:Timeout></trt:MediaUri></trt:GetSnapshotUriResponse>",
          ip);
}

void get_video_sources(Xml &x, const char *) {
    x.add("<trt:GetVideoSourcesResponse><trt:VideoSources token=\"vs1\"><tt:Framerate>%d</tt:Framerate>"
          "<tt:Resolution><tt:Width>%d</tt:Width><tt:Height>%d</tt:Height></tt:Resolution></trt:VideoSources>"
          "</trt:GetVideoSourcesResponse>",
          VIDEO_FPS, VIDEO_WIDTH, VIDEO_HEIGHT);
}

// Both service addresses take every operation: some clients send media requests to the device
// service. GetProfiles before GetProfile: has_element() matches whole names, the order only saves a search.
const Route ROUTES[] = {
    {"GetSystemDateAndTime", get_system_date_and_time},
    {"GetDeviceInformation", get_device_information},
    {"GetCapabilities", get_capabilities},
    {"GetServices", get_services},
    {"GetScopes", get_scopes},
    {"GetProfiles", get_profiles},
    {"GetProfile", get_profile},
    {"GetStreamUri", get_stream_uri},
    {"GetSnapshotUri", get_snapshot_uri},
    {"GetVideoSources", get_video_sources},
};

// ---- WS-Discovery ----------------------------------------------------------

constexpr uint16_t DISCOVERY_PORT  = 3702;
constexpr uint32_t DISCOVERY_GROUP = 0xEFFFFFFAu; // 239.255.255.250
constexpr size_t   PROBE_MAX       = 1024;
constexpr size_t   MATCH_MAX       = 1536;

char     g_probe[PROBE_MAX + 1];
char     g_match[MATCH_MAX];
uint32_t g_match_number;

// The text after "MessageID>" up to the next '<'.
void message_id(const char *probe, char *out, const size_t size) {
    out[0]          = '\0';
    const char *tag = strstr(probe, "MessageID>");
    if (!tag) return;

    const char *start = tag + strlen("MessageID>");
    size_t      n     = 0;
    while (start[n] && start[n] != '<' && n + 1 < size) {
        out[n] = start[n];
        n++;
    }
    out[n] = '\0';
}

// A probe that names types gets an answer only when it asks for a video transmitter or a device.
bool wants_us(const char *probe) {
    if (!has_element(probe, "Types")) return true;
    return strstr(probe, "NetworkVideoTransmitter") || strstr(probe, ":Device");
}

void answer_probe(const int fd, const struct sockaddr_in &peer) {
    char relates[96];
    message_id(g_probe, relates, sizeof(relates));

    // The endpoint is the same every boot: the station MAC in the shape of a UUID.
    const uint8_t *mac = g_config.mac;
    const IpText   ip  = ip_text(address_for(lwip_ntohl(peer.sin_addr.s_addr)));

    const int n = snprintf(
        g_match, sizeof(g_match),
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\""
        " xmlns:a=\"http://schemas.xmlsoap.org/ws/2004/08/addressing\""
        " xmlns:d=\"http://schemas.xmlsoap.org/ws/2005/04/discovery\""
        " xmlns:dn=\"http://www.onvif.org/ver10/network/wsdl\""
        " xmlns:tds=\"http://www.onvif.org/ver10/device/wsdl\">"
        "<s:Header><a:MessageID>urn:uuid:%08lx-0000-4000-8000-%02x%02x%02x%02x%02x%02x</a:MessageID>"
        "<a:RelatesTo>%s</a:RelatesTo>"
        "<a:To>http://schemas.xmlsoap.org/ws/2004/08/addressing/role/anonymous</a:To>"
        "<a:Action>http://schemas.xmlsoap.org/ws/2005/04/discovery/ProbeMatches</a:Action>"
        "<d:AppSequence InstanceId=\"1\" MessageNumber=\"%lu\"/></s:Header>"
        "<s:Body><d:ProbeMatches><d:ProbeMatch>"
        "<a:EndpointReference><a:Address>urn:uuid:00000000-0000-4000-8000-%02x%02x%02x%02x%02x%02x</a:Address>"
        "</a:EndpointReference>"
        "<d:Types>dn:NetworkVideoTransmitter tds:Device</d:Types>"
        "<d:Scopes>%s %s %s onvif://www.onvif.org/hardware/%s</d:Scopes>"
        "<d:XAddrs>http://%s/onvif/device_service</d:XAddrs>"
        "<d:MetadataVersion>1</d:MetadataVersion>"
        "</d:ProbeMatch></d:ProbeMatches></s:Body></s:Envelope>",
        static_cast<unsigned long>(xTaskGetTickCount()), mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], relates,
        static_cast<unsigned long>(++g_match_number), mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], SCOPES[0],
        SCOPES[1], name_scope().text, get_board_name(), ip.text);
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(g_match)) return;

    lwip_sendto(fd, g_match, static_cast<size_t>(n), 0, reinterpret_cast<const struct sockaddr *>(&peer),
                sizeof(peer));
}

int open_discovery_socket() {
    const int fd = lwip_socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;

    const int            reuse   = 1;
    const struct timeval timeout = {.tv_sec = 1, .tv_usec = 0};
    struct sockaddr_in   any     = {
              .sin_len    = sizeof(any),
              .sin_family = AF_INET,
              .sin_port   = lwip_htons(DISCOVERY_PORT),
              .sin_addr   = {.s_addr = PP_HTONL(INADDR_ANY)},
              .sin_zero   = {0},
    };

    if (lwip_setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) < 0 ||
        lwip_setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0 ||
        lwip_bind(fd, reinterpret_cast<struct sockaddr *>(&any), sizeof(any)) < 0) {
        lwip_close(fd);
        return -1;
    }
    return fd;
}

// Joins the group on every interface that is up at the time.
bool join_group(const int fd) {
    struct ip_mreq request;
    request.imr_multiaddr.s_addr = lwip_htonl(DISCOVERY_GROUP);
    request.imr_interface.s_addr = PP_HTONL(INADDR_ANY);
    return lwip_setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &request, sizeof(request)) == 0;
}

__dead2 void discovery_task(__unused void *params) {
    int fd;
    while ((fd = open_discovery_socket()) < 0) vTaskDelay(pdMS_TO_TICKS(1000));
    printf("[onvif] discovery on *:%u\r\n", DISCOVERY_PORT);

    bool station_up = false;
    bool ap_up      = false;
    bool joined     = false;

    for (;;) {
        // An interface that comes up later is in the group only after it is joined again.
        const bool station_now = wifi_sta_get_address(nullptr, nullptr, nullptr);
        const bool ap_now      = wifi_ap_is_up();
        if (station_now != station_up || ap_now != ap_up) {
            station_up = station_now;
            ap_up      = ap_now;
            joined     = false;
        }
        if (!joined && (station_up || ap_up)) joined = join_group(fd);

        struct sockaddr_in peer;
        socklen_t          peer_length = sizeof(peer);
        const int n = lwip_recvfrom(fd, g_probe, PROBE_MAX, 0, reinterpret_cast<struct sockaddr *>(&peer),
                                    &peer_length);
        if (n <= 0) continue; // the receive timeout

        g_probe[n] = '\0';
        if (has_element(g_probe, "Probe") && wants_us(g_probe)) answer_probe(fd, peer);
    }
}

StaticTask_t g_task_tcb;
StackType_t  g_task_stack[configMINIMAL_STACK_SIZE * 4];

} // namespace

void onvif_service(const http_request_t *request, http_response_t *response, __unused void *user) {
    dispatch(request, response, ROUTES, count_of(ROUTES));
}

void onvif_discovery_start() {
    // clang-format off
    xTaskCreateStatic(
        discovery_task,
        "onvif",
        count_of(g_task_stack),
        nullptr,
        configMAX_PRIORITIES - 3,
        g_task_stack,
        &g_task_tcb
    );
    // clang-format on
}

#else

void onvif_discovery_start() {}

#endif // CAMERA_I2C
