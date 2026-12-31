// SPDX-License-Identifier: BSD-2-Clause-Patent
// Strictly read-only SM8650 TSENS v2 thermal sampler for NT01.
// Exposes live deci-degree Celsius readings to Nt01CpuFreqProbe and read-only sysctls:
//   kern.nt01_temp_cpu_dc, kern.nt01_temp_gpu_dc, kern.nt01_temp_ddr_dc
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <sys/sysctl.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include "Nt01Thermal.h"

extern "C" {
volatile uint32_t nt01_thermal_samples;
}

namespace {
const uint64_t kTmBase[NT01_TSENS_COUNT] = {
    NT01_TSENS0_TM_BASE,
    NT01_TSENS1_TM_BASE,
    NT01_TSENS2_TM_BASE,
};
const uint64_t kSrotBase[NT01_TSENS_COUNT] = {
    NT01_TSENS0_SROT_BASE,
    NT01_TSENS1_SROT_BASE,
    NT01_TSENS2_SROT_BASE,
};

struct Window {
    IOMemoryMap *map;
    volatile uint32_t *va;
};

Window gTm[NT01_TSENS_COUNT];
Window gSrot[NT01_TSENS_COUNT];
uint32_t gCtrl[NT01_TSENS_COUNT];
int32_t gGroupDc[NT01_TG_COUNT] = {
    NT01_TEMP_NONE_DC, NT01_TEMP_NONE_DC, NT01_TEMP_NONE_DC,
    NT01_TEMP_NONE_DC, NT01_TEMP_NONE_DC, NT01_TEMP_NONE_DC,
    NT01_TEMP_NONE_DC, NT01_TEMP_NONE_DC, NT01_TEMP_NONE_DC,
};
int32_t gCpuMaxDc = NT01_TEMP_NONE_DC;
unsigned gDdrHot = 0u;
unsigned gStarted = 0u;
unsigned gPeriodMs = 100u;

struct sysctl_oid gCpuTempOid;
struct sysctl_oid gGpuTempOid;
struct sysctl_oid gDdrTempOid;

bool mapWin(Window &w, uint64_t base) {
    IODeviceMemory *mem = IODeviceMemory::withRange(base, NT01_TSENS_WINDOW_SIZE);
    w.map = mem ? mem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (mem) mem->release();
    w.va = w.map ? reinterpret_cast<volatile uint32_t *>(w.map->getVirtualAddress()) : nullptr;
    return w.va != nullptr;
}

void sampleOnce() {
    int32_t best[NT01_TG_COUNT];
    for (unsigned g = 0; g < NT01_TG_COUNT; ++g) best[g] = NT01_TEMP_NONE_DC;
    for (unsigned c = 0; c < NT01_TSENS_COUNT; ++c) {
        if (!gTm[c].va) continue;
        for (unsigned s = 0; s < NT01_TSENS_SENSORS; ++s) {
            if (!nt01_tsens_sensor_enabled(gCtrl[c], s)) continue;
            uint32_t words[NT01_TSENS_READ_TRIES];
            unsigned reads = 0u;
            do {
                words[reads] = gTm[c].va[(NT01_TSENS_TM_STATUS + 4u * s) / 4u];
                ++reads;
            } while (!(words[reads - 1u] & NT01_TSENS_VALID_BIT) && reads < NT01_TSENS_READ_TRIES);
            int32_t dc = NT01_TEMP_NONE_DC;
            if (!nt01_tsens_pick_deci_c(words, reads, &dc)) continue;
            const unsigned grp = nt01_tsens_group(c, s);
            if (best[grp] == NT01_TEMP_NONE_DC || dc > best[grp]) best[grp] = dc;
        }
    }
    int32_t cpuMax = NT01_TEMP_NONE_DC;
    for (unsigned g = 0; g < NT01_TG_COUNT; ++g) {
        __atomic_store_n(&gGroupDc[g], best[g], __ATOMIC_RELEASE);
        if (g <= NT01_TG_CPU_D3 && best[g] != NT01_TEMP_NONE_DC &&
            (cpuMax == NT01_TEMP_NONE_DC || best[g] > cpuMax)) {
            cpuMax = best[g];
        }
    }
    __atomic_store_n(&gCpuMaxDc, cpuMax, __ATOMIC_RELEASE);
    const int32_t ddr = best[NT01_TG_DDR];
    if (ddr == NT01_TEMP_NONE_DC) {
        __atomic_store_n(&gDdrHot, 0u, __ATOMIC_RELEASE);
    } else if (ddr >= 900) {
        __atomic_store_n(&gDdrHot, 1u, __ATOMIC_RELEASE);
    } else if (ddr < 850) {
        __atomic_store_n(&gDdrHot, 0u, __ATOMIC_RELEASE);
    }
    __atomic_fetch_add(&nt01_thermal_samples, 1u, __ATOMIC_RELAXED);
}

int readTempSysctl(struct sysctl_oid *oid, void *arg1, int, struct sysctl_req *req) {
    const int32_t *slot = static_cast<const int32_t *>(arg1);
    int value = static_cast<int>(__atomic_load_n(slot, __ATOMIC_ACQUIRE));
    return sysctl_handle_int(oid, &value, 0, req);
}

void registerSysctls() {
    gCpuTempOid.oid_parent = &sysctl__kern_children;
    gCpuTempOid.oid_number = OID_AUTO;
    gCpuTempOid.oid_kind = int(CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_OID2);
    gCpuTempOid.oid_arg1 = &gCpuMaxDc;
    gCpuTempOid.oid_name = "nt01_temp_cpu_dc";
    gCpuTempOid.oid_handler = readTempSysctl;
    gCpuTempOid.oid_fmt = "I";
    gCpuTempOid.oid_descr = "NT01 hottest CPU TSENS temperature in deci-degrees C";
    gCpuTempOid.oid_version = SYSCTL_OID_VERSION;
    sysctl_register_oid(&gCpuTempOid);

    gGpuTempOid.oid_parent = &sysctl__kern_children;
    gGpuTempOid.oid_number = OID_AUTO;
    gGpuTempOid.oid_kind = int(CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_OID2);
    gGpuTempOid.oid_arg1 = &gGroupDc[NT01_TG_GPU];
    gGpuTempOid.oid_name = "nt01_temp_gpu_dc";
    gGpuTempOid.oid_handler = readTempSysctl;
    gGpuTempOid.oid_fmt = "I";
    gGpuTempOid.oid_descr = "NT01 hottest GPU TSENS temperature in deci-degrees C";
    gGpuTempOid.oid_version = SYSCTL_OID_VERSION;
    sysctl_register_oid(&gGpuTempOid);

    gDdrTempOid.oid_parent = &sysctl__kern_children;
    gDdrTempOid.oid_number = OID_AUTO;
    gDdrTempOid.oid_kind = int(CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_OID2);
    gDdrTempOid.oid_arg1 = &gGroupDc[NT01_TG_DDR];
    gDdrTempOid.oid_name = "nt01_temp_ddr_dc";
    gDdrTempOid.oid_handler = readTempSysctl;
    gDdrTempOid.oid_fmt = "I";
    gDdrTempOid.oid_descr = "NT01 DDR TSENS temperature in deci-degrees C";
    gDdrTempOid.oid_version = SYSCTL_OID_VERSION;
    sysctl_register_oid(&gDdrTempOid);
}

void samplerThread(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "nt01-thermal");
    for (;;) {
        IOSleep(gPeriodMs);
        sampleOnce();
    }
}
}  // namespace

extern "C" {
void nt01_thermal_probe(void) {
    unsigned enabled = 0u;
    unsigned cpufreq = 0u;
    PE_parse_boot_argn("thermal", &enabled, sizeof(enabled));
    PE_parse_boot_argn("cpufreq", &cpufreq, sizeof(cpufreq));
    if (!enabled && cpufreq < 4u) return;
    unsigned expected = 0u;
    if (!__atomic_compare_exchange_n(&gStarted, &expected, 1u, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return;

    unsigned periodMs = 100u;
    PE_parse_boot_argn("thermal-ms", &periodMs, sizeof(periodMs));
    gPeriodMs = periodMs < 20u ? 20u : (periodMs > 5000u ? 5000u : periodMs);

    for (unsigned c = 0; c < NT01_TSENS_COUNT; ++c) {
        if (!mapWin(gTm[c], kTmBase[c]) || !mapWin(gSrot[c], kSrotBase[c])) {
            IOLog("NT01 Thermal: failed to map TSENS controller %u\n", c);
            return;
        }
        gCtrl[c] = gSrot[c].va[NT01_TSENS_SROT_CTRL / 4u];
    }
    sampleOnce();
    registerSysctls();
    thread_t thread = THREAD_NULL;
    if (kernel_thread_start(samplerThread, nullptr, &thread) == KERN_SUCCESS) {
        thread_deallocate(thread);
    }
    IOLog("NT01 Thermal: started period=%ums cpu=%ddC gpu=%ddC ddr=%ddC\n",
          gPeriodMs,
          __atomic_load_n(&gCpuMaxDc, __ATOMIC_RELAXED),
          __atomic_load_n(&gGroupDc[NT01_TG_GPU], __ATOMIC_RELAXED),
          __atomic_load_n(&gGroupDc[NT01_TG_DDR], __ATOMIC_RELAXED));
}

int32_t nt01_thermal_cpu_max_deci_c(void) {
    return __atomic_load_n(&gCpuMaxDc, __ATOMIC_ACQUIRE);
}

int32_t nt01_thermal_domain_deci_c(unsigned domain) {
    if (domain >= NT01_EPSS_DOMAIN_COUNT) return NT01_TEMP_NONE_DC;
    return __atomic_load_n(&gGroupDc[domain], __ATOMIC_ACQUIRE);
}

int32_t nt01_thermal_gpu_deci_c(void) {
    return __atomic_load_n(&gGroupDc[NT01_TG_GPU], __ATOMIC_ACQUIRE);
}

int32_t nt01_thermal_ddr_deci_c(void) {
    return __atomic_load_n(&gGroupDc[NT01_TG_DDR], __ATOMIC_ACQUIRE);
}

bool nt01_thermal_ddr_hot(void) {
    return __atomic_load_n(&gDdrHot, __ATOMIC_ACQUIRE) != 0u;
}
}  // extern "C"
