// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure SPMI PMIC Arbiter v7 helpers for NT01 (no BootResetCore dependency).
#ifndef NT01_SPMI_H
#define NT01_SPMI_H

#include <stdint.h>

enum {
    NT01_SPMI_V7_MIN         = 0x70000000u,
    NT01_SPMI_V8_MIN         = 0x80000000u,
    NT01_SPMI_FEATURES       = 0x0004u,
    NT01_SPMI_APIDS_MASK     = 0x07ffu,
    NT01_SPMI_APID_MAP       = 0x2000u,
    NT01_SPMI_CNFG_OWNER     = 0x0000u,
    NT01_SPMI_OBS_EE_STRIDE  = 0x8000u,
    NT01_SPMI_OBS_STRIDE     = 0x0020u,
    NT01_SPMI_CHNL_STRIDE    = 0x1000u,
    NT01_SPMI_CMD            = 0x0000u,
    NT01_SPMI_STATUS         = 0x0008u,
    NT01_SPMI_WDATA0         = 0x0010u,
    NT01_SPMI_RDATA0         = 0x0018u,
    NT01_SPMI_OP_EXT_WRITEL  = 0u,
    NT01_SPMI_OP_EXT_READL   = 1u,
    NT01_SPMI_STATUS_DONE    = 1u << 0,
    NT01_SPMI_STATUS_ERRORS  = 0x0eu,
    NT01_SPMI_POLLS          = 100000u,
};

struct nt01_spmi_arb {
    volatile uint32_t *core;
    volatile uint32_t *cnfg;
    uint8_t ee;
};

static inline uint32_t nt01_spmi_cmd(uint8_t op, uint8_t reg, uint8_t bc) {
    return ((uint32_t)op << 27) | ((uint32_t)reg << 4) | (bc & 7u);
}

static inline int nt01_spmi_wait(volatile uint32_t *ch) {
    for (unsigned i = 0; i < NT01_SPMI_POLLS; ++i) {
        const uint32_t s = ch[NT01_SPMI_STATUS / 4u];
        if (s & NT01_SPMI_STATUS_DONE) return (s & NT01_SPMI_STATUS_ERRORS) ? 2 : 0;
    }
    return 1;
}

static inline int nt01_spmi_read8(volatile uint32_t *obs, const struct nt01_spmi_arb *a,
                                  int apid, uint8_t reg, uint8_t *out) {
    volatile uint32_t *ch = obs + (NT01_SPMI_OBS_EE_STRIDE * (uint32_t)a->ee +
                                   NT01_SPMI_OBS_STRIDE * (uint32_t)apid) / 4u;
    ch[NT01_SPMI_CMD / 4u] = nt01_spmi_cmd(NT01_SPMI_OP_EXT_READL, reg, 0u);
    __asm__ volatile("dsb sy" ::: "memory");
    const int rc = nt01_spmi_wait(ch);
    if (rc) return rc;
    *out = (uint8_t)ch[NT01_SPMI_RDATA0 / 4u];
    return 0;
}

static inline int nt01_spmi_write8(volatile uint32_t *chn, int apid, uint8_t reg, uint8_t val) {
    volatile uint32_t *ch = chn + (NT01_SPMI_CHNL_STRIDE * (uint32_t)apid) / 4u;
    ch[NT01_SPMI_WDATA0 / 4u] = val;
    __asm__ volatile("dsb sy" ::: "memory");
    ch[NT01_SPMI_CMD / 4u] = nt01_spmi_cmd(NT01_SPMI_OP_EXT_WRITEL, reg, 0u);
    __asm__ volatile("dsb sy" ::: "memory");
    return nt01_spmi_wait(ch);
}

#endif  // NT01_SPMI_H
