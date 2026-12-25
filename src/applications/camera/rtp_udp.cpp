#include "app/rtp_udp.h"

#include <string.h>

#include <task.h>

#include "lwip/pbuf.h"
#include "lwip/tcpip.h"
#include "lwip/udp.h"

#define count_of(x) (sizeof(x) / sizeof(x[0]))

// How long a packet may wait for the driver before the link is given up.
constexpr uint32_t SEND_WAIT_MS = 1000;

namespace {

// Runs on the tcpip thread. Any RTCP packet from the client shows it is still there.
void on_rtcp(void *arg, udp_pcb *, pbuf *p, const ip_addr_t *addr, u16_t) {
    auto *link = static_cast<RtpUdp *>(arg);
    if (ip4_addr_get_u32(addr) == link->peer) __atomic_store_n(&link->last_rtcp, xTaskGetTickCount(), __ATOMIC_RELAXED);
    pbuf_free(p);
}

udp_pcb *open_pcb(const uint16_t local_port, const uint32_t peer, const uint16_t peer_port) {
    udp_pcb *pcb = udp_new();
    if (!pcb) return nullptr;

    const ip_addr_t address = IPADDR4_INIT(peer);
    if (udp_bind(pcb, IP_ADDR_ANY, local_port) != ERR_OK || udp_connect(pcb, &address, peer_port) != ERR_OK) {
        udp_remove(pcb);
        return nullptr;
    }
    return pcb;
}

} // namespace

bool rtp_udp_open(RtpUdp &link, const uint16_t server_port, const uint32_t peer, const uint16_t rtp_port,
                  const uint16_t rtcp_port) {
    memset(&link, 0, sizeof(link));
    link.peer      = peer;
    link.last_rtcp = xTaskGetTickCount();

    LOCK_TCPIP_CORE();
    link.rtp  = open_pcb(server_port, peer, rtp_port);
    link.rtcp = open_pcb(static_cast<uint16_t>(server_port + 1), peer, rtcp_port);
    if (link.rtcp) udp_recv(link.rtcp, on_rtcp, &link);
    UNLOCK_TCPIP_CORE();

    if (link.rtp && link.rtcp) return true;
    rtp_udp_close(link);
    return false;
}

bool rtp_udp_send(RtpUdp &link, const uint8_t *packet, const size_t length) {
    const TickType_t started = xTaskGetTickCount();
    auto waited_too_long = [started] {
        return static_cast<TickType_t>(xTaskGetTickCount() - started) >= pdMS_TO_TICKS(SEND_WAIT_MS);
    };

    // The slot's packet is still held by the driver while it has a reference of its own.
    pbuf *&slot = link.in_flight[link.next];
    while (slot && slot->ref > 1) {
        if (waited_too_long()) return false;
        vTaskDelay(1);
    }

    for (;;) {
        LOCK_TCPIP_CORE();
        if (slot) {
            pbuf_free(slot);
            slot = nullptr;
        }

        err_t err = ERR_MEM;
        pbuf *p   = pbuf_alloc(PBUF_TRANSPORT, static_cast<u16_t>(length), PBUF_RAM);
        if (p) {
            memcpy(p->payload, packet, length);
            err = udp_send(link.rtp, p);
            if (err == ERR_OK) {
                slot = p; // kept, to see when the driver lets go of it
            } else {
                pbuf_free(p);
            }
        }
        UNLOCK_TCPIP_CORE();

        if (err == ERR_OK) break;
        // Out of memory or a full driver queue: both clear as the earlier packets go out.
        if (waited_too_long()) return false;
        vTaskDelay(1);
    }

    link.next = (link.next + 1) % count_of(link.in_flight);
    return true;
}

TickType_t rtp_udp_last_heard(const RtpUdp &link) { return __atomic_load_n(&link.last_rtcp, __ATOMIC_RELAXED); }

void rtp_udp_close(RtpUdp &link) {
    LOCK_TCPIP_CORE();
    if (link.rtp) udp_remove(link.rtp);
    if (link.rtcp) udp_remove(link.rtcp);
    link.rtp  = nullptr;
    link.rtcp = nullptr;

    for (pbuf *&p : link.in_flight) {
        if (p) pbuf_free(p);
        p = nullptr;
    }
    UNLOCK_TCPIP_CORE();
}
