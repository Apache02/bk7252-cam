#pragma once

#include <stddef.h>
#include <stdint.h>

#include <FreeRTOS.h>

struct udp_pcb;
struct pbuf;

// The fixed pair of server ports: there is one RTSP session at a time.
constexpr uint16_t RTP_UDP_SERVER_PORT = 6970; // and 6971 for RTCP

// RTP and RTCP over UDP to one client. The packets go through lwIP's raw API, each one copied into a pbuf of
// its own: the Wi-Fi driver sends a pbuf after lwIP has returned, so a buffer the caller reuses cannot be
// handed over by reference.
struct RtpUdp {
    udp_pcb *rtp;
    udp_pcb *rtcp;
    uint32_t peer; // the client's address, in network order

    pbuf    *in_flight[3]; // private: what the driver may still hold, oldest first
    unsigned next;

    TickType_t last_rtcp; // private: read it with rtp_udp_last_heard()
};

// Binds the server ports and aims at the client's ports. Returns false when the ports could not be had.
bool rtp_udp_open(RtpUdp &link, uint32_t peer, uint16_t rtp_port, uint16_t rtcp_port);

// Sends one packet. Waits while the driver holds too many earlier ones. Returns false when the packet could
// not be sent for long enough that the link is no use.
bool rtp_udp_send(RtpUdp &link, const uint8_t *packet, size_t length);

// When the client's last RTCP packet came; the opening time before the first one.
TickType_t rtp_udp_last_heard(const RtpUdp &link);

void rtp_udp_close(RtpUdp &link);
