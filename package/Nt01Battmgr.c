/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "Nt01Battmgr.h"

#define NO_CYCLE 0xffu

static const struct {
    uint8_t op;
    uint8_t prop;
} kFields[NbFields] = {
    [NbStatus]        = {NT01_BATTMGR_OP_BATT_GET, 0u},
    [NbHealth]        = {NT01_BATTMGR_OP_BATT_GET, 1u},
    [NbPresent]       = {NT01_BATTMGR_OP_BATT_GET, 2u},
    [NbChargeType]    = {NT01_BATTMGR_OP_BATT_GET, 3u},
    [NbCapacity]      = {NT01_BATTMGR_OP_BATT_GET, 4u},
    [NbVoltage]       = {NT01_BATTMGR_OP_BATT_GET, 7u},
    [NbCurrent]       = {NT01_BATTMGR_OP_BATT_GET, 9u},
    [NbChargeCurrent] = {NT01_BATTMGR_OP_BATT_GET, 12u},
    [NbTemperature]   = {NT01_BATTMGR_OP_BATT_GET, 13u},
    [NbChargeCounter] = {NT01_BATTMGR_OP_BATT_GET, 15u},
    [NbCycles]        = {NT01_BATTMGR_OP_BATT_GET, 16u},
    [NbDesign]        = {NT01_BATTMGR_OP_BATT_GET, 17u},
    [NbFull]          = {NT01_BATTMGR_OP_BATT_GET, 18u},
    [NbTimeToFull]    = {NT01_BATTMGR_OP_BATT_GET, 20u},
    [NbTimeToEmpty]   = {NT01_BATTMGR_OP_BATT_GET, 21u},
    [NbUsbOnline]     = {NT01_BATTMGR_OP_USB_GET, 0u},
    [NbUsbVoltage]    = {NT01_BATTMGR_OP_USB_GET, 1u},
    [NbUsbCurrent]    = {NT01_BATTMGR_OP_USB_GET, 3u},
    [NbUsbMax]        = {NT01_BATTMGR_OP_USB_GET, 4u},
    [NbUsbLimit]      = {NT01_BATTMGR_OP_USB_GET, 5u},
    [NbUsbType]       = {NT01_BATTMGR_OP_USB_GET, 6u},
};

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void write_hdr(uint8_t *out, uint32_t op) {
    put32(out, NT01_BATTMGR_OWNER);
    put32(out + 4, NT01_BATTMGR_TYPE_REQ);
    put32(out + 8, op);
}

void nt01_battmgr_init(Nt01Battmgr *b) {
    uint8_t *raw = (uint8_t *)b;
    for (unsigned i = 0u; i < sizeof(*b); ++i) raw[i] = 0u;
    b->cursor = NO_CYCLE;
    b->last_usb_online = -1;
}

uint32_t nt01_battmgr_enable_request(uint8_t out[NT01_BATTMGR_ENABLE_BYTES]) {
    write_hdr(out, NT01_BATTMGR_OP_REQ_NOTIFY);
    put32(out + 12, 0u);
    put32(out + 16, 0u);
    put32(out + 20, 0u);
    put32(out + 24, 0u);
    return NT01_BATTMGR_ENABLE_BYTES;
}

void nt01_battmgr_refresh(Nt01Battmgr *b) {
    if (b->cursor != NO_CYCLE) {
        b->refresh_wanted = 1u;
        return;
    }
    b->cursor = 0u;
    b->refresh_wanted = 0u;
}

uint32_t nt01_battmgr_next(Nt01Battmgr *b, uint8_t out[NT01_BATTMGR_REQ_BYTES]) {
    if (b->in_flight || b->sdp_in_flight) return 0u;

    /* On standard USB SDP host ports, ask ADSP charger for 900 mA once per attach. */
    const int online = ((b->valid & (1u << NbUsbOnline)) && b->value[NbUsbOnline] == 1);
    const int is_sdp = ((b->valid & (1u << NbUsbType)) && b->value[NbUsbType] == 4);
    const int low_icl = ((b->valid & (1u << NbUsbLimit)) && b->value[NbUsbLimit] > 0 &&
                         (uint32_t)b->value[NbUsbLimit] < NT01_BATTMGR_SDP_LIMIT_UA);
    if (!online) {
        b->sdp_set_done = 0u;
    } else if (is_sdp && low_icl && !b->sdp_set_done) {
        write_hdr(out, NT01_BATTMGR_OP_USB_SET);
        put32(out + 12, 0u);
        put32(out + 16, 5u);
        put32(out + 20, NT01_BATTMGR_SDP_LIMIT_UA);
        b->sdp_in_flight = 1u;
        b->sdp_set_done = 1u;
        return NT01_BATTMGR_REQ_BYTES;
    }

    if (b->cursor == NO_CYCLE || b->cursor >= NbFields) return 0u;
    write_hdr(out, kFields[b->cursor].op);
    put32(out + 12, 0u);
    put32(out + 16, kFields[b->cursor].prop);
    put32(out + 20, 0u);
    b->in_flight = 1u;
    return NT01_BATTMGR_REQ_BYTES;
}

void nt01_battmgr_timeout(Nt01Battmgr *b) {
    if (b->sdp_in_flight) {
        b->sdp_in_flight = 0u;
        b->timeouts += 1u;
        return;
    }
    if (!b->in_flight) return;
    b->in_flight = 0u;
    b->timeouts += 1u;
    if (b->cursor != NO_CYCLE) {
        b->cursor += 1u;
        if (b->cursor >= NbFields) {
            b->cycles_done += 1u;
            b->cursor = b->refresh_wanted ? 0u : NO_CYCLE;
            b->refresh_wanted = 0u;
        }
    }
}

int nt01_battmgr_receive(Nt01Battmgr *b, const uint8_t *data, uint32_t length) {
    if (!data || length < 12u) return NbIgnored;
    const uint32_t owner = le32(data);
    const uint32_t type = le32(data + 4);
    const uint32_t op = le32(data + 8);
    if (owner == NT01_UCSI_OWNER) { b->ucsi_rx += 1u; return NbUcsi; }
    if (owner == NT01_ALTMODE_OWNER) { b->altmode_rx += 1u; return NbAltmode; }
    if (owner != NT01_BATTMGR_OWNER) return NbIgnored;

    if (type == NT01_BATTMGR_TYPE_NOTIFY || op == NT01_BATTMGR_OP_NOTIFY) {
        b->notifications += 1u;
        nt01_battmgr_refresh(b);
        return NbNotified;
    }
    if (op == NT01_BATTMGR_OP_REQ_NOTIFY) {
        b->enabled = 1u;
        return NbEnabled;
    }
    if (op == NT01_BATTMGR_OP_USB_SET) {
        b->sdp_in_flight = 0u;
        b->responses += 1u;
        return NbAnswer;
    }
    if ((op == NT01_BATTMGR_OP_BATT_GET || op == NT01_BATTMGR_OP_USB_GET) && length >= 24u) {
        const uint32_t prop = le32(data + 12);
        const int32_t val = (int32_t)le32(data + 16);
        const int32_t rc = (int32_t)le32(data + 20);
        b->in_flight = 0u;
        if (rc == 0) {
            for (unsigned i = 0u; i < NbFields; ++i) {
                if (kFields[i].op == op && kFields[i].prop == prop) {
                    b->value[i] = val;
                    b->valid |= 1u << i;
                    break;
                }
            }
            b->responses += 1u;
        } else {
            b->errors += 1u;
        }
        if (b->cursor != NO_CYCLE) {
            b->cursor += 1u;
            if (b->cursor >= NbFields) {
                b->cycles_done += 1u;
                b->cursor = b->refresh_wanted ? 0u : NO_CYCLE;
                b->refresh_wanted = 0u;
                return NbCycleDone;
            }
        }
        return NbAnswer;
    }
    return NbIgnored;
}

void nt01_battmgr_snapshot(const Nt01Battmgr *b, Nt01BatterySnapshot *s) {
    uint8_t *raw = (uint8_t *)s;
    for (unsigned i = 0u; i < sizeof(*s); ++i) raw[i] = 0u;
    s->time_to_full_min = -1;
    s->time_to_empty_min = -1;

    s->present = (b->valid & (1u << NbPresent)) ? (b->value[NbPresent] != 0) : 1;
    s->external_known = (b->valid & (1u << NbUsbOnline)) != 0u;
    s->external = s->external_known ? (b->value[NbUsbOnline] == 1) : 0;
    s->status = (b->valid & (1u << NbStatus)) ? b->value[NbStatus] : 0;
    s->fully_charged = (s->status == 4);
    s->charging = (s->external && s->status == 1);

    if (b->valid & (1u << NbCapacity)) {
        int pct = (b->value[NbCapacity] + 50) / 100;
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        s->percent = pct;
        s->charge_known = 1;
    }
    if (b->valid & (1u << NbVoltage)) s->voltage_mv = b->value[NbVoltage] / 1000;
    if (b->valid & (1u << NbCurrent)) {
        const int raw_ma = b->value[NbCurrent] / 1000;
        int ma = raw_ma;
        if (s->status == 1 && ma < 0) ma = -ma;
        else if (s->status == 2 && ma > 0) ma = -ma;
        s->raw_current_ma = raw_ma;
        s->current_ma = ma;
    }
    if (b->valid & (1u << NbTemperature)) {
        const int t = b->value[NbTemperature];
        if (t >= -4000 && t <= 12000) {
            s->temperature_dc = t;
            s->temp_valid = 1;
        }
    }
    if (b->valid & (1u << NbChargeCounter)) s->raw_mah = b->value[NbChargeCounter] / 1000;
    if (b->valid & (1u << NbFull)) s->full_mah = b->value[NbFull] / 1000;
    if (b->valid & (1u << NbDesign)) s->design_mah = b->value[NbDesign] / 1000;
    if (b->valid & (1u << NbCycles)) s->cycles = b->value[NbCycles];
    if ((b->valid & (1u << NbTimeToFull)) && b->value[NbTimeToFull] > 0) {
        s->time_to_full_min = b->value[NbTimeToFull] / 60;
    }
    if ((b->valid & (1u << NbTimeToEmpty)) && b->value[NbTimeToEmpty] > 0) {
        s->time_to_empty_min = b->value[NbTimeToEmpty] / 60;
    }
    if (b->valid & (1u << NbUsbVoltage)) s->usb_mv = b->value[NbUsbVoltage] / 1000;
    if (b->valid & (1u << NbUsbCurrent)) s->usb_ma = b->value[NbUsbCurrent] / 1000;
    if (b->valid & (1u << NbUsbLimit)) s->usb_limit_ma = b->value[NbUsbLimit] / 1000;
    if (b->valid & (1u << NbUsbType)) s->usb_type = b->value[NbUsbType];
}
