// Reads the factory calibration the vendor stores in the flash sector at
// 0x1FD000. Read only: nothing in this firmware may write that sector.
#include "rf_cal.h"

#include <stdbool.h>
#include <stddef.h>

#include "hardware/flash.h"
#include "platform/init.h"
#include "platform/manual_cal.h"
#include "platform/tlv.h"

#define RF_CAL_FLASH_ADDR   0x1FD000u
#define RF_CAL_SECTOR_SIZE  0x1000u
#define RF_CAL_HEADER_SIZE  8u // TLV magic and total length

#define ID_XTAL         0x11111105u
#define ID_LPFCAP       0x11111107u
#define ID_TXPWR_ENABLE 0x22222201u
#define ID_TXPWR_B      0x22222202u
#define ID_TXPWR_G      0x22222203u
#define ID_TXPWR_N40    0x22222204u
#define ID_DIF_N20      0x22222205u

#define TXPWR_ENABLE_ALL 0x7u // B, G and N tables all measured

#define TRIM_MAX 0x3Fu // XTAL and LPF codes are 6 bits wide

// A gain byte holds the row in [4:0]. [7] marks a channel that was interpolated
// rather than measured, and the vendor ignores it on lookup. [6:5] are unused.
#define GAIN_ROW_MASK 0x1Fu
#define GAIN_RESERVED 0x60u

#define SEEN_XTAL   (1u << 0)
#define SEEN_LPF    (1u << 1)
#define SEEN_ENABLE (1u << 2)
#define SEEN_B      (1u << 3)
#define SEEN_G      (1u << 4)
#define SEEN_N40    (1u << 5)
#define SEEN_DIF    (1u << 6)
#define SEEN_ALL    0x7Fu

typedef struct {
    uint32_t seen;
    uint32_t dif_n20;
    bool     bad;
} parse_t;

static rf_cal_t s_cal;
static bool     s_valid;

static int read_flash(void *ctx, uint32_t offset, uint8_t *buf, uint32_t len) {
    (void)ctx;
    flash_read(offset, buf, len);
    return 0;
}

// One little-endian word at addr, rejected when it exceeds max.
static uint32_t read_word(parse_t *p, uint32_t addr, uint32_t max) {
    uint8_t b[4];
    flash_read(addr, b, sizeof(b));

    uint32_t v = (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
    if (v > max) {
        p->bad = true;
        return 0;
    }
    return v;
}

static void read_gains(parse_t *p, uint32_t addr, uint8_t *rows) {
    flash_read(addr, rows, RF_CAL_CHANNELS);
    for (unsigned i = 0; i < RF_CAL_CHANNELS; i++) {
        if (rows[i] & GAIN_RESERVED) p->bad = true;
        rows[i] &= GAIN_ROW_MASK;
    }
}

static void visit(const tlv_entry_t *entry, void *ctx) {
    parse_t *p    = ctx;
    uint32_t addr = entry->payload_offset;
    uint32_t len;
    uint32_t seen;

    switch (entry->type) {
        case ID_XTAL:         len = 4;               seen = SEEN_XTAL;   break;
        case ID_LPFCAP:       len = 8;               seen = SEEN_LPF;    break;
        case ID_TXPWR_ENABLE: len = 4;               seen = SEEN_ENABLE; break;
        case ID_TXPWR_B:      len = RF_CAL_CHANNELS; seen = SEEN_B;      break;
        case ID_TXPWR_G:      len = RF_CAL_CHANNELS; seen = SEEN_G;      break;
        case ID_TXPWR_N40:    len = RF_CAL_CHANNELS; seen = SEEN_N40;    break;
        case ID_DIF_N20:      len = 4;               seen = SEEN_DIF;    break;
        default: return;
    }

    if (entry->len != len || (p->seen & seen)) {
        p->bad = true;
        return;
    }
    p->seen |= seen;

    switch (entry->type) {
        case ID_XTAL:
            s_cal.xtal = (uint8_t)read_word(p, addr, TRIM_MAX);
            break;
        case ID_LPFCAP:
            s_cal.lpf_i = (uint8_t)read_word(p, addr, TRIM_MAX);
            s_cal.lpf_q = (uint8_t)read_word(p, addr + 4, TRIM_MAX);
            break;
        case ID_TXPWR_ENABLE:
            if (read_word(p, addr, UINT32_MAX) != TXPWR_ENABLE_ALL) p->bad = true;
            break;
        case ID_TXPWR_B:
            read_gains(p, addr, s_cal.gain_b);
            break;
        case ID_TXPWR_G:
            read_gains(p, addr, s_cal.gain_g);
            break;
        case ID_TXPWR_N40:
            read_gains(p, addr, s_cal.gain_n40);
            break;
        case ID_DIF_N20:
            p->dif_n20 = read_word(p, addr, GAIN_ROW_MASK);
            break;
        default:
            break;
    }
}

// Runs before the scheduler, so no other task can be using the flash
// controller's software path at the same time.
static void rf_cal_load(void) {
    parse_t  p     = {0};
    uint32_t total = 0;

    if (tlv_read_header(read_flash, NULL, RF_CAL_FLASH_ADDR, RF_CAL_SECTOR_SIZE - RF_CAL_HEADER_SIZE, &total) !=
        TLV_OK) {
        return;
    }
    if (tlv_walk(read_flash, NULL, RF_CAL_FLASH_ADDR + RF_CAL_HEADER_SIZE, total, tlv_manual_cal_is_container, visit,
                 &p) != TLV_OK) {
        return;
    }
    if (p.bad || p.seen != SEEN_ALL) return;

    // The vendor derives 20 MHz HT from the 11g table and keeps the "N" table
    // for 40 MHz.
    for (unsigned i = 0; i < RF_CAL_CHANNELS; i++) {
        uint32_t g        = s_cal.gain_g[i];
        s_cal.gain_n20[i] = (uint8_t)(g > p.dif_n20 ? g - p.dif_n20 : 0);
    }

    s_valid = true;
}
INIT_AT(rf_cal_load, 03); // after flash_init

const rf_cal_t *rf_cal_get(void) { return s_valid ? &s_cal : NULL; }
