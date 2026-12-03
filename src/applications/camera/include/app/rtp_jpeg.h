#pragma once

#include <stddef.h>
#include <stdint.h>

// Packs baseline JPEG frames into RTP packets of payload type 26 (RFC 2435): the headers are cut off, and the
// quantization tables travel in the first packet of each frame. The receiver uses the standard Huffman tables
// of the JPEG standard.

// Room in front of every packet that send() may overwrite, for the framing of RTP over TCP.
constexpr size_t RTP_PREFIX = 4;

// Most JPEG bytes in one packet: with the largest header a packet still fits a 1500-byte MTU over UDP.
constexpr size_t RTP_DATA_MAX = 1200;

// RTP 12, JPEG 8, restart 4, quantization header 4 and two tables of 64.
constexpr size_t RTP_HEADER_MAX = 12 + 8 + 4 + 4 + 128;

struct RtpJpegSender {
    // Sends one packet: `packet` points at the RTP header, and RTP_PREFIX bytes in front of it are the
    // sender's to overwrite. Returns false when the packet could not be sent.
    bool (*send)(void *context, uint8_t *packet, size_t length);
    void *context;

    uint32_t ssrc;
    uint16_t sequence;

    alignas(4) uint8_t storage[RTP_PREFIX + RTP_HEADER_MAX + RTP_DATA_MAX]; // private
};

enum class RtpSend {
    Sent,
    Unsupported, // the frame is not in a form RTP/JPEG carries; nothing was sent
    Failed,      // send() failed
};

// Sends one whole frame (FF D8 ... FF D9); the last packet carries the marker bit. `timestamp` is in units
// of 1/90000 s.
RtpSend rtp_jpeg_send_frame(RtpJpegSender &sender, const uint8_t *jpeg, size_t size, uint32_t timestamp);
