/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* macOS 27.3 native HID descriptors and report packers for NT01 (1800x2880 portrait / 2880x1800 landscape). */
#include "Nt01Hid.h"

#include <string.h>

/* Consumer Control (0x0C/0x01), Report ID 2, 2 bytes (ID + 1 byte bitmask):
 * bit 0: AC Home (0x0223), bit 1: Power (0x0030), bit 2: Volume Increment (0x00E9),
 * bit 3: Volume Decrement (0x00EA), bits 4..7: padding. */
const uint8_t nt01_hid_consumer_descriptor[] = {
    0x05u, 0x0Cu,
    0x09u, 0x01u,
    0xA1u, 0x01u,
    0x85u, NT01_HID_CONSUMER_REPORT_ID,
    0x15u, 0x00u,
    0x25u, 0x01u,
    0x75u, 0x01u,
    0x95u, 0x04u,
    0x0Au, 0x23u, 0x02u,
    0x09u, 0x30u,
    0x09u, 0xE9u,
    0x09u, 0xEAu,
    0x81u, 0x02u,
    0x75u, 0x04u,
    0x95u, 0x01u,
    0x81u, 0x03u,
    0xC0u,
};

/* 10-finger Direct Touch Screen (0x0D/0x04), Report ID 3, 84 bytes (matching macOS 27.3 Direct Touch):
 * Each finger collection is 8 bytes: TipSwitch/Confidence/InRange (3b) + pad (5b) + Contact ID (8b) +
 * X (16b, 0.1 mm physical) + Y (16b, 0.1 mm physical) + Width/Height (2x8b, 0.1 mm physical),
 * followed by Contact Count (8b, 0..10) + Relative Scan Time (16b, 100 us units).
 * Active contacts emit flags=0x07 (TipSwitch|Confidence|InRange); tip-up emits 0x02 (Confidence only). */
#define NT01_FINGER_DESC(x_lo, x_hi, px_lo, px_hi, y_lo, y_hi, py_lo, py_hi)                  \
    0x05u, 0x0Du, 0x09u, 0x22u, 0xA1u, 0x02u,                                                 \
      0x09u, 0x42u, 0x09u, 0x47u, 0x09u, 0x32u,                                               \
      0x15u, 0x00u, 0x25u, 0x01u, 0x75u, 0x01u, 0x95u, 0x03u, 0x81u, 0x02u,                   \
      0x75u, 0x05u, 0x95u, 0x01u, 0x81u, 0x03u,                                               \
      0x09u, 0x51u, 0x75u, 0x08u, 0x95u, 0x01u, 0x15u, 0x00u, 0x26u, 0xFFu, 0x00u, 0x81u, 0x02u, \
      0x05u, 0x01u, 0x55u, 0x0Eu, 0x65u, 0x11u,                                               \
      0x09u, 0x30u, 0x15u, 0x00u, 0x26u, (x_lo), (x_hi), 0x35u, 0x00u, 0x46u, (px_lo), (px_hi), \
      0x75u, 0x10u, 0x95u, 0x01u, 0x81u, 0x02u,                                               \
      0x09u, 0x31u, 0x26u, (y_lo), (y_hi), 0x46u, (py_lo), (py_hi), 0x81u, 0x02u,             \
      0x05u, 0x0Du, 0x09u, 0x48u, 0x09u, 0x49u,                                               \
      0x15u, 0x00u, 0x26u, 0xFFu, 0x00u, 0x35u, 0x00u, 0x46u, 0xFFu, 0x00u,                   \
      0x75u, 0x08u, 0x95u, 0x02u, 0x81u, 0x02u,                                               \
      0x55u, 0x00u, 0x65u, 0x00u, 0x35u, 0x00u, 0x45u, 0x00u,                                 \
    0xC0u

#define NT01_TOUCH_TAIL                                                                       \
    0x05u, 0x0Du,                                                                             \
    0x09u, 0x54u, 0x15u, 0x00u, 0x25u, 0x0Au, 0x75u, 0x08u, 0x95u, 0x01u, 0x81u, 0x02u,       \
    0x09u, 0x56u, 0x66u, 0x01u, 0x10u, 0x55u, 0x0Cu,                                          \
    0x15u, 0x00u, 0x27u, 0xFFu, 0xFFu, 0x00u, 0x00u, 0x75u, 0x10u, 0x95u, 0x01u, 0x81u, 0x02u, \
    0x55u, 0x00u, 0x65u, 0x00u,                                                               \
    0xC0u

#define NT01_FINGER_PORTRAIT \
    NT01_FINGER_DESC(0x4Fu, 0x46u, 0xC8u, 0x05u, 0x7Fu, 0x70u, 0x42u, 0x09u) /* 17999x28799, 148.0x237.0 mm */
#define NT01_FINGER_LANDSCAPE \
    NT01_FINGER_DESC(0x7Fu, 0x70u, 0x42u, 0x09u, 0x4Fu, 0x46u, 0xC8u, 0x05u) /* 28799x17999, 237.0x148.0 mm */

const uint8_t nt01_hid_touch_descriptor[] = {
    0x05u, 0x0Du, 0x09u, 0x04u, 0xA1u, 0x01u,
    0x85u, NT01_HID_TOUCH_REPORT_ID,
    NT01_FINGER_PORTRAIT, NT01_FINGER_PORTRAIT, NT01_FINGER_PORTRAIT, NT01_FINGER_PORTRAIT, NT01_FINGER_PORTRAIT,
    NT01_FINGER_PORTRAIT, NT01_FINGER_PORTRAIT, NT01_FINGER_PORTRAIT, NT01_FINGER_PORTRAIT, NT01_FINGER_PORTRAIT,
    NT01_TOUCH_TAIL
};

const uint8_t nt01_hid_touch_landscape_descriptor[] = {
    0x05u, 0x0Du, 0x09u, 0x04u, 0xA1u, 0x01u,
    0x85u, NT01_HID_TOUCH_REPORT_ID,
    NT01_FINGER_LANDSCAPE, NT01_FINGER_LANDSCAPE, NT01_FINGER_LANDSCAPE, NT01_FINGER_LANDSCAPE, NT01_FINGER_LANDSCAPE,
    NT01_FINGER_LANDSCAPE, NT01_FINGER_LANDSCAPE, NT01_FINGER_LANDSCAPE, NT01_FINGER_LANDSCAPE, NT01_FINGER_LANDSCAPE,
    NT01_TOUCH_TAIL
};

/* Active Stylus Digitizer (0x0D/0x02 -> 0x20), Report ID 4, 10 bytes (portrait):
 * Logical 0..18000 x 0..28800, Physical 148.0mm x 237.0mm (dtbo_a.img 0x94 x 0xed). */
const uint8_t nt01_hid_pen_descriptor[] = {
    0x05u, 0x0Du, 0x09u, 0x02u, 0xA1u, 0x01u,
    0x85u, NT01_HID_PEN_REPORT_ID,
    0x09u, 0x20u, 0xA1u, 0x00u,
    0x09u, 0x42u, 0x09u, 0x44u, 0x09u, 0x5Au, 0x09u, 0x3Cu, 0x09u, 0x32u,
    0x15u, 0x00u, 0x25u, 0x01u, 0x75u, 0x01u, 0x95u, 0x05u, 0x81u, 0x02u,
    0x75u, 0x03u, 0x95u, 0x01u, 0x81u, 0x03u,
    0x05u, 0x01u, 0x55u, 0x0Eu, 0x65u, 0x11u,
    0x09u, 0x30u, 0x15u, 0x00u, 0x26u, 0x50u, 0x46u, /* 18000 */
    0x35u, 0x00u, 0x46u, 0xC8u, 0x05u,               /* 1480 (148.0 mm) */
    0x75u, 0x10u, 0x95u, 0x01u, 0x81u, 0x02u,
    0x09u, 0x31u, 0x26u, 0x80u, 0x70u,               /* 28800 */
    0x46u, 0x42u, 0x09u,                             /* 2370 (237.0 mm) */
    0x81u, 0x02u,
    0x05u, 0x0Du, 0x55u, 0x00u, 0x65u, 0x00u,
    0x09u, 0x30u, 0x26u, 0xFFu, 0x0Fu, 0x45u, 0x00u,
    0x75u, 0x10u, 0x95u, 0x01u, 0x81u, 0x02u,
    0x09u, 0x3Du, 0x09u, 0x3Eu,
    0x15u, 0xC4u, 0x25u, 0x3Cu, 0x35u, 0xC4u, 0x45u, 0x3Cu, 0x65u, 0x14u,
    0x75u, 0x08u, 0x95u, 0x02u, 0x81u, 0x02u,
    0xC0u, 0xC0u,
};

/* Active Stylus Digitizer (0x0D/0x02 -> 0x20), Report ID 4, 10 bytes (landscape):
 * Logical 0..28800 x 0..18000, Physical 237.0mm x 148.0mm. */
const uint8_t nt01_hid_pen_landscape_descriptor[] = {
    0x05u, 0x0Du, 0x09u, 0x02u, 0xA1u, 0x01u,
    0x85u, NT01_HID_PEN_REPORT_ID,
    0x09u, 0x20u, 0xA1u, 0x00u,
    0x09u, 0x42u, 0x09u, 0x44u, 0x09u, 0x5Au, 0x09u, 0x3Cu, 0x09u, 0x32u,
    0x15u, 0x00u, 0x25u, 0x01u, 0x75u, 0x01u, 0x95u, 0x05u, 0x81u, 0x02u,
    0x75u, 0x03u, 0x95u, 0x01u, 0x81u, 0x03u,
    0x05u, 0x01u, 0x55u, 0x0Eu, 0x65u, 0x11u,
    0x09u, 0x30u, 0x15u, 0x00u, 0x26u, 0x80u, 0x70u, /* 28800 */
    0x35u, 0x00u, 0x46u, 0x42u, 0x09u,               /* 2370 (237.0 mm) */
    0x75u, 0x10u, 0x95u, 0x01u, 0x81u, 0x02u,
    0x09u, 0x31u, 0x26u, 0x50u, 0x46u,               /* 18000 */
    0x46u, 0xC8u, 0x05u,                             /* 1480 (148.0 mm) */
    0x81u, 0x02u,
    0x05u, 0x0Du, 0x55u, 0x00u, 0x65u, 0x00u,
    0x09u, 0x30u, 0x26u, 0xFFu, 0x0Fu, 0x45u, 0x00u,
    0x75u, 0x10u, 0x95u, 0x01u, 0x81u, 0x02u,
    0x09u, 0x3Du, 0x09u, 0x3Eu,
    0x15u, 0xC4u, 0x25u, 0x3Cu, 0x35u, 0xC4u, 0x45u, 0x3Cu, 0x65u, 0x14u,
    0x75u, 0x08u, 0x95u, 0x02u, 0x81u, 0x02u,
    0xC0u, 0xC0u,
};

/* Absolute desktop pointer (0x01/0x02), Report ID 1, 6 bytes. */
const uint8_t nt01_hid_pointer_descriptor[] = {
    0x05u, 0x01u, 0x09u, 0x02u, 0xA1u, 0x01u,
    0x85u, NT01_HID_POINTER_REPORT_ID,
    0x09u, 0x01u, 0xA1u, 0x00u,
    0x05u, 0x09u, 0x09u, 0x01u,
    0x15u, 0x00u, 0x25u, 0x01u, 0x75u, 0x01u, 0x95u, 0x01u, 0x81u, 0x02u,
    0x75u, 0x07u, 0x95u, 0x01u, 0x81u, 0x03u,
    0x05u, 0x01u, 0x09u, 0x30u, 0x09u, 0x31u,
    0x15u, 0x00u, 0x26u, 0xFFu, 0x7Fu, 0x75u, 0x10u, 0x95u, 0x02u, 0x81u, 0x02u,
    0xC0u, 0xC0u,
};

/* System Control (0x01/0x80) -> System Wake Up (0x83), Report ID 5, 2 bytes. */
const uint8_t nt01_hid_wake_descriptor[] = {
    0x05u, 0x01u, 0x09u, 0x80u, 0xA1u, 0x01u,
    0x85u, NT01_HID_WAKE_REPORT_ID,
    0x09u, 0x83u, 0x15u, 0x00u, 0x25u, 0x01u, 0x75u, 0x01u, 0x95u, 0x01u, 0x81u, 0x02u,
    0x75u, 0x07u, 0x95u, 0x01u, 0x81u, 0x03u,
    0xC0u,
};

const unsigned nt01_hid_consumer_descriptor_bytes = (unsigned)sizeof(nt01_hid_consumer_descriptor);
const unsigned nt01_hid_touch_descriptor_bytes = (unsigned)sizeof(nt01_hid_touch_descriptor);
const unsigned nt01_hid_touch_landscape_descriptor_bytes = (unsigned)sizeof(nt01_hid_touch_landscape_descriptor);
const unsigned nt01_hid_pen_descriptor_bytes = (unsigned)sizeof(nt01_hid_pen_descriptor);
const unsigned nt01_hid_pen_landscape_descriptor_bytes = (unsigned)sizeof(nt01_hid_pen_landscape_descriptor);
const unsigned nt01_hid_pointer_descriptor_bytes = (unsigned)sizeof(nt01_hid_pointer_descriptor);
const unsigned nt01_hid_wake_descriptor_bytes = (unsigned)sizeof(nt01_hid_wake_descriptor);

struct bit_writer {
    uint8_t *report;
    size_t bytes;
    unsigned bit;
    int overflow;
};

static void put_bits(struct bit_writer *w, uint32_t value, unsigned bits) {
    for (unsigned i = 0u; i < bits; ++i) {
        const unsigned idx = w->bit >> 3;
        const unsigned off = w->bit & 7u;
        if (idx >= w->bytes) { w->overflow = 1; return; }
        if ((value >> i) & 1u) w->report[idx] |= (uint8_t)(1u << off);
        w->bit++;
    }
}

unsigned nt01_hid_consumer_report(uint32_t mask, uint8_t *report, size_t bytes) {
    if (!report || bytes < NT01_HID_CONSUMER_BYTES) return 0u;
    report[0] = NT01_HID_CONSUMER_REPORT_ID;
    report[1] = (uint8_t)(mask & 0x0Fu);
    return NT01_HID_CONSUMER_BYTES;
}

unsigned nt01_hid_touch_report(const struct nt01_hid_contact *contacts, unsigned count,
                               uint16_t scan_time, uint8_t *report, size_t bytes) {
    if (!report || bytes < NT01_HID_TOUCH_BYTES || count > NT01_HID_TOUCH_MAX_CONTACTS) return 0u;
    if (count != 0u && !contacts) return 0u;
    memset(report, 0, bytes);
    report[0] = NT01_HID_TOUCH_REPORT_ID;
    struct bit_writer w = {report + 1u, bytes - 1u, 0u, 0};
    for (unsigned i = 0u; i < NT01_HID_TOUCH_MAX_CONTACTS; ++i) {
        const struct nt01_hid_contact *c = (i < count) ? &contacts[i] : NULL;
        if (!c || (c->id == 0u && !c->active)) {
            put_bits(&w, 0u, 64u);
            continue;
        }
        const uint16_t x = c->x > NT01_HID_TOUCH_MAX_Y_PORTRAIT ? NT01_HID_TOUCH_MAX_Y_PORTRAIT : c->x;
        const uint16_t y = c->y > NT01_HID_TOUCH_MAX_Y_PORTRAIT ? NT01_HID_TOUCH_MAX_Y_PORTRAIT : c->y;
        const uint8_t width = c->width ? c->width : 80u;
        const uint32_t flags = c->active ? 0x07u : 0x02u; /* TipSwitch|Confidence|InRange vs tip-up */
        put_bits(&w, flags, 3u);
        put_bits(&w, 0u, 5u);
        put_bits(&w, c->id, 8u);
        put_bits(&w, x, 16u);
        put_bits(&w, y, 16u);
        put_bits(&w, width, 8u);
        put_bits(&w, width, 8u);
    }
    put_bits(&w, count, 8u);
    put_bits(&w, scan_time, 16u);
    if (w.overflow || w.bit != NT01_HID_TOUCH_PAYLOAD_BYTES * 8u) return 0u;
    return NT01_HID_TOUCH_BYTES;
}

unsigned nt01_hid_pen_report(int in_range, int tip, int barrel1, int barrel2,
                             uint16_t x, uint16_t y, uint16_t pressure,
                             int8_t tilt_x, int8_t tilt_y,
                             uint8_t *report, size_t bytes) {
    if (!report || bytes < NT01_HID_PEN_BYTES) return 0u;
    if (x > 28800u) x = 28800u;
    if (y > 28800u) y = 28800u;
    if (pressure > 4095u) pressure = 4095u;
    if (tilt_x > 60) tilt_x = 60;
    if (tilt_x < -60) tilt_x = -60;
    if (tilt_y > 60) tilt_y = 60;
    if (tilt_y < -60) tilt_y = -60;
    uint8_t flags = 0u;
    if (tip) flags |= (1u << 0);
    if (barrel1) flags |= (1u << 1);
    if (barrel2) flags |= (1u << 2);
    if (in_range) flags |= (1u << 4);
    report[0] = NT01_HID_PEN_REPORT_ID;
    report[1] = flags;
    report[2] = (uint8_t)(x & 0xFFu);
    report[3] = (uint8_t)(x >> 8);
    report[4] = (uint8_t)(y & 0xFFu);
    report[5] = (uint8_t)(y >> 8);
    report[6] = (uint8_t)(pressure & 0xFFu);
    report[7] = (uint8_t)(pressure >> 8);
    report[8] = (uint8_t)tilt_x;
    report[9] = (uint8_t)tilt_y;
    return NT01_HID_PEN_BYTES;
}

unsigned nt01_hid_pointer_report(int down, uint16_t x, uint16_t y,
                                 uint8_t *report, size_t bytes) {
    if (!report || bytes < NT01_HID_POINTER_BYTES) return 0u;
    if (x > NT01_HID_POINTER_MAX) x = NT01_HID_POINTER_MAX;
    if (y > NT01_HID_POINTER_MAX) y = NT01_HID_POINTER_MAX;
    report[0] = NT01_HID_POINTER_REPORT_ID;
    report[1] = down ? 1u : 0u;
    report[2] = (uint8_t)(x & 0xFFu);
    report[3] = (uint8_t)(x >> 8);
    report[4] = (uint8_t)(y & 0xFFu);
    report[5] = (uint8_t)(y >> 8);
    return NT01_HID_POINTER_BYTES;
}

unsigned nt01_hid_wake_report(int down, uint8_t *report, size_t bytes) {
    if (!report || bytes < NT01_HID_WAKE_BYTES) return 0u;
    report[0] = NT01_HID_WAKE_REPORT_ID;
    report[1] = down ? 1u : 0u;
    return NT01_HID_WAKE_BYTES;
}

void nt01_rotate_point(unsigned rot, unsigned raw_x, unsigned raw_y,
                       unsigned phys_w, unsigned phys_h,
                       unsigned *out_x, unsigned *out_y,
                       unsigned *out_w, unsigned *out_h) {
    if (phys_w == 0u || phys_h == 0u) return;
    if (raw_x >= phys_w) raw_x = phys_w - 1u;
    if (raw_y >= phys_h) raw_y = phys_h - 1u;
    if (rot == 1u) {
        /* 90 deg CCW (USB-C on right): display (lx,ly)->(physW-1-ly, lx); inverse (tx,ty)->(ty, physW-1-tx). */
        if (out_x) *out_x = raw_y;
        if (out_y) *out_y = (phys_w - 1u) - raw_x;
        if (out_w) *out_w = phys_h;
        if (out_h) *out_h = phys_w;
    } else if (rot == 3u) {
        /* 90 deg CW (USB-C on left): display (lx,ly)->(ly, physH-1-lx); inverse (tx,ty)->(physH-1-ty, tx). */
        if (out_x) *out_x = (phys_h - 1u) - raw_y;
        if (out_y) *out_y = raw_x;
        if (out_w) *out_w = phys_h;
        if (out_h) *out_h = phys_w;
    } else {
        if (out_x) *out_x = raw_x;
        if (out_y) *out_y = raw_y;
        if (out_w) *out_w = phys_w;
        if (out_h) *out_h = phys_h;
    }
}

void nt01_rotate_tilt(unsigned rot, int8_t raw_tx, int8_t raw_ty,
                      int8_t *out_tx, int8_t *out_ty) {
    int tx = raw_tx;
    int ty = raw_ty;
    if (rot == 1u) {
        const int nx = ty;
        const int ny = -tx;
        tx = nx;
        ty = ny;
    } else if (rot == 3u) {
        const int nx = -ty;
        const int ny = tx;
        tx = nx;
        ty = ny;
    }
    if (tx > 60) tx = 60;
    if (tx < -60) tx = -60;
    if (ty > 60) ty = 60;
    if (ty < -60) ty = -60;
    if (out_tx) *out_tx = (int8_t)tx;
    if (out_ty) *out_ty = (int8_t)ty;
}

unsigned nt01_hid_report_bits(const uint8_t *desc, size_t bytes, unsigned report_id) {
    if (!desc || bytes == 0u) return 0u;
    unsigned cur_id = 0u, rep_size = 0u, rep_count = 0u, bits = 0u;
    int has_size = 0, has_count = 0;
    size_t off = 0u;
    while (off < bytes) {
        const uint8_t p = desc[off];
        if (p == 0xFEu) {
            const unsigned len = (off + 1u < bytes) ? desc[off + 1u] : 0u;
            off += 3u + len;
            continue;
        }
        unsigned sz = p & 0x03u;
        if (sz == 3u) sz = 4u;
        if (off + 1u + sz > bytes) return 0u;
        unsigned val = 0u;
        for (unsigned i = 0u; i < sz; ++i) val |= (unsigned)desc[off + 1u + i] << (8u * i);
        switch (p & 0xFCu) {
        case 0x84u: cur_id = val; break;
        case 0x74u: rep_size = val; has_size = 1; break;
        case 0x94u: rep_count = val; has_count = 1; break;
        case 0x80u:
            if (cur_id == report_id) {
                if (!has_size || !has_count) return 0u;
                bits += rep_size * rep_count;
            }
            break;
        default: break;
        }
        off += 1u + sz;
    }
    return bits;
}
