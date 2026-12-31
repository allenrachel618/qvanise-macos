// SPDX-License-Identifier: BSD-2-Clause-Patent
// Power-mode and thermal-envelope policy helpers for NT01 (SM8650-AB, 2+3+2+1 cores).
// Mirrors macOS LowPowerMode/HighPowerMode (pmset powermode) and live NT01 DTB MPIDR mapping.
#ifndef NT01_POWER_POLICY_H
#define NT01_POWER_POLICY_H

#include <stdint.h>

namespace Nt01Power {
enum Mode : int {
    Balanced = 0,
    Saver = 1,
    Performance = 2,
};

struct Policy {
    unsigned cpuFloorKHz[4];  // indexed by EPSS domain (d0=A520, d1=A720-low, d2=X4, d3=A720-high)
    unsigned l3FloorKHz;
    unsigned interactionMs;
    unsigned idleCpuMs;
};

constexpr Policy kPolicies[] = {
    // Balanced (0)
    {{1459200u, 1920000u, 2169600u, 1920000u}, 1344000u, 300u, 16u},
    // Saver (1)
    {{ 998400u, 1344000u, 1555200u, 1344000u},  960000u, 120u, 16u},
    // Performance (2)
    {{1459200u, 2112000u, 2419200u, 2112000u}, 1536000u, 400u,  8u},
};

constexpr unsigned kSaverCapKHz[4] = {1689600u, 2112000u, 2419200u, 2112000u};
constexpr unsigned kWarmCapKHz[4]  = {1900800u, 2649600u, 2956800u, 2649600u};
constexpr unsigned kHotCapKHz[4]   = {1689600u, 2323200u, 2553600u, 2323200u};

struct ThermalEnvelope {
    int32_t cpuWarmDc;   // deci-degrees C -> kWarmCapKHz
    int32_t cpuHotDc;    // deci-degrees C -> kHotCapKHz
    int32_t emergencyDc; // hard clamp (93.5 C)
};

constexpr ThermalEnvelope kThermalEnvelopes[] = {
    // Balanced (0)
    {880, 920, 935},
    // Saver (1)
    {820, 870, 935},
    // Performance (2)
    {890, 930, 935},
};

constexpr bool valid(int mode) {
    return mode >= Balanced && mode <= Performance;
}

constexpr const ThermalEnvelope &thermalEnvelope(int mode) {
    return kThermalEnvelopes[valid(mode) ? mode : Balanced];
}

// Verified from NT01 DTB (/cpus/cpu@* qcom,freq-domain):
//   0x000, 0x100 -> d0 (0x17d91000, 2x Cortex-A520)
//   0x200..0x400 -> d3 (0x17d94000, 3x Cortex-A720-high)
//   0x500, 0x600 -> d1 (0x17d92000, 2x Cortex-A720-low)
//   0x700        -> d2 (0x17d93000, 1x Cortex-X4 Prime)
constexpr int sm8650DomainForMpidr(uint32_t mpidr) {
    const unsigned core = (mpidr >> 8u) & 0xffu;
    if (core <= 1u) return 0;
    if (core <= 4u) return 3;
    if (core <= 6u) return 1;
    if (core == 7u) return 2;
    return -1;
}

constexpr unsigned kCpuQuietPm = 250u;
constexpr unsigned kCpuTopPm = 720u;
constexpr unsigned kCpuQuietFastTicks = 16u;

struct CpuDomainActivity {
    unsigned quietTicks;

    unsigned update(int mode, unsigned domain, uint64_t busyPm, bool hotDomain, bool cooling) {
        const bool wasQuiet = quietTicks >= kCpuQuietFastTicks;
        if (busyPm < kCpuQuietPm) {
            if (!wasQuiet) ++quietTicks;
            return 0u;
        }
        quietTicks = 0u;
        if (!wasQuiet || !domain || !hotDomain || cooling || mode == Saver || busyPm >= kCpuTopPm) {
            return 0u;
        }
        return kPolicies[mode].cpuFloorKHz[domain];
    }
};

struct SustainedLoad {
    unsigned ticks[4];

    bool update(const uint64_t busy[4]) {
        bool hot = false;
        for (unsigned d = 1u; d < 4u; ++d) {
            if (busy[d] < 800u) ticks[d] = 0u;
            else if (ticks[d] < 6u) ++ticks[d];
            hot |= (ticks[d] == 6u);
        }
        return hot;
    }
};
}  // namespace Nt01Power

#endif  // NT01_POWER_POLICY_H
