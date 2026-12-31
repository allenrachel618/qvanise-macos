/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* nubia Pad Pro (NT01) Novatek SPI0 touch controller board constants & pure helpers.
 * Measured read-only on live NT01 hardware:
 *   spi0.0 novatek,NVT-ts-spi (NVTCapacitiveTouchScreen + NVTCapacitivePen)
 *   parent ac0000.qcom,qupv3_1_geni_se / a90000.spi, SPI 357 (0x165), SID 0xa3
 *   TLMM GPIO tile 0x0f100000, novatek,irq-gpio = 162 (0xa2), max clock 9.6 MHz, grid 38x60
 */
#ifndef NT01_TOUCH_BOARD_H
#define NT01_TOUCH_BOARD_H

#include <stdint.h>
#include "Nt01Hardware.h"

#define NT01_TB_QUP_WRAPPER_BASE     NT01_QUP1_WRAP_BASE
#define NT01_TB_SE_BASE              NT01_TOUCH_SPI_BASE
#define NT01_TB_SE_SIZE              NT01_TOUCH_SPI_SIZE
#define NT01_TB_QUP_SMMU_SID         NT01_TOUCH_SMMU_SID
#define NT01_TB_APPS_SMMU_BASE       NT01_APPS_SMMU_BASE
#define NT01_TB_GCC_BASE             NT01_GCC_BASE
#define NT01_TB_TLMM_BASE            NT01_TLMM_BASE
#define NT01_TB_GPIO_STRIDE          0x1000u
#define NT01_TB_GPIO_IRQ             NT01_TOUCH_IRQ_GPIO
#define NT01_TB_SPI_IRQ              NT01_TOUCH_SPI_NUM
#define NT01_TB_SPI_MAX_HZ           NT01_TOUCH_SPI_MAX_HZ
#define NT01_TB_X_NUM                NT01_TOUCH_X_NUM
#define NT01_TB_Y_NUM                NT01_TOUCH_Y_NUM
#define NT01_TB_PANEL_WIDTH          NT01_PANEL_WIDTH
#define NT01_TB_PANEL_HEIGHT         NT01_PANEL_HEIGHT
#define NT01_TB_MAX_SLOTS            10u

static inline uint32_t nt01_tb_tlmm_ctl(unsigned gpio) { return (uint32_t)gpio * NT01_TB_GPIO_STRIDE; }
static inline uint32_t nt01_tb_tlmm_io(unsigned gpio) { return (uint32_t)gpio * NT01_TB_GPIO_STRIDE + 4u; }

static inline uint64_t nt01_tb_src_hz(unsigned sel) {
    return sel == 0u ? 19200000ULL : sel == 1u ? 600000000ULL : sel == 6u ? 300000000ULL : 0ULL;
}

static inline uint64_t nt01_tb_calc_rate(uint64_t prate, uint32_t m, uint32_t n, unsigned mode, unsigned hid) {
    if (hid) {
        prate *= 2ULL;
        prate /= (uint64_t)(hid + 1u);
    }
    if (mode && n) {
        prate *= m;
        prate /= n;
    }
    return prate;
}

struct nt01_tb_clock_choice {
    unsigned level;
    unsigned div;
    uint64_t sclk_hz;
    uint64_t actual_hz;
};

static inline int nt01_tb_choose_clock(const uint64_t *levels, unsigned count, unsigned os,
                                       unsigned target, struct nt01_tb_clock_choice *out) {
    if (!levels || !out || !os || !target) return -1;
    int found = 0;
    for (unsigned i = 0; i < count; ++i) {
        const uint64_t f = levels[i];
        if (!f) continue;
        uint64_t d = (f + (uint64_t)os * target - 1ULL) / ((uint64_t)os * target);
        if (d < 1ULL) d = 1ULL;
        if (d > 0xfffULL) continue;
        const uint64_t actual = f / ((uint64_t)os * d);
        if (actual > target) continue;
        if (!found || actual > out->actual_hz || (actual == out->actual_hz && d < out->div)) {
            out->level = i;
            out->div = (unsigned)d;
            out->sclk_hz = f;
            out->actual_hz = actual;
            found = 1;
        }
    }
    return found ? 0 : -1;
}

#endif  /* NT01_TOUCH_BOARD_H */
