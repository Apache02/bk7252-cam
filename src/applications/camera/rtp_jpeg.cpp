#include "app/rtp_jpeg.h"

#include <string.h>

#define RTP_PAYLOAD_TYPE_JPEG 26

namespace {

struct JpegInfo {
    uint16_t width;
    uint16_t height;
    uint8_t  type; // 0 for 4:2:2, 1 for 4:2:0, plus 64 when restart markers are used
    uint16_t restart_interval;
    uint8_t  tables[128]; // the luma and the chroma table

    const uint8_t *scan; // the entropy-coded data, without the end-of-image marker
    size_t         scan_size;
};

uint16_t read16(const uint8_t *p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }

void put16(uint8_t *p, const uint16_t value) {
    p[0] = static_cast<uint8_t>(value >> 8);
    p[1] = static_cast<uint8_t>(value);
}

void put32(uint8_t *p, const uint32_t value) {
    put16(p, static_cast<uint16_t>(value >> 16));
    put16(p + 2, static_cast<uint16_t>(value));
}

// Reads the headers up to the start of the scan. Only a baseline JPEG with three components, 2x1 or 2x2 luma
// sampling and two 8-bit tables can be carried.
bool parse(const uint8_t *data, const size_t size, JpegInfo &info) {
    memset(&info, 0, sizeof(info));
    if (size < 4 || data[0] != 0xFF || data[1] != 0xD8) return false;

    bool     have_frame = false;
    unsigned have_table = 0;
    size_t   p          = 2;

    while (p + 4 <= size) {
        if (data[p] != 0xFF) return false;
        const uint8_t marker = data[p + 1];

        if (marker == 0xFF) { // fill byte
            p++;
            continue;
        }
        if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD8)) { // markers without a length
            p += 2;
            continue;
        }
        if (marker == 0xD9) return false; // the image ends before any scan

        const size_t length = read16(data + p + 2);
        if (length < 2 || p + 2 + length > size) return false;

        const uint8_t *segment = data + p + 4;
        size_t         left    = length - 2;

        switch (marker) {
            case 0xDB: // quantization tables
                while (left > 0) {
                    if (left < 65 || (segment[0] >> 4) != 0) return false;
                    const unsigned id = segment[0] & 0x0F;
                    if (id > 1) return false;
                    memcpy(info.tables + id * 64, segment + 1, 64);
                    have_table |= 1u << id;
                    segment += 65;
                    left -= 65;
                }
                break;

            case 0xC0: // baseline frame
                if (left < 15 || segment[0] != 8 || segment[5] != 3) return false;
                info.height = read16(segment + 1);
                info.width  = read16(segment + 3);
                // Luma 2x1 or 2x2; both chroma components 1x1.
                if (segment[10] != 0x11 || segment[13] != 0x11) return false;
                if (segment[7] == 0x21) {
                    info.type = 0;
                } else if (segment[7] == 0x22) {
                    info.type = 1;
                } else {
                    return false;
                }
                have_frame = true;
                break;

            case 0xC1: case 0xC2: case 0xC3: case 0xC5: case 0xC6: case 0xC7:
            case 0xC9: case 0xCA: case 0xCB: case 0xCD: case 0xCE: case 0xCF:
                return false; // not baseline

            case 0xDD: // restart interval
                if (left < 2) return false;
                info.restart_interval = read16(segment);
                break;

            case 0xDA: { // the scan
                if (!have_frame || have_table != 3) return false;
                // The packet carries the size in blocks of 8, one byte each.
                if (info.width == 0 || info.height == 0 || info.width > 2040 || info.height > 2040) return false;

                const size_t start = p + 2 + length;
                size_t       end   = size;
                if (end >= start + 2 && data[end - 2] == 0xFF && data[end - 1] == 0xD9) end -= 2;
                if (end <= start) return false;

                info.scan      = data + start;
                info.scan_size = end - start;
                if (info.restart_interval) info.type |= 64;
                return true;
            }

            default:
                break;
        }

        p += 2 + length;
    }

    return false;
}

} // namespace

RtpSend rtp_jpeg_send_frame(RtpJpegSender &sender, const uint8_t *jpeg, const size_t size, const uint32_t timestamp) {
    JpegInfo info;
    if (!parse(jpeg, size, info)) return RtpSend::Unsupported;

    uint8_t *packet = sender.storage + RTP_PREFIX;
    size_t   offset = 0;

    while (offset < info.scan_size) {
        size_t chunk = info.scan_size - offset;
        if (chunk > RTP_DATA_MAX) chunk = RTP_DATA_MAX;
        const bool first = offset == 0;
        const bool last  = offset + chunk == info.scan_size;

        uint8_t *p = packet;

        // RTP header
        *p++ = 0x80;
        *p++ = static_cast<uint8_t>((last ? 0x80 : 0x00) | RTP_PAYLOAD_TYPE_JPEG);
        put16(p, sender.sequence);
        put32(p + 2, timestamp);
        put32(p + 6, sender.ssrc);
        p += 10;

        // JPEG header: type-specific, fragment offset, type, Q, width and height in blocks of 8
        *p++ = 0;
        *p++ = static_cast<uint8_t>(offset >> 16);
        *p++ = static_cast<uint8_t>(offset >> 8);
        *p++ = static_cast<uint8_t>(offset);
        *p++ = info.type;
        *p++ = 255; // the tables follow in the first packet of every frame
        *p++ = static_cast<uint8_t>((info.width + 7) / 8);
        *p++ = static_cast<uint8_t>((info.height + 7) / 8);

        if (info.type >= 64) {
            put16(p, info.restart_interval);
            put16(p + 2, 0xFFFF); // first and last, no alignment of the restarts
            p += 4;
        }

        if (first) {
            *p++ = 0; // must be zero
            *p++ = 0; // 8-bit tables
            put16(p, sizeof(info.tables));
            p += 2;
            memcpy(p, info.tables, sizeof(info.tables));
            p += sizeof(info.tables);
        }

        memcpy(p, info.scan + offset, chunk);
        p += chunk;

        if (!sender.send(sender.context, packet, static_cast<size_t>(p - packet))) return RtpSend::Failed;

        sender.sequence++;
        offset += chunk;
    }

    return RtpSend::Sent;
}
