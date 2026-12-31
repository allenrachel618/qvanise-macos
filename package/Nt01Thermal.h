// SPDX-License-Identifier: BSD-2-Clause-Patent
// Read-only SM8650 TSENS v2 temperature decoding matching live NT01 DTB /thermal-zones.
// Note SM8650 TM bases (0x0c228000..0x0c22a000) differ from SM8550 (0x0c271000..0x0c273000).
#ifndef NT01_THERMAL_H
#define NT01_THERMAL_H

#include <stdint.h>
#include "Nt01Hardware.h"

enum {
    NT01_TSENS_TM_STATUS = 0xa0u,
    NT01_TSENS_TEMP_MASK = 0xfffu,
    NT01_TSENS_VALID_BIT = 1u << 21,
    NT01_TSENS_SROT_VERSION = 0x00u,
    NT01_TSENS_SROT_CTRL = 0x04u,
    NT01_TSENS_CTRL_ENABLE = 1u << 0,
    NT01_TSENS_CTRL_SENSOR_SHIFT = 3u,
    NT01_TSENS_READ_TRIES = 3u,
};

#define NT01_TEMP_NONE_DC (-32768)

enum Nt01ThermalGroup {
    NT01_TG_CPU_D0 = 0,  // cpu0-1 (A520):      tsens1[4..5]
    NT01_TG_CPU_D1 = 1,  // cpu5-6 (A720-low):  tsens0[11..14]
    NT01_TG_CPU_D2 = 2,  // cpu7   (Cortex-X4): tsens1[1..3]
    NT01_TG_CPU_D3 = 3,  // cpu2-4 (A720-high): tsens0[5..10]
    NT01_TG_GPU = 4,     // gpuss-0..7:         tsens2[1..8]
    NT01_TG_DDR = 5,     // ddr:                tsens1[13]
    NT01_TG_VIDEO = 6,   // video:              tsens1[12]
    NT01_TG_NSP = 7,     // nsphvx/nsphmx:      tsens1[6..11]
    NT01_TG_OTHER = 8,
    NT01_TG_COUNT = 9,
};

static inline int32_t nt01_tsens_status_deci_c(uint32_t status) {
    const uint32_t field = status & NT01_TSENS_TEMP_MASK;
    return (field & 0x800u) ? (static_cast<int32_t>(field) - 0x1000) : static_cast<int32_t>(field);
}

static inline int nt01_tsens_pick_deci_c(const uint32_t *status, unsigned reads, int32_t *outDc) {
    for (unsigned i = 0; i < reads; ++i) {
        if (status[i] & NT01_TSENS_VALID_BIT) {
            *outDc = nt01_tsens_status_deci_c(status[i]);
            return 1;
        }
    }
    for (unsigned i = 1; i < reads; ++i) {
        if ((status[i] & NT01_TSENS_TEMP_MASK) == (status[i - 1] & NT01_TSENS_TEMP_MASK)) {
            *outDc = nt01_tsens_status_deci_c(status[i]);
            return 1;
        }
    }
    return 0;
}

static inline int nt01_tsens_sensor_enabled(uint32_t ctrl, unsigned sensor) {
    return (ctrl & NT01_TSENS_CTRL_ENABLE) && ((ctrl >> (NT01_TSENS_CTRL_SENSOR_SHIFT + sensor)) & 1u);
}

static inline uint8_t nt01_tsens_group(unsigned ctrl, unsigned sensor) {
    if (ctrl == 0u) {
        if (sensor >= 5u && sensor <= 10u) return NT01_TG_CPU_D3;
        if (sensor >= 11u && sensor <= 14u) return NT01_TG_CPU_D1;
        return NT01_TG_OTHER;
    }
    if (ctrl == 1u) {
        if (sensor >= 1u && sensor <= 3u) return NT01_TG_CPU_D2;
        if (sensor >= 4u && sensor <= 5u) return NT01_TG_CPU_D0;
        if (sensor >= 6u && sensor <= 11u) return NT01_TG_NSP;
        if (sensor == 12u) return NT01_TG_VIDEO;
        if (sensor == 13u) return NT01_TG_DDR;
        return NT01_TG_OTHER;
    }
    if (ctrl == 2u) {
        if (sensor >= 1u && sensor <= 8u) return NT01_TG_GPU;
        return NT01_TG_OTHER;
    }
    return NT01_TG_OTHER;
}

#endif  // NT01_THERMAL_H
