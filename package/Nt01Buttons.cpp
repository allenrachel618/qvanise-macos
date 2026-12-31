// SPDX-License-Identifier: BSD-2-Clause-Patent
// Physical buttons driver for NT01 (boot argument buttons=1):
//   - PMK8550 PON (SPMI PPID 0x013): bit 7 Power, bit 6 Volume Down (RESIN)
//   - PM8550 GPIO6 (SPMI PPID 0x18d): bit 0 Volume Up (active low)
//   - TLMM 0x0f100000: slide switch GPIO 182 (0xb6), dock key GPIO 0 (read-only sampled)
// Uses 50 ms read-only SPMI arbiter v7 observer polling (matching UniXNU-caihong) so shared
// PMIC periph_irq / PDC pin 1 / GIC SPI 481 can never storm or starve CPU 0.
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOService.h>
#include <kern/thread.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include "Nt01Hardware.h"
#include "Nt01Spmi.h"

extern "C" {
volatile int32_t native_buttons_stats[10];
volatile uint32_t nt01_gpio_keys_state[2];
extern volatile uint32_t native_legacy_stage;
extern volatile uint32_t native_legacy_transfer_calls;
bool nt01_display_is_asleep(void);
void nt01_display_sleep_request(bool sleep);
extern volatile uint32_t nt01_diag_overlay_enabled;
void nt01_diag_overlay_toggle(void);
void nt01_diag_overlay_refresh_static(void);
void nt01_interaction_hint(uint64_t now);
}

namespace {
constexpr uint8_t kPowerBit = 1u << 7;
constexpr uint8_t kResinBit = 1u << 6;
constexpr uint8_t kVolUpBit = 1u << 0;
constexpr uint8_t kRtSts = 0x10u;

constexpr uint32_t kReportPower = 1u << 1;
constexpr uint32_t kReportVolUp = 1u << 2;
constexpr uint32_t kReportVolDown = 1u << 3;

struct Window {
    IOMemoryMap *map;
    volatile uint32_t *va;
};

Window gCore, gCnfg, gObs, gTlmm;
nt01_spmi_arb gArb;
int gPon = -1, gVolUp = -1;
uint32_t gApids;
void (*volatile gSink)(void *, uint32_t);
void *volatile gSinkCtx;

bool mapWindow(Window &w, uint64_t base, uint64_t size, bool writable) {
    IODeviceMemory *mem = IODeviceMemory::withRange(base, size);
    w.map = mem ? mem->map(kIOMapAnywhere | kIOMapInhibitCache | (writable ? 0 : kIOMapReadOnly)) : nullptr;
    if (mem) mem->release();
    w.va = w.map ? reinterpret_cast<volatile uint32_t *>(w.map->getVirtualAddress()) : nullptr;
    return w.va != nullptr;
}

void fail(int step, int err) {
    native_buttons_stats[8] = err;
    native_buttons_stats[0] = -step;
}

int findApid(uint32_t ppid) {
    int fallback = -1;
    for (uint32_t i = 0; i < gApids; ++i) {
        const uint32_t m = gCore.va[(NT01_SPMI_APID_MAP + 4u * i) / 4u];
        if (!m || ((m >> 8u) & 0xfffu) != ppid) continue;
        if (fallback < 0) fallback = static_cast<int>(i);
        const bool irqOwner = ((m >> 24u) & 1u) != 0u;
        if (irqOwner && (gCnfg.va[(NT01_SPMI_CNFG_OWNER + 4u * i) / 4u] & 7u) == gArb.ee) {
            return static_cast<int>(i);
        }
    }
    return fallback;
}

uint32_t sampleButtons(uint8_t *outPon) {
    uint8_t pon = 0u, gpio = 0xffu;
    uint32_t mask = 0u;
    if (outPon) *outPon = 0u;
    if (!nt01_spmi_read8(gObs.va, &gArb, gPon, kRtSts, &pon)) {
        if (outPon) *outPon = pon;
        if (pon & kPowerBit) mask |= kReportPower;
        if (pon & kResinBit) mask |= kReportVolDown;
    } else {
        native_buttons_stats[9] = native_buttons_stats[9] + 1;
    }
    if (gVolUp >= 0) {
        if (!nt01_spmi_read8(gObs.va, &gArb, gVolUp, kRtSts, &gpio)) {
            if (!(gpio & kVolUpBit)) mask |= kReportVolUp;
        } else {
            native_buttons_stats[9] = native_buttons_stats[9] + 1;
        }
    }
    if (gTlmm.va) {
        nt01_gpio_keys_state[0] = gTlmm.va[(NT01_GPIO_SLIDE * 0x1000u + 4u) / 4u] & 1u;
        nt01_gpio_keys_state[1] = gTlmm.va[(NT01_GPIO_DOCK * 0x1000u + 4u) / 4u] & 1u;
    }
    return mask;
}

bool setup() {
    gArb.ee = 0u;
    if (!mapWindow(gCore, NT01_SPMI_CORE_BASE, 0x3000ULL, false) ||
        !mapWindow(gCnfg, NT01_SPMI_CNFG_BASE, 0x4000ULL, false)) {
        fail(1, -12);
        return false;
    }
    (void)mapWindow(gTlmm, NT01_TLMM_BASE, 0x00100000ULL, false);
    gArb.core = gCore.va;
    gArb.cnfg = gCnfg.va;
    const uint32_t ver = gCore.va[0];
    gApids = gCore.va[NT01_SPMI_FEATURES / 4u] & NT01_SPMI_APIDS_MASK;
    if (ver < NT01_SPMI_V7_MIN || ver >= NT01_SPMI_V8_MIN || !gApids || gApids > 1024u) {
        fail(2, static_cast<int>(ver));
        return false;
    }
    const uint64_t obsBytes = ((static_cast<uint64_t>(NT01_SPMI_OBS_STRIDE) * gApids) + 0xfffULL) & ~0xfffULL;
    if (!mapWindow(gObs, NT01_SPMI_OBSRVR_BASE, obsBytes, true)) {
        fail(3, -12);
        return false;
    }
    gPon = findApid(NT01_PMIC_PON_PPID);
    gVolUp = findApid(NT01_PMIC_VOLUP_PPID);
    native_buttons_stats[4] = gPon;
    native_buttons_stats[5] = gVolUp;
    if (gPon < 0) {
        fail(4, -2);
        return false;
    }
    native_buttons_stats[0] = 3;
    IOLog("NT01 Buttons: polling observer (pon=%d volup=%d)\n", gPon, gVolUp);
    return true;
}

void buttonsThread(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "nt01-buttons");
    IOSleep(1500);
    if (!setup()) {
        thread_terminate(current_thread());
        return;
    }
    uint32_t lastMask = 0u;
    uint32_t lastVolMask = 0u;
    unsigned pwrReleaseStreak = 0u;
    unsigned pwrPressStreak = 0u;
    bool pwrArmed = false;
    unsigned comboTicks = 0u;
    bool comboFired = false;
    for (;;) {
        uint8_t rawPon = 0u;
        const uint32_t mask = sampleButtons(&rawPon);
        native_buttons_stats[1] = native_buttons_stats[1] + 1;
        const int pwrDown = ((mask & kReportPower) != 0u) ? 1 : 0;
        const bool displayReady =
            (__atomic_load_n(&native_legacy_stage, __ATOMIC_ACQUIRE) >= 10u) &&
            (__atomic_load_n(&native_legacy_transfer_calls, __ATOMIC_ACQUIRE) > 0u);
        if (!displayReady) {
            pwrReleaseStreak = 0u;
            pwrPressStreak = 0u;
            pwrArmed = false;
        } else if (!pwrDown) {
            pwrPressStreak = 0u;
            if (pwrReleaseStreak < 4u) ++pwrReleaseStreak;
            if (pwrReleaseStreak >= 4u) pwrArmed = true;
        } else {
            pwrReleaseStreak = 0u;
            if (pwrArmed && !(mask & (kReportVolUp | kReportVolDown))) {
                if (++pwrPressStreak >= 2u) {
                    pwrArmed = false;
                    pwrPressStreak = 0u;
                    native_buttons_stats[6] = native_buttons_stats[6] + 1;
                    native_buttons_stats[7] = static_cast<int32_t>(rawPon);
                    nt01_display_sleep_request(!nt01_display_is_asleep());
                }
            } else if ((mask & (kReportVolUp | kReportVolDown)) != 0u) {
                pwrPressStreak = 0u;
            }
        }

        const bool bothVol = (mask & (kReportVolUp | kReportVolDown)) == (kReportVolUp | kReportVolDown) &&
                             !(mask & kReportPower);
        if (bothVol) {
            if (comboTicks < 36u) comboTicks++;
            if (comboTicks == 36u && !comboFired) {
                comboFired = true;
                nt01_diag_overlay_toggle();
                if (__atomic_load_n(&nt01_diag_overlay_enabled, __ATOMIC_ACQUIRE) != 0u) {
                    nt01_diag_overlay_refresh_static();
                }
            }
        } else if (!(mask & (kReportVolUp | kReportVolDown))) {
            comboTicks = 0u;
            comboFired = false;
        }

        if (mask != lastMask) {
            lastMask = mask;
            native_buttons_stats[3] = static_cast<int32_t>(mask);
            if (mask != 0u) nt01_interaction_hint(mach_absolute_time());
        }

        const uint32_t volMask = bothVol ? 0u : (mask & (kReportVolUp | kReportVolDown));
        if (volMask != lastVolMask) {
            lastVolMask = volMask;
            void (*sink)(void *, uint32_t) = __atomic_load_n(&gSink, __ATOMIC_ACQUIRE);
            if (sink) {
                sink(gSinkCtx, volMask);
                native_buttons_stats[2] = native_buttons_stats[2] + 1;
            }
        }

        if ((static_cast<uint32_t>(native_buttons_stats[1]) % 20u) == 0u &&
            __atomic_load_n(&nt01_diag_overlay_enabled, __ATOMIC_ACQUIRE) != 0u) {
            nt01_diag_overlay_refresh_static();
        }
        IOSleep(25);
    }
}
}  // namespace

extern "C" void native_buttons_set_sink(void (*sink)(void *, uint32_t), void *ctx) {
    gSinkCtx = ctx;
    __atomic_store_n(&gSink, sink, __ATOMIC_RELEASE);
}

extern "C" void nt01_buttons_probe(void) {
    unsigned enabled = 0u;
    if (!PE_parse_boot_argn("buttons", &enabled, sizeof(enabled)) || enabled != 1u || native_buttons_stats[0]) {
        return;
    }
    native_buttons_stats[0] = 1;
    thread_t thread = nullptr;
    if (kernel_thread_start(buttonsThread, nullptr, &thread) == KERN_SUCCESS) thread_deallocate(thread);
    else fail(7, -12);
}
