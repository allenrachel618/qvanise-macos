// SPDX-License-Identifier: BSD-2-Clause-Patent
// Link stubs for porting caihong PadDp.cpp (TPG/PHY/AUX/EDID) onto NT01 without
// PadExternalDisplay or DPU resource-manager coupling. All signatures match
// caihong PadDp.cpp / PadDpuPower.h.
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <stdint.h>

// QMP v6 combo PHY USB3/DP COM control (0x088e8000, verified SM8650 offsets).
extern "C" void qcom_qmp_set_dp_mode(bool dpActive, bool fourLane, bool reverse) {
    IODeviceMemory *mem = IODeviceMemory::withRange(0x088e8000ULL, 0x3000);
    if (!mem) return;
    IOMemoryMap *map = mem->map(kIOMapAnywhere | kIOMapInhibitCache);
    mem->release();
    if (!map) return;
    volatile uint8_t *base = reinterpret_cast<volatile uint8_t *>(map->getVirtualAddress());
    auto rd = [&](uint32_t o) -> uint32_t { return *reinterpret_cast<volatile uint32_t *>(base + o); };
    auto wr = [&](uint32_t o, uint32_t v) { *reinterpret_cast<volatile uint32_t *>(base + o) = v; __asm__ volatile("dmb sy" ::: "memory"); };
    wr(0x0008, rd(0x0008) | 1u);                    // COM_POWER_DOWN_CTRL / override enable
    wr(0x0010, (1u << 1) | (reverse ? 1u : 0u));     // COM_TYPEC_CTRL (override | reverse)
    const uint32_t mode = dpActive ? (fourLane ? 2u : 3u) : 1u;
    wr(0x0000, mode);                               // COM_MODE_CTRL
    const uint32_t clr = dpActive ? (fourLane ? 0x3u : 0xfu) : 0xcu;
    wr(0x001c, rd(0x001c) & ~clr);                  // COM_RESET_OVRD
    wr(0x000c, rd(0x000c) & ~3u);                   // COM_SWI_CTRL
    wr(0x0004, rd(0x0004) & ~1u);                   // COM_RESET
    map->release();
}

// DPU resource/power/QoS hooks are only exercised by DPU CTL1 scanout paths, which
// the TPG-only bring-up never enables. Keep them inert so internal GOP scanout is untouched.
extern "C" {
bool opd2404_dpu_power_ref(uint32_t, bool) { return true; }
bool opd2404_dpu_rm_acquire_dp(void) { return true; }
void opd2404_dpu_rm_release_dp(void) {}
void opd2404_dpu_setup_pipe_qos(unsigned, bool, bool, bool, bool) {}

// External WindowServer display hooks disabled for TPG link-validation build.
int opd2404_ext_display_attach(void) { return -95; }
void opd2404_ext_vblank_enable(bool) {}
uint32_t opd2404_ext_vblank_count(void) { return 0; }
void opd2404_ext_display_stats(uint32_t out[12]) { if (out) for (int i = 0; i < 12; ++i) out[i] = 0; }
}
