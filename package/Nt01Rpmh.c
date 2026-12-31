/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "Nt01Rpmh.h"

static uint16_t le16(const uint8_t *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)le16(p) | ((uint32_t)le16(p + 2) << 16);
}

static int fits(size_t at, size_t length, size_t size) {
    return at <= size && length <= size - at;
}

int qcom_cmd_db_find(const uint8_t *db, size_t bytes, const char *name, QcomRpmhResource *out) {
    if (!db || !name || !out) return QcomRpmhArgument;
    if (bytes < 144u || le32(db + 4u) != QCOM_CMD_DB_MAGIC) return QcomRpmhNoDb;
    char id[8] = {0};
    for (unsigned i = 0; i < 8u && name[i]; ++i) id[i] = name[i];
    for (unsigned s = 0; s < 8u; ++s) {
        const uint8_t *slave = db + 8u + 16u * s;
        if (!le16(slave)) break;
        const size_t heads = 144u + le16(slave + 2u);
        const size_t data = 144u + le16(slave + 4u);
        const size_t count = le16(slave + 6u);
        if (!fits(heads, count * 24u, bytes)) return QcomRpmhCorrupt;
        for (size_t e = 0; e < count; ++e) {
            const uint8_t *entry = db + heads + 24u * e;
            unsigned same = 1u;
            for (unsigned i = 0; i < 8u && same; ++i) same = (entry[i] == (uint8_t)id[i]);
            if (!same) continue;
            QcomRpmhResource r = {0};
            r.address = le32(entry + 16u);
            const size_t length = le16(entry + 20u);
            const size_t at = data + le16(entry + 22u);
            if (!r.address || !fits(at, length, bytes)) return QcomRpmhCorrupt;
            for (size_t l = 0; l + 1u < length && r.level_count < QCOM_RPMH_MAX_LEVELS; l += 2u) {
                const uint16_t level = le16(db + at + l);
                if (r.level_count && !level) break;
                r.levels[r.level_count++] = level;
            }
            *out = r;
            return QcomRpmhOk;
        }
    }
    return QcomRpmhMissing;
}

int nt01_cmd_db_find_bcm(const uint8_t *db, size_t bytes, const char *name,
                         int need_unit_width, Nt01CmdDbBcm *out) {
    if (!db || !name || !out) return QcomRpmhArgument;
    out->address = 0u;
    out->unit = 0u;
    out->width = 0u;
    out->vcd = 0u;
    out->valid = 0u;
    if (bytes < 144u || le32(db + 4u) != QCOM_CMD_DB_MAGIC) return QcomRpmhNoDb;
    uint8_t id[8] = {0};
    for (unsigned i = 0; i < 8u && name[i]; ++i) id[i] = (uint8_t)name[i];
    for (unsigned s = 0; s < 8u; ++s) {
        const uint8_t *slv = db + 8u + 16u * s;
        const uint16_t slv_id = le16(slv);
        if (!slv_id) break;
        if (slv_id != 5u) continue;
        const size_t heads = 144u + le16(slv + 2u);
        const size_t data = 144u + le16(slv + 4u);
        const size_t cnt = le16(slv + 6u);
        if (!fits(heads, cnt * 24u, bytes)) return QcomRpmhCorrupt;
        for (size_t e = 0; e < cnt; ++e) {
            const uint8_t *ent = db + heads + 24u * e;
            unsigned same = 1u;
            for (unsigned i = 0; i < 8u && same; ++i) same = (ent[i] == id[i]);
            if (!same) continue;
            const uint32_t addr = le32(ent + 16u);
            const size_t aux_len = le16(ent + 20u);
            const size_t aux_off = data + le16(ent + 22u);
            if (!addr || (addr & 3u) || aux_len != 8u || !fits(aux_off, aux_len, bytes)) {
                return QcomRpmhCorrupt;
            }
            const uint8_t *aux = db + aux_off;
            const uint32_t unit = le32(aux);
            const uint16_t width = le16(aux + 4u);
            const uint8_t vcd = aux[6u];
            if (need_unit_width && (!unit || !width)) return QcomRpmhCorrupt;
            out->address = addr;
            out->unit = unit;
            out->width = width;
            out->vcd = vcd;
            out->valid = 1u;
            return QcomRpmhOk;
        }
    }
    return QcomRpmhMissing;
}

int qcom_rpmh_level_index(const QcomRpmhResource *r, uint32_t level, uint32_t *index) {
    if (!r->level_count) return QcomRpmhNoLevel;
    if (!level) {
        *index = 0u;
        return QcomRpmhOk;
    }
    for (unsigned i = 0; i < r->level_count; ++i) {
        if (r->levels[i] >= level) {
            *index = i;
            return QcomRpmhOk;
        }
    }
    *index = r->level_count - 1u;
    return QcomRpmhOk;
}

QcomRscLayout qcom_rsc_layout(uint32_t drv_id) {
    if (((drv_id >> 16) & 0xffu) >= 3u) {
        return (QcomRscLayout){672u, 24u, 0x04u, 0x08u, 0x20u, 0x24u, 0x28u, 0x2cu, 0x34u, 0x38u, 0x3cu};
    }
    return (QcomRscLayout){672u, 20u, 0x04u, 0x08u, 0x10u, 0x14u, 0x18u, 0x1cu, 0x30u, 0x34u, 0x38u};
}

#define NT01_MSGID_WRITE_RESPONSE (8u | (1u << 8) | (1u << 16))
#define NT01_CONTROL_ACTIVE_MODE (1u << 16)
#define NT01_CONTROL_TRIGGER (1u << 24)

unsigned qcom_rpmh_active_request(const QcomRscLayout *l, unsigned tcs,
                                  const uint32_t *addresses, const uint32_t *values,
                                  unsigned count, QcomRpmhWrite *w, unsigned capacity) {
    if (!l || !addresses || !values || !w || !count || count > 4u || capacity < 3u * count + 6u) {
        return 0u;
    }
    const uint32_t base = l->tcs_stride * tcs;
    unsigned n = 0u;
    w[n++] = (QcomRpmhWrite){base + l->control, 0u};
    w[n++] = (QcomRpmhWrite){l->irq_clear, 1u << tcs};
    for (unsigned c = 0; c < count; ++c) {
        const uint32_t cmd = base + l->cmd_stride * c;
        w[n++] = (QcomRpmhWrite){cmd + l->cmd_msgid, NT01_MSGID_WRITE_RESPONSE};
        w[n++] = (QcomRpmhWrite){cmd + l->cmd_addr, addresses[c]};
        w[n++] = (QcomRpmhWrite){cmd + l->cmd_data, values[c]};
    }
    const uint32_t mask = (1u << count) - 1u;
    w[n++] = (QcomRpmhWrite){base + l->wait_for_cmpl, mask};
    w[n++] = (QcomRpmhWrite){base + l->cmd_enable, mask};
    w[n++] = (QcomRpmhWrite){base + l->control, NT01_CONTROL_ACTIVE_MODE};
    w[n++] = (QcomRpmhWrite){base + l->control, NT01_CONTROL_ACTIVE_MODE | NT01_CONTROL_TRIGGER};
    return n;
}

unsigned qcom_rpmh_finish(const QcomRscLayout *l, unsigned tcs,
                          QcomRpmhWrite *w, unsigned capacity) {
    if (!l || !w || capacity < 3u) return 0u;
    const uint32_t base = l->tcs_stride * tcs;
    w[0] = (QcomRpmhWrite){l->irq_clear, 1u << tcs};
    w[1] = (QcomRpmhWrite){base + l->control, 0u};
    w[2] = (QcomRpmhWrite){base + l->cmd_enable, 0u};
    return 3u;
}
