// SPDX-License-Identifier: BSD-2-Clause-Patent
// NT01 (SM8650 / Adreno 750v2, gen7-9-1, chip 0x43051401) staged bring-up driver.
// Supports gpu-power=1..9 + gpu-metal=1 + gpu-owned-coherent=1 (no IFPC/ACD on first bring-up):
//   1..3  GCC / GPUCC / CX GDSC (hw_ctrl 0x9168) / SMMU GR0
//   4     GMU SMMU context (bank 1, ASID 1, SMR 2, SID 5)
//   5..6  GMU clocks (SM8650 PLL1 L=0x1b alpha=0x1555 -> 260 MHz, hub 200 MHz)
//   7     AOP Command DB (0x81c60000 / 0x20000) + ShengGmuColdStart (gmu_gen70900.bin)
//   8     HFI GX_BW_PERF_VOTE + OOB_GPU_SET (held on)
//   9     GPU SMMU context (bank 0, ASID 2, SID 0/1), gen70900_sqe.fw, A750 hw_init
//         (GBIF QSB/CX, P2S global CGC, UBWC 4.0, bicubic weights, CP protect, APRIV),
//         single-ring CP_INIT + scratch write, ZAP PAS 13 + CP_SET_SECURE_MODE 0,
//         SPI 300 (INTID 332) IRQ, native_adreno_publish(), and AGXAccelerator (sgx).
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/OSKextLib.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSSharedPtr.h>
#include <libkern/c++/OSSymbol.h>
#include <libkern/crypto/sha2.h>
#include <mach/kmod.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <string.h>

#include "Nt01GpuPowerBoard.h"
#include "Nt01Hardware.h"
#include "Nt01Thermal.h"

#include "AdrenoHfi.h"
#include "AdrenoPM4.h"
#include "NativeAdrenoA740HwInit.h"
#include "NativeAdrenoABI.h"
#include "NativeAdrenoCpInit.h"
#include "NativeAdrenoGmuContext.h"
#include "NativeAdrenoGpuContext.h"
#include "NativeAdrenoMemory.h"
#include "NativeAdrenoPwrup.h"
#include "NativeAdrenoRing.h"
#include "NativeAdrenoSubmit.h"
#include "NativeAdrenoTimer.h"
#include "NativeAdrenoVm.h"
#include "ShengGmu.h"
#include "ShengGmuCommandDb.h"
#include "ShengGmuVotes.h"

// Verified Linux v6.16/master A750 (gen7_9_1) dword register offsets not in NativeAdrenoA740HwInit.h.
static constexpr uint32_t kA750RbbmClockCntlGlobal = 0x000adu;
static constexpr uint32_t kA750RbbmCgcGlobalLoadCmd = 0x0011eu;
static constexpr uint32_t kA750RbbmCgcP2sTrigCmd = 0x0011fu;
static constexpr uint32_t kA750RbbmCgcP2sStatus = 0x00122u;
static constexpr uint32_t kA750GbifCxConfig = 0x03c00u;
static constexpr uint32_t kA750GbifQsbSide0 = 0x03c03u;
static constexpr uint32_t kA750Tpl1DbgEcoCntl1 = 0x0b602u;
static constexpr uint32_t kA750Tpl1Bicubic0 = 0x0b609u;
static constexpr uint32_t kA750GmuCgcMode = 0x00020202u;
static constexpr uint32_t kA750ChipId = 0x43051401u;

// Verified sm8650.dtsi / nt01.dtb reserved regions and GMU windows.
static constexpr uint64_t kCmdDbPhys = 0x81c60000ULL;
static constexpr uint64_t kCmdDbBytes = 0x20000ULL;
static constexpr uint64_t kZapPhys = 0x9b09a000ULL;
static constexpr uint64_t kZapBytes = 0x2000ULL;
static constexpr uint32_t kGpuPasId = 13u;
static constexpr uint32_t kGpuIrqIntid = 332u;  // GIC SPI 300
static constexpr uint32_t kSmmuWindow = 0x40000u;
static constexpr uint32_t kGmuCoreDelta = 0x6a000u;
static constexpr uint32_t kGmuReg(uint32_t dword) { return dword * 4u - kGmuCoreDelta; }
static constexpr uint32_t kAoIrqClr = kGmuReg(0x23b04u);
static constexpr uint32_t kAoIrqMask = kGmuReg(0x23b06u);
static constexpr uint32_t kAoFatal = (1u << 0) | (1u << 3) | (1u << 5);
static constexpr uint32_t kG2hClr = kGmuReg(0x1f991u);
static constexpr uint32_t kG2hInfo = kGmuReg(0x1f992u);
static constexpr uint32_t kG2hMask = kGmuReg(0x1f993u);
static constexpr uint32_t kH2gSet = kGmuReg(0x1f994u);
static constexpr uint32_t kGxStatus = kGmuReg(0x1f8d0u);

static constexpr uint64_t kBoardPhys[5] = {
    GPB_GCC_GPU_PAGE, GPB_GCC_VOTE_PAGE, GPB_GPUCC_BASE, GPB_SMMU_BASE, GPB_GPU_BASE
};
static constexpr uint64_t kBoardLen[5] = {
    0x1000ULL, 0x1000ULL, GPB_GPUCC_SIZE, GPB_SMMU_GR0_SIZE, GPB_GPU_WINDOW
};
static constexpr uint64_t kColdPhys[5] = {
    0x03d6a000ULL, 0x03d50000ULL, 0x0b280000ULL, 0x03d00000ULL, 0x03d9e000ULL
};
static constexpr uint64_t kColdLen[5] = {
    0x35000ULL, 0x10000ULL, 0x10000ULL, 0x40000ULL, 0x2000ULL
};

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
// Strong links into libAdreno740.a (build-nt01-adreno750.py) and adreno740-accelerator.
extern const uint8_t native_adreno_firmware_image[];
extern const uint64_t native_adreno_firmware_image_size;
extern const uint8_t native_adreno_sqe_firmware_image[];
extern const uint64_t native_adreno_sqe_firmware_image_size;
extern const uint8_t native_adreno_zap_image[];
extern const uint64_t native_adreno_zap_image_size;

extern volatile uint32_t native_adreno_wc_enabled;
extern volatile uint32_t native_adreno_owned_coherent;
extern volatile uint32_t native_adreno_io_coherent;
extern volatile uint32_t native_adreno_cp_aperture[4];
extern volatile uint32_t native_adreno_mount_fail[4];
extern volatile uint64_t native_adreno_fence_phys;
extern int (*native_adreno_dram_read32)(uint64_t, uint32_t *);
extern int (*native_adreno_cached_read32)(uint64_t, uint32_t *);
extern int (*native_adreno_line_audit)(uint64_t, size_t, uint32_t *, uint32_t *);

extern volatile int native_gpu_addon_stage;
extern volatile int native_gpu_addon_status;
extern volatile int native_gpu_bundle_system_view;
extern volatile uint32_t native_legacy_transfer_calls;
extern bool nt01_display_is_asleep(void);
extern int32_t nt01_thermal_gpu_deci_c(void);
extern int32_t nt01_thermal_cpu_max_deci_c(void);

struct Nt01MetalDiagView {
    uint32_t opens, busy, bad, closes, reports, property_reads, foreign_opens, foreign_type;
    uint32_t name_reads, calls, last_selector, last_status, ext_entries, ext_selector, ext_status;
    uint32_t ext_in, ext_out, tunnel_calls, probes, sel_bits[8], mb_maps, mb_calls;
    uint32_t marks_total, marks[16], chk_macf, chk_res, chk_type, type_pass_lo, type_pass_hi;
    uint32_t attach_status, inflight, inflight_since_calls, forced_unmaps;
    char opener[3][17];
    char reader[3][17];
    char name_reader[17];
    char starter[3][17];
    char report[64];
    char report2[64];
    uint32_t grants;
};
extern Nt01MetalDiagView native_adreno_metal_diag;

IOReturn native_adreno_publish(NativeAdrenoVm *, NativeAdrenoSubmit *, NativeAdrenoRing *,
                               const NativeAdrenoRingClock *, const NativeAdrenoTimer *,
                               const NativeAdrenoAbiDeviceInfo *, uint32_t, uint32_t);
uint32_t native_adreno_publish_stats(uint32_t *);
IOService *native_adreno_published_service(void);
void native_adreno_set_restart(NativeAdrenoRestart, void *);
void native_adreno_gpu_interrupt(uint32_t status);

void native_adreno_accelerator_static_init(void) __asm__("__GLOBAL__sub_I_NativeAdrenoAccelerator.cpp");
IOService *native_adreno_accelerator_allocate(void);
unsigned native_adreno_accelerator_instance_size(void);

IOReturn armcpu_spi_attach(uint32_t intid, bool edge, void (*handler)(void *), void *context,
                           uint32_t *flags_out, uint64_t *token_out);
IOReturn armcpu_spi_mask(uint32_t intid, bool masked);

vm_offset_t ml_io_map_unmappable(vm_offset_t phys_addr, vm_size_t size, unsigned int flags);
void ml_io_unmap(vm_offset_t addr, vm_size_t size);
vm_offset_t phystokv(uint64_t pa);
boolean_t pmap_valid_address(uint64_t pa);
unsigned int pmap_cache_attributes(unsigned int pn);

volatile uint32_t nt01_gpu_stats[8];
volatile uint32_t nt01_gpu_cur_level;
volatile uint32_t nt01_gpu_cur_mhz;
volatile uint32_t nt01_gpu_dcvs_changes;
void nt01_gpu_dump_diag(const char *tag);
void nt01_gpu_interaction_hint(uint64_t now);
}

namespace {

static constexpr uint32_t kGpuOppMHz[13] = {
    0u, 231u, 310u, 366u, 422u, 500u, 578u, 629u, 680u, 720u, 770u, 834u, 903u
};
uint64_t gGpuInteractionTime = 0ull;
volatile uint32_t gGpuDcvsStarted = 0u;
void gpuDcvsWorker(void *, wait_result_t);

unsigned bootArg(const char *name, unsigned fallback) {
    unsigned val = fallback;
    PE_parse_boot_argn(name, &val, sizeof(val));
    return val;
}

uint64_t nowUs(void *) {
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000ULL;
}

int coldNow(void *, uint64_t *out) {
    *out = nowUs(nullptr);
    return 0;
}

int coldWait(void *, unsigned us) {
    IODelay(us);
    return 0;
}

void delayUs(void *, unsigned us) {
    IODelay(us);
}

int hfiWait(void *) {
    IODelay(100);
    return 0;
}

int coldSha256(void *, const void *data, size_t bytes, uint8_t digest[32]) {
    if (!data || !bytes || !digest) return 1;
    SHA256_CTX ctx;
    SHA256_Init(&ctx);
    SHA256_Update(&ctx, data, bytes);
    SHA256_Final(digest, &ctx);
    return 0;
}

uint32_t rd32le(const uint8_t *p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

uint16_t rd16le(const uint8_t *p) {
    return uint16_t(p[0] | (uint16_t(p[1]) << 8));
}

OSSharedPtr<IOMemoryMap> gBoardMaps[5];
uintptr_t gBoardVa[5];
OSSharedPtr<IOMemoryMap> gSmmuMap;
OSSharedPtr<IOMemoryMap> gColdMaps[5];
OSSharedPtr<IOMemoryMap> gPayloadMaps[5];
OSSharedPtr<IOMemoryMap> gGpuMaps[GpuBufferCount];
volatile uint8_t *gGpuCpu[GpuBufferCount];
NativeAdrenoGpuBuffer gGpuBuffers[GpuBufferCount];
ShengGmuMmio gColdMmio;
ShengGmuDevice gColdDevice;
ShengGmuConfig gColdConfig;
ShengGmuStartupResult gColdResult;
NativeAdrenoGmuContextReport gGmuCtxReport;
NativeAdrenoGmuContextReport gGpuCtxReport;
NativeAdrenoRing gRing;
NativeAdrenoCpInit gCpInit;
NativeAdrenoTimer gTimer;
NativeAdrenoSubmit *gSubmit = nullptr;
NativeAdrenoMemory gZapMeta;
IOLock *gScmLock = nullptr;
volatile uint32_t gIrqCount = 0;
volatile uint32_t gIrqEmpty = 0;
volatile uint32_t gIrqAttached = 0;
volatile uint32_t gZapDone = 0;
volatile uint32_t gMode = 0;
NativeAdrenoMemory gCoherenceMem[2];

struct Nt01GpuDiagState {
    uint32_t stage;
    uint32_t cx_gdscr;
    uint32_t smr_valid;
    uint32_t gmu_ctx_rc;
    uint32_t clk_step;
    int32_t clk_fail;
    uint32_t db_ver;
    uint32_t db_magic;
    int32_t db_rc;
    int32_t db_st_rc;
    int32_t cold_rc;
    uint32_t cold_phase;
    uint32_t cold_fw;
    uint32_t cold_hfi;
    uint32_t gx_on;
    uint32_t gx_after;
    uint32_t gpu_ctx_rc;
    uint32_t ias;
    uint32_t oas;
    uint32_t actlr;
    int32_t scm_init_a0;
    uint32_t cp_rc;
    uint32_t scratch_val;
    uint32_t coh_pass;
    uint32_t coh_nc_hit;
    uint32_t coh_wb_hit;
    uint32_t irq_rc;
    uint32_t pub_rc;
    uint32_t metal_done;
};
Nt01GpuDiagState gDiag = {};

NativeAdrenoAbiDeviceInfo gDeviceInfo = {
    kA750ChipId,
    3u << 20,
    0x1000000ULL,
    0x1fffffffff000ULL,
    GpuClientVaStart,
    0ULL,
    16u,
    6u,
    1u,
    4u,
    NativeAdrenoDeviceClientIova,
    0u,
};

bool clockWriteAllowed(unsigned w, uint32_t off) {
    if (w == GPB_WIN_GCC_VOTE) return off == GPB_GCC_PLL_VOTE;
    if (w == GPB_WIN_GCC_GPU) return off == GPB_GCC_DDRSS_GPU_AXI || off == GPB_GCC_GPU_MEMNOC_GFX;
    if (w != GPB_WIN_GPUCC) return false;
    return off < GPB_CC_PLL1 + 0x40u ||
           off == GPB_CC_GMU_RCGR || off == GPB_CC_GMU_RCGR + 4u ||
           off == GPB_CC_HUB_RCGR || off == GPB_CC_HUB_RCGR + 4u ||
           off == GPB_CC_CXO_AON_CLK || off == GPB_CC_DEMET_CLK ||
           off == GPB_CC_CX_GMU_CLK || off == GPB_CC_CXO_CLK ||
           off == GPB_CC_HUB_CX_INT_CLK;
}

int boardRd(void *, unsigned w, uint32_t off, uint32_t *out) {
    if (w > 4u || !gBoardVa[w] || off >= kBoardLen[w] || (off & 3u)) return -1;
    *out = *reinterpret_cast<volatile uint32_t *>(gBoardVa[w] + off);
    return 0;
}

int boardWr(void *, unsigned w, uint32_t off, uint32_t val) {
    if (w > 4u || !gBoardVa[w] || off >= kBoardLen[w] || (off & 3u)) return -1;
    const bool gcc = w == GPB_WIN_GCC_GPU && off == GPB_GCC_GPU_CFG_AHB;
    const bool cc = w == GPB_WIN_GPUCC && (off == GPB_CC_CX_GDSCR || off == GPB_CC_AHB_CLK || off == GPB_CC_SMMU_VOTE_CLK);
    if (!((gcc && gMode >= 2u) || (cc && gMode >= 3u) || (gMode >= 6u && clockWriteAllowed(w, off)))) {
        return -1;
    }
    *reinterpret_cast<volatile uint32_t *>(gBoardVa[w] + off) = val;
    __asm__ volatile("dsb sy" ::: "memory");
    return 0;
}

uint32_t gpuRd(uint32_t regDword) {
    uint32_t v = 0;
    gColdDevice.io.read32(gColdDevice.io.cookie, ShengGmuGpu, size_t(regDword) * 4u, &v);
    return v;
}

void gpuWr(uint32_t regDword, uint32_t val) {
    gColdDevice.io.write32(gColdDevice.io.cookie, ShengGmuGpu, size_t(regDword) * 4u, val);
}

void gpuWr64(uint32_t regDword, uint64_t val) {
    gpuWr(regDword, static_cast<uint32_t>(val));
    gpuWr(regDword + 1u, static_cast<uint32_t>(val >> 32));
}

void gmuWr(uint32_t byteOff, uint32_t val) {
    gColdDevice.io.write32(gColdDevice.io.cookie, ShengGmuCore, byteOff, val);
}

int ringWrite(void *, uint32_t reg, uint32_t val) {
    return gColdDevice.io.write32(gColdDevice.io.cookie, ShengGmuGpu, size_t(reg) * 4u, val);
}

int ringRead(void *, uint32_t reg, uint32_t *val) {
    return gColdDevice.io.read32(gColdDevice.io.cookie, ShengGmuGpu, size_t(reg) * 4u, val);
}

int ringBarrier(void *) {
    __asm__ volatile("dsb sy" ::: "memory");
    return 0;
}

int ringPublish(void *, const volatile uint32_t *, size_t) {
    __asm__ volatile("dsb sy" ::: "memory");
    return 0;
}

int ringAcquire(void *, volatile uint32_t *, size_t) {
    __asm__ volatile("dsb sy" ::: "memory");
    return 0;
}

int timerRead(void *, uint32_t reg, uint32_t *val) {
    *val = gpuRd(reg);
    return 0;
}

int ringIdle(void *) {
    if (gIrqAttached && ml_get_interrupts_enabled() && !ml_at_interrupt_context()) {
        assert_wait_timeout(event_t(&gIrqCount), THREAD_UNINT, 1000u, NSEC_PER_USEC);
        thread_block(THREAD_CONTINUE_NULL);
    } else {
        IODelay(20);
    }
    return 0;
}

bool physRead64(uint64_t pa, uint64_t *out) {
    const uint64_t mask = uint64_t(PAGE_SIZE) - 1u;
    const vm_offset_t va = ml_io_map_unmappable(vm_offset_t(pa & ~mask), PAGE_SIZE, 0x7u);
    if (!va) return false;
    *out = *reinterpret_cast<volatile uint64_t *>(va + ((pa & mask) & ~uint64_t(7)));
    ml_io_unmap(va, PAGE_SIZE);
    return true;
}

int dramRead32(uint64_t pa, uint32_t *val) {
    uint64_t w = 0;
    if (!physRead64(pa & ~uint64_t(7), &w)) return 1;
    *val = static_cast<uint32_t>(w >> ((pa & 4u) * 8u));
    return 0;
}

int cachedRead32(uint64_t pa, uint32_t *val) {
    if ((pa & 3u) || !pmap_valid_address(pa)) return 1;
    const vm_offset_t va = phystokv(pa);
    if (!va) return 1;
    *val = *reinterpret_cast<volatile uint32_t *>(va);
    __asm__ volatile("dsb sy\n\tdc civac, %0\n\tdsb sy" :: "r"(va) : "memory");
    return 0;
}

int lineAudit(uint64_t pa, size_t bytes, uint32_t *dirty, uint32_t *stale) {
    const uint64_t mask = uint64_t(PAGE_SIZE) - 1u;
    if (!bytes || ((pa | bytes) & 63u) || (pa & mask) + bytes > PAGE_SIZE || !pmap_valid_address(pa)) return 1;
    const vm_offset_t page = ml_io_map_unmappable(vm_offset_t(pa & ~mask), PAGE_SIZE, 0x7u);
    const vm_offset_t cached = phystokv(pa);
    if (!page || !cached) {
        if (page) ml_io_unmap(page, PAGE_SIZE);
        return 1;
    }
    const vm_offset_t dram = page + vm_offset_t(pa & mask);
    for (size_t at = 0; at < bytes; at += 64u) {
        const volatile uint64_t *c = reinterpret_cast<const volatile uint64_t *>(cached + at);
        const volatile uint64_t *d = reinterpret_cast<const volatile uint64_t *>(dram + at);
        uint64_t copy[8];
        bool differs = false;
        for (unsigned i = 0; i < 8u; ++i) {
            copy[i] = c[i];
            if (copy[i] != d[i]) differs = true;
        }
        if (!differs) continue;
        __asm__ volatile("dsb sy\n\tdc civac, %0\n\tdsb sy" :: "r"(cached + at) : "memory");
        bool written = true;
        for (unsigned i = 0; i < 8u; ++i) {
            if (d[i] != copy[i]) written = false;
        }
        if (written) ++*dirty;
        else ++*stale;
    }
    ml_io_unmap(page, PAGE_SIZE);
    return 0;
}

struct ScmRes { int64_t a0; uint64_t a1; };

IOLock *getScmLock() {
    IOLock *cur = __atomic_load_n(&gScmLock, __ATOMIC_ACQUIRE);
    if (cur) return cur;
    IOLock *created = IOLockAlloc();
    if (!created) return nullptr;
    if (__atomic_compare_exchange_n(&gScmLock, &cur, created, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        return created;
    }
    IOLockFree(created);
    return cur;
}

ScmRes scmCall(uint64_t fn, uint64_t arginfo, uint64_t p0, uint64_t p1, uint64_t p2, uint64_t p3 = 0) {
    uint64_t first = fn, a6 = 0;
    IOLock *lock = getScmLock();
    if (lock) IOLockLock(lock);
    for (unsigned resume = 0, busy = 0; resume < 10000u;) {
        register uint64_t x0 asm("x0") = first;
        register uint64_t x1 asm("x1") = arginfo;
        register uint64_t x2 asm("x2") = p0;
        register uint64_t x3 asm("x3") = p1;
        register uint64_t x4 asm("x4") = p2;
        register uint64_t x5 asm("x5") = p3;
        register uint64_t x6 asm("x6") = a6;
        register uint64_t x7 asm("x7") = 0;
        __asm__ volatile("smc #0"
                         : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x5), "+r"(x6), "+r"(x7)
                         :
                         : "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
        if (x0 == 1u) {
            first = 1u;
            a6 = x6;
            ++resume;
            continue;
        }
        if (static_cast<int64_t>(x0) == -12 && busy++ < 20u) {
            first = fn;
            a6 = 0;
            if (lock) IOLockUnlock(lock);
            IOSleep(30);
            if (lock) IOLockLock(lock);
            continue;
        }
        if (lock) IOLockUnlock(lock);
        return ScmRes{static_cast<int64_t>(x0), x1};
    }
    if (lock) IOLockUnlock(lock);
    return ScmRes{-1000, 0};
}

constexpr uint64_t kScmPil(uint32_t cmd) { return 0x42000200ULL | cmd; }

size_t gpuBank0Offset() {
    if (!gSmmuMap) return 0u;
    const volatile uint32_t *base = reinterpret_cast<const volatile uint32_t *>(gSmmuMap->getVirtualAddress());
    const uint32_t id1 = gGpuCtxReport.id1 ? gGpuCtxReport.id1 : base[GPB_SMMU_ID1 / 4u];
    if (!id1) return 0u;
    const size_t page = (id1 >> 31) ? 0x10000u : 0x1000u;
    const size_t bank0 = page << (((id1 >> 28) & 7u) + 1u);
    return (bank0 + 0x800u <= kSmmuWindow) ? bank0 : 0u;
}

uint32_t gpuFsr() {
    const size_t bank0 = gpuBank0Offset();
    if (!bank0 || !gSmmuMap) return 0u;
    const volatile uint32_t *base = reinterpret_cast<const volatile uint32_t *>(gSmmuMap->getVirtualAddress());
    return base[(bank0 + 0x58u) / 4u];
}

// Program SM8650 stock qcom,actlr=0x32b from nt01.dtb (disabled bank before bringup, verified after).
void gpuSetActlr(bool postBringup) {
    constexpr uint32_t kStockActlr = 0x32bu;
    const size_t bank0 = gpuBank0Offset();
    if (!bank0 || !gSmmuMap) return;
    volatile uint32_t *base = reinterpret_cast<volatile uint32_t *>(gSmmuMap->getVirtualAddress());
    if (postBringup) {
        const uint32_t cur = base[(bank0 + 0x4u) / 4u];
        if (cur == kStockActlr) {
            gDiag.actlr = cur;
            return;
        }
        base[(bank0 + 0x4u) / 4u] = kStockActlr;
        __asm__ volatile("dsb sy" ::: "memory");
        base[(bank0 + 0x618u) / 4u] = 0u;
        base[(bank0 + 0x7f0u) / 4u] = 0xffffffffu;
        __asm__ volatile("dsb sy" ::: "memory");
        for (unsigned i = 0; i < 1000u && (base[(bank0 + 0x7f4u) / 4u] & 1u); ++i) IODelay(1);
    } else {
        base[(bank0 + 0x4u) / 4u] = kStockActlr;
        __asm__ volatile("dsb sy" ::: "memory");
    }
    gDiag.actlr = base[(bank0 + 0x4u) / 4u];
}

void openCpAperture() {
    const ScmRes avail = scmCall(0x42000601ULL, 1ULL, 0x02000c1bULL, 0, 0);
    native_adreno_cp_aperture[0] = avail.a0 ? (0x80000000u | uint32_t(avail.a0)) : uint32_t(avail.a1);
    if (avail.a0 || !avail.a1) {
        native_adreno_cp_aperture[1] = 0xffffffffu;
        return;
    }
    const ScmRes r = scmCall(0x42000c1bULL, 4ULL, 0xffff0000ULL, 0xffffffffULL, 0xffffffffULL, 0xffffffffULL);
    native_adreno_cp_aperture[1] = uint32_t(r.a0);
}

// Live IO-coherence probe modeled on UniXNU-caihong PadA750Coherence.inc:
// compares NC (wb=0, sh=2) vs WB-IS (wb=1, sh=3) GPU SMMU mappings via CP_MEMCPY (0x75).
bool probeCoherence(NativeAdrenoVm *vm, const NativeAdrenoRingClock &clock, unsigned oas) {
    constexpr unsigned kBytes = 16384u;
    constexpr unsigned kWordsPerPage = 1024u;
    constexpr unsigned kWordsPerLine = 16u;
    constexpr unsigned kLines = kWordsPerPage / kWordsPerLine;
    constexpr uint64_t kIova = 0x18000000ULL;
    const uint32_t prevIoCoh = native_adreno_io_coherent;
    // NativeAdrenoVm::coherentMapping() requires native_adreno_io_coherent != 0 to emit WB-IS PTEs.
    native_adreno_io_coherent = 1u;

    unsigned mapped = 0u, allocated = 0u, cursor = 0u;
    uint32_t counts[2][3] = {};
    uint64_t handles[2] = {};
    volatile uint32_t *cpu[2] = {};
    uint32_t commands[25] = {};
    uint32_t fence = 0u, retired = 0u;
    bool qualified = false;
    bool timedOut = false;

    for (unsigned i = 0; i < 2u; ++i) {
        if (gCoherenceMem[i].allocate(kBytes, oas, false, kBytes)) goto cleanup;
        ++allocated;
        cpu[i] = static_cast<volatile uint32_t *>(gCoherenceMem[i].mapping());
        const uint64_t base = kIova + uint64_t(i) * kBytes;
        if (vm->map(&gCoherenceMem[i], 0u, base, 3u, i, i ? 3u : 2u, &handles[i])) goto cleanup;
        ++mapped;
        for (unsigned pair = 0; pair < 2u; ++pair) {
            const uint64_t src = base + 8192ULL * pair;
            const uint64_t dst = src + 4096ULL;
            if (AdrenoPM4Type7(0x75u, 5u, &commands[cursor]) != AdrenoPM4Success) goto cleanup;
            commands[cursor + 1u] = kWordsPerPage;
            commands[cursor + 2u] = static_cast<uint32_t>(src);
            commands[cursor + 3u] = static_cast<uint32_t>(src >> 32);
            commands[cursor + 4u] = static_cast<uint32_t>(dst);
            commands[cursor + 5u] = static_cast<uint32_t>(dst >> 32);
            cursor += 6u;
        }
    }
    if (AdrenoPM4Type7(0x12u, 0u, &commands[cursor]) != AdrenoPM4Success) goto cleanup;

    for (unsigned attempt = 0; attempt < 3u && !qualified; ++attempt) {
        const uint32_t salt = 0x12500000u + attempt * 0x100000u;
        for (unsigned i = 0; i < 2u; ++i) {
            for (unsigned j = 0; j < kWordsPerPage; ++j) {
                cpu[i][j] = salt + j;
                cpu[i][1024u + j] = 0u;
                cpu[i][2048u + j] = salt + 0x4000u + j;
                cpu[i][3072u + j] = 0u;
            }
            if (NativeAdrenoMaintainOwnedPages(gCoherenceMem[i].mapping(), kBytes, NativeAdrenoCleanInvalidate)) {
                goto cleanup;
            }
        }
        for (unsigned line = 0; line < kLines; ++line) {
            const unsigned j = ((line * 17u + attempt) % kLines) * kWordsPerLine;
            for (unsigned i = 0; i < 2u; ++i) {
                const uint32_t old = cpu[i][j];
                cpu[i][j] = old + 0x2000u;
                (void)cpu[i][3072u + j];
            }
        }
        __asm__ volatile("dsb sy" ::: "memory");
        if (gRing.submit(commands, cursor + 1u, &fence)) goto cleanup;
        if (gRing.wait(fence, &clock, 20000u, &retired) || gRing.idle(&clock, 20000u)) {
            timedOut = true;
            goto cleanup;
        }
        memset(counts, 0, sizeof(counts));
        for (unsigned i = 0; i < 2u; ++i) {
            for (unsigned j = 0; j < kWordsPerPage; ++j) {
                counts[i][0] += (cpu[i][3072u + j] == salt + 0x4000u + j) ? 1u : 0u;
            }
            auto *readback = static_cast<uint8_t *>(gCoherenceMem[i].mapping()) + 4096u;
            if (NativeAdrenoMaintainOwnedPages(readback, 4096u, NativeAdrenoInvalidate)) goto cleanup;
            for (unsigned j = 0; j < kWordsPerPage; j += kWordsPerLine) {
                const uint32_t val = cpu[i][1024u + j];
                counts[i][1] += (val == salt + j) ? 1u : 0u;
                counts[i][2] += (val == salt + 0x2000u + j) ? 1u : 0u;
            }
        }
        qualified = (counts[0][0] <= kWordsPerPage / 4u) &&
                    (counts[0][1] >= (3u * kLines) / 4u) &&
                    (counts[1][0] == kWordsPerPage) &&
                    (counts[1][2] == kLines);
    }

cleanup:
    if (!timedOut) {
        while (mapped) (void)vm->unmap(handles[--mapped]);
        while (allocated) (void)gCoherenceMem[--allocated].release();
    }
    native_adreno_io_coherent = prevIoCoh;
    gDiag.coh_pass = qualified ? 1u : 0u;
    gDiag.coh_nc_hit = counts[0][1];
    gDiag.coh_wb_hit = counts[1][2];
    IOLog("NT01 GPU: coherence=%u nc=%u/%u/%u wb=%u/%u/%u timeout=%u\n",
          gDiag.coh_pass, counts[0][0], counts[0][1], counts[0][2],
          counts[1][0], counts[1][1], counts[1][2], timedOut ? 1u : 0u);
    return qualified;
}

void a750HwInit() {
    gpuWr(A740_GBIF_HALT, 0u);
    (void)gpuRd(A740_GBIF_HALT);
    gpuWr(A740_RBBM_GBIF_HALT, 0u);
    (void)gpuRd(A740_RBBM_GBIF_HALT);
    gpuWr(A740_RBBM_SECVID_TSB_CNTL, 0u);
    gpuWr64(A740_RBBM_SECVID_TSB_TRUSTED_BASE, 0ULL);
    gpuWr(A740_RBBM_SECVID_TSB_TRUSTED_SIZE, 0u);

    // Verified SM8650 GBIF QSB/CX configuration.
    for (uint32_t i = 0; i < 4u; ++i) gpuWr(kA750GbifQsbSide0 + i, 0x00071620u);
    const uint32_t cx = gpuRd(kA750GbifCxConfig);
    gpuWr(kA750GbifCxConfig, (cx & ~(7u << 29)) | (1u << 29));

    // A750 global hardware clock-gating via P2S handshake.
    gmuWr(kGmuReg(A740_GPU_GMU_AO_GMU_CGC_MODE_CNTL), kA750GmuCgcMode);
    gmuWr(kGmuReg(A740_GPU_GMU_AO_GMU_CGC_DELAY_CNTL), 0x10111u);
    gmuWr(kGmuReg(A740_GPU_GMU_AO_GMU_CGC_HYST_CNTL), 0x5555u);
    gpuWr(kA750RbbmClockCntlGlobal, 1u);
    gpuWr(kA750RbbmCgcGlobalLoadCmd, 1u);
    gpuWr(kA750RbbmCgcP2sTrigCmd, 1u);
    __asm__ volatile("dsb sy" ::: "memory");
    for (unsigned i = 0; i < 100u; ++i) {
        IODelay(1);
        if (gpuRd(kA750RbbmCgcP2sStatus) & 1u) break;
    }
    gpuWr(kA750RbbmClockCntlGlobal, 0u);

    gpuWr(A740_RBBM_GBIF_CLIENT_QOS_CNTL, 0x02120212u);
    gpuWr(A740_UCHE_GBIF_GX_CONFIG, 0x010240e0u);
    gpuWr(A740_RBBM_PERFCTR_GPU_BUSY_MASKED, 0xffffffffu);
    gpuWr64(A740_UCHE_TRAP_BASE, 0x1fffffffff000ULL);
    gpuWr64(A740_UCHE_WRITE_THRU_BASE, 0x1fffffffff000ULL);
    gpuWr64(A740_UCHE_GMEM_RANGE_MIN, 0x1000000ULL);
    gpuWr64(A740_UCHE_GMEM_RANGE_MAX, 0x12fffffULL);
    gpuWr(A740_UCHE_CACHE_WAYS, 1u << 23);
    gpuWr(A740_CP_AHB_CNTL, 1u);
    gpuWr(A740_RBBM_PERFCTR_CNTL, 1u);
    gpuWr(A740_RBBM_INTERFACE_HANG_INT_CNTL, 0x40cfffffu);
    gpuWr(A740_UCHE_CLIENT_PF, 0x81u);
    gpuWr(A740_UCHE_CMDQ_CONFIG, 0x6690eu);

    // A750 ECO and TPL1 bicubic weights.
    gpuWr(A740_RB_CMP_DBG_ECO_CNTL, gpuRd(A740_RB_CMP_DBG_ECO_CNTL) | (1u << 19));
    gpuWr(kA750Tpl1DbgEcoCntl1, 0xc0700u);
    gpuWr(kA750Tpl1Bicubic0 + 0u, 0x3fe05ff4u);
    gpuWr(kA750Tpl1Bicubic0 + 1u, 0x3fa0ebeeu);
    gpuWr(kA750Tpl1Bicubic0 + 2u, 0x3f5193edu);
    gpuWr(kA750Tpl1Bicubic0 + 3u, 0x3f0243f0u);

    // A750 UBWC 4.0 (swizzle levels 2/3, highest bank bit 16, macrotile).
    gpuWr(A740_RB_NC_MODE_CNTL, (1u << 11) | (1u << 4) | (3u << 1));
    gpuWr(A740_TPL1_NC_MODE_CNTL, 3u << 1);
    gpuWr(A740_SP_NC_MODE_CNTL, (2u << 4) | (3u << 1));
    for (uint32_t pipe = 1u; pipe <= 2u; ++pipe) {
        gpuWr(A740_CP_APERTURE_CNTL_HOST, pipe << 12);
        gpuWr(A740_GRAS_NC_MODE_CNTL, 3u << 5);
    }
    gpuWr(A740_CP_APERTURE_CNTL_HOST, 0u);
    gpuWr(A740_UCHE_MODE_CNTL, 3u << 21);
    gpuWr(A740_RBBM_NC_MODE_CNTL, 1u);

    // CP protect + APRIV.
    gpuWr(A740_CP_PROTECT_CNTL, 0x0bu);
    for (unsigned i = 0; i < NATIVE_ADRENO_A740_PROTECT_COUNT; ++i) {
        gpuWr(A740_CP_PROTECT + NativeAdrenoA740Protect[i][0], NativeAdrenoA740Protect[i][1]);
    }
    gpuWr(A740_CP_APRIV_CNTL, 0x6fu);
    gpuWr(A740_CP_BV_APRIV_CNTL, 0x0fu);
    gpuWr(A740_CP_LPAC_APRIV_CNTL, 0x0fu);

    gpuWr(A740_RBBM_INT_0_MASK, 0x33d283c2u);
    gpuWr64(A740_CP_SQE_INSTR_BASE, gGpuBuffers[0].iova);
}

IOReturn gpuRestart(void *, NativeAdrenoRing *ring, uint32_t completed) {
    if (!ring) return kIOReturnBadArgument;
    uint32_t gx = 0;
    if (gColdDevice.io.read32(gColdDevice.io.cookie, ShengGmuCore, kGxStatus, &gx) || (gx & 3u)) {
        return kIOReturnNotReady;
    }
    (void)armcpu_spi_mask(kGpuIrqIntid, true);
    gpuWr(A740_RBBM_INT_0_MASK, 0u);
    gpuWr(A740_CP_SQE_CNTL, 3u);
    IOReturn st = ring->busHalt(true, 200000u);
    if (st) return st;
    gpuWr(A740_RBBM_SW_RESET_CMD, 1u);
    (void)gpuRd(A740_RBBM_SW_RESET_CMD);
    IODelay(100);
    gpuWr(A740_RBBM_SW_RESET_CMD, 0u);
    (void)gpuRd(A740_RBBM_SW_RESET_CMD);
    IODelay(10);
    a750HwInit();
    st = ring->restart(completed);
    if (st) return st;
    gpuWr64(A740_CP_BV_RB_RPTR_ADDR, gGpuBuffers[2].iova + 8u);
    gpuWr(A740_CP_SQE_CNTL, 1u);
    const NativeAdrenoRingIo rio{nullptr, ringWrite, ringRead, ringBarrier, nullptr, nullptr};
    const NativeAdrenoCpInitConfig cfg{gGpuBuffers[0].iova, gGpuBuffers[3].iova, 1u};
    const NativeAdrenoRingClock clock{nullptr, nowUs, nullptr};
    uint32_t fence = 0;
    st = gCpInit.run(&rio, ring, &cfg, &fence, false);
    if (st) return st;
    st = ring->idle(&clock, 200000u);
    if (st) return st;
    if (gZapDone) {
        uint32_t words[2] = {};
        if (AdrenoPM4Type7(0x66u, 1u, &words[0]) != AdrenoPM4Success) return kIOReturnInternalError;
        st = ring->submitUnfenced(words, 2u);
        if (!st) st = ring->idle(&clock, 200000u);
        if (st) return st;
    }
    gpuWr(A740_RBBM_INT_CLEAR_CMD, ~0u);
    gpuWr(A740_RBBM_INT_0_MASK, 0x33d283c2u);
    (void)armcpu_spi_mask(kGpuIrqIntid, false);
    IOLog("NT01 GPU: restart complete (completed=%u)\n", completed);
    return kIOReturnSuccess;
}

void gpuIrq(void *) {
    uint32_t gx = 3u;
    if (gColdDevice.io.read32(gColdDevice.io.cookie, ShengGmuCore, kGxStatus, &gx) || (gx & 3u)) {
        (void)armcpu_spi_mask(kGpuIrqIntid, true);
        return;
    }
    const uint32_t status = gpuRd(A740_RBBM_INT_0_STATUS);
    if (status) {
        gpuWr(A740_RBBM_INT_CLEAR_CMD, status);
        gIrqEmpty = 0u;
    } else {
        const uint32_t empty = gIrqEmpty + 1u;
        gIrqEmpty = empty;
        if (empty > 100000u) {
            gpuWr(A740_RBBM_INT_0_MASK, 0u);
            (void)armcpu_spi_mask(kGpuIrqIntid, true);
        }
    }
    gIrqCount = gIrqCount + 1u;
    native_adreno_gpu_interrupt(status);
    thread_wakeup(event_t(&gIrqCount));
}

bool loadZapAndExitSecure(const NativeAdrenoRingClock &clock, unsigned oas) {
    const uint8_t *fw = native_adreno_zap_image;
    const uint64_t size = native_adreno_zap_image_size;
    if (size < 52u || fw[0] != 0x7fu || fw[1] != 'E' || fw[2] != 'L' || fw[3] != 'F' || fw[4] != 1u) {
        IOLog("NT01 GPU: ZAP invalid ELF\n");
        return false;
    }
    const uint32_t phoff = rd32le(fw + 28u);
    const unsigned phent = rd16le(fw + 42u), phnum = rd16le(fw + 44u);
    if (phent != 32u || phnum < 2u || phnum > 16u || phoff + uint64_t(phnum) * 32u > size) return false;
    auto ph = [&](unsigned i, unsigned field) { return rd32le(fw + phoff + i * 32u + field * 4u); };
    if (ph(0, 0) == 1u) return false;
    unsigned hash = 0;
    for (unsigned i = 1u; i < phnum && !hash; ++i) {
        if (((ph(i, 6) >> 24) & 7u) == 2u) hash = i;
    }
    if (!hash) return false;
    uint64_t lo = ~0ULL, hi = 0ULL;
    bool relocate = false;
    for (unsigned i = 0; i < phnum; ++i) {
        if (ph(i, 0) != 1u || ((ph(i, 6) >> 24) & 7u) == 2u || !ph(i, 5)) continue;
        if (ph(i, 6) & (1u << 27)) relocate = true;
        if (ph(i, 3) < lo) lo = ph(i, 3);
        const uint64_t end = (uint64_t(ph(i, 3)) + ph(i, 5) + 0xfffULL) & ~0xfffULL;
        if (end > hi) hi = end;
    }
    if (lo >= hi || hi - lo > kZapBytes) return false;
    const uint64_t ehdr = ph(0, 4), hashBytes = ph(hash, 4), hashOff = ph(hash, 1);
    if (ehdr > size || hashOff + hashBytes > size || ehdr + hashBytes > 0x4000ULL) return false;

    const size_t metaBytes = size_t((ehdr + hashBytes + uint64_t(PAGE_SIZE) - 1u) & ~(uint64_t(PAGE_SIZE) - 1u));
    if (gZapMeta.allocate(metaBytes, oas, true, metaBytes) || gZapMeta.spanCount() != 1u) return false;
    uint8_t *meta = static_cast<uint8_t *>(gZapMeta.mapping());
    memcpy(meta, fw, ehdr);
    memcpy(meta + ehdr, fw + hashOff, hashBytes);
    if (gZapMeta.publishForDevice(0, metaBytes, true)) return false;

    ScmRes r = scmCall(kScmPil(0x01u), 2u | (2u << 6), kGpuPasId, gZapMeta.spans()[0].physical, 0);
    if (r.a0 || r.a1) {
        IOLog("NT01 GPU: ZAP init_image failed a0=%lld a1=%llu\n", (long long)r.a0, (unsigned long long)r.a1);
        return false;
    }
    if (relocate) {
        r = scmCall(kScmPil(0x02u), 3u, kGpuPasId, kZapPhys, hi - lo);
        if (r.a0 || r.a1) {
            IOLog("NT01 GPU: ZAP mem_setup failed a0=%lld a1=%llu\n", (long long)r.a0, (unsigned long long)r.a1);
            return false;
        }
    }
    {
        const uint64_t pageOff = kZapPhys & (uint64_t(PAGE_SIZE) - 1u);
        const uint64_t mapSize = (kZapBytes + pageOff + uint64_t(PAGE_SIZE) - 1u) & ~(uint64_t(PAGE_SIZE) - 1u);
        IODeviceMemory *m = IODeviceMemory::withRange(kZapPhys - pageOff, mapSize);
        OSSharedPtr<IOMemoryMap> map(m ? m->map(kIOMapAnywhere | kIOMapWriteCombineCache) : nullptr, OSNoRetain);
        if (m) m->release();
        if (!map) return false;
        volatile uint8_t *region = reinterpret_cast<volatile uint8_t *>(map->getVirtualAddress() + pageOff);
        const uint64_t base = relocate ? lo : kZapPhys;
        for (unsigned i = 0; i < phnum; ++i) {
            if (ph(i, 0) != 1u || ((ph(i, 6) >> 24) & 7u) == 2u || !ph(i, 5)) continue;
            const uint64_t at = uint64_t(ph(i, 3)) - base;
            const uint64_t file = ph(i, 4), mem = ph(i, 5), off = ph(i, 1);
            if (ph(i, 3) < base || at + mem > kZapBytes || file > mem || off + file > size) return false;
            for (uint64_t b = 0; b < file; ++b) region[at + b] = fw[off + b];
            for (uint64_t b = file; b < mem; ++b) region[at + b] = 0u;
        }
        __asm__ volatile("dsb sy" ::: "memory");
    }
    r = scmCall(kScmPil(0x05u), 1u, kGpuPasId, 0, 0);
    if (r.a0 || r.a1) {
        IOLog("NT01 GPU: ZAP auth_and_reset failed a0=%lld a1=%llu\n", (long long)r.a0, (unsigned long long)r.a1);
        return false;
    }
    uint32_t words[2] = {};
    uint32_t fence = 0, seen = 0;
    if (AdrenoPM4Type7(0x66u, 1u, &words[0]) != AdrenoPM4Success) return false;
    if (gRing.submit(words, 2u, &fence) || gRing.wait(fence, &clock, 200000u, &seen)) {
        IOLog("NT01 GPU: CP_SET_SECURE_MODE 0 fence failed\n");
        return false;
    }
    gZapDone = 1u;
    IOLog("NT01 GPU: ZAP authenticated & non-secure mode active\n");
    return true;
}

void publishMetal() {
    const kern_return_t loaded = OSKextLoadKextWithIdentifier("com.apple.iokit.IOGraphicsFamily");
    if (loaded) {
        IOLog("NT01 GPU: IOGraphicsFamily load failed 0x%x\n", loaded);
        return;
    }
    const OSSymbol *sym = OSSymbol::withCString("IOAccelerator");
    const OSMetaClass *parent = sym ? OSMetaClass::getMetaClassWithName(sym) : nullptr;
    OSSafeReleaseNULL(sym);
    if (!parent || parent->getClassSize() != 136u) {
        IOLog("NT01 GPU: IOAccelerator base mismatch\n");
        return;
    }
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) return;
    native_adreno_accelerator_static_init();
    const kern_return_t post = OSMetaClass::postModLoad(handle);
    if (post || native_adreno_accelerator_instance_size() != 136u) {
        IOLog("NT01 GPU: AGXAccelerator registration failed 0x%x\n", post);
        return;
    }
    IOService *accel = native_adreno_accelerator_allocate();
    if (!accel || !accel->init()) {
        OSSafeReleaseNULL(accel);
        return;
    }
    accel->setProperty("MetalPluginName", "NativeAdrenoMetal");
    accel->setProperty("NativeSandboxGrantProcess", "*");
    accel->setProperty("MetalPluginClassName", "NativeAdrenoMetalDevice");
    accel->setProperty("IOGLBundleName", "AppleMetalOpenGLRenderer");
    accel->setProperty("IOGLESBundleName", "AppleMetalGLRenderer");
    accel->setProperty("IOMatchCategory", "IOAccelerator");
    accel->setProperty("model", "Qualcomm Adreno 750");
    accel->setProperty("gpu-core-count", 6u, 32u);

    IOService *attachParent = native_adreno_published_service();
    if (!attachParent) attachParent = IOService::getPlatform();
    IOService *sgx = new IOService;
    bool sgxUp = false;
    if (sgx && sgx->init()) {
        sgx->setName("sgx");
        if (sgx->attach(attachParent)) {
            attachParent = sgx;
            sgxUp = true;
        }
    }
    OSSafeReleaseNULL(sgx);
    if (!accel->attach(attachParent)) {
        accel->release();
        IOLog("NT01 GPU: AGXAccelerator attach failed\n");
        return;
    }
    accel->registerService();
    if (sgxUp) attachParent->registerService();
    nt01_gpu_stats[7] = 1u;
    gDiag.metal_done = 1u;
    gDiag.stage = 11u;
    IOLog("NT01 GPU: AGXAccelerator published (MetalPluginName=NativeAdrenoMetal)\n");
}

void startGraphics() {
    gDiag.stage = 8u;
    gpuSetActlr(false);
    const IOReturn ctx = NativeAdrenoGpuContextBringup(
        reinterpret_cast<volatile uint8_t *>(gSmmuMap->getVirtualAddress()),
        kSmmuWindow, 0u, 2u, 0u, 0u, 1u, 1u, nullptr, &gGpuCtxReport);
    gDiag.gpu_ctx_rc = static_cast<uint32_t>(ctx);
    gDiag.ias = NativeAdrenoGpuContextInputBits();
    gDiag.oas = (gGpuCtxReport.output_bits >= 32u && gGpuCtxReport.output_bits <= 40u)
        ? gGpuCtxReport.output_bits : 36u;
    if (ctx) {
        IOLog("NT01 GPU: GPU SMMU context failed 0x%x step=%u\n", ctx, gGpuCtxReport.step);
        return;
    }
    gpuSetActlr(true);
    if (NativeAdrenoGpuContextBuffers(gGpuBuffers)) {
        IOLog("NT01 GPU: GPU context buffers unavailable\n");
        return;
    }
    for (unsigned i = 0; i < GpuBufferCount; ++i) {
        IODeviceMemory *m = IODeviceMemory::withRange(gGpuBuffers[i].physical, gGpuBuffers[i].bytes);
        if (m) {
            gGpuMaps[i] = OSSharedPtr<IOMemoryMap>(m->map(kIOMapAnywhere | kIOMapWriteCombineCache), OSNoRetain);
            m->release();
        }
        if (!gGpuMaps[i]) {
            IOLog("NT01 GPU: failed to map GPU buffer %u\n", i);
            return;
        }
        gGpuCpu[i] = reinterpret_cast<volatile uint8_t *>(gGpuMaps[i]->getVirtualAddress());
    }
    const uint64_t sqeSize = native_adreno_sqe_firmware_image_size;
    if (sqeSize < 8u || sqeSize - 4u > gGpuBuffers[0].bytes) {
        IOLog("NT01 GPU: bad SQE size %llu\n", (unsigned long long)sqeSize);
        return;
    }
    for (uint64_t i = 4u; i < sqeSize; ++i) gGpuCpu[0][i - 4u] = native_adreno_sqe_firmware_image[i];
    __asm__ volatile("dsb sy" ::: "memory");
    for (uint64_t i = 4u; i < sqeSize; ++i) {
        if (gGpuCpu[0][i - 4u] != native_adreno_sqe_firmware_image[i]) {
            IOLog("NT01 GPU: SQE readback mismatch at %llu\n", (unsigned long long)i);
            return;
        }
    }

    gDiag.stage = 9u;
    const ScmRes scmInit = scmCall(0x42002801ULL, 1ULL, (1u << 0) | (1u << 3), 0, 0);
    gDiag.scm_init_a0 = static_cast<int32_t>(scmInit.a0);
    if (scmInit.a0 && scmInit.a0 != -4) {
        IOLog("NT01 GPU: SCM_GPU_INIT_REGS failed a0=%lld\n", (long long)scmInit.a0);
    }

    a750HwInit();
    gmuWr(kGmuReg(0x23b14u), 0x7u);
    gmuWr(kGmuReg(0x23b10u), 0u);
    __asm__ volatile("dsb sy" ::: "memory");

    const NativeAdrenoRingIo rio{nullptr, ringWrite, ringRead, ringBarrier, nullptr, nullptr};
    const NativeAdrenoRingCache cache{nullptr, ringPublish, ringAcquire};
    native_adreno_fence_phys = gGpuBuffers[2].physical;
    const IOReturn attached = gRing.attach(
        &rio, &cache,
        const_cast<uint8_t *>(gGpuCpu[1]), gGpuBuffers[1].bytes, gGpuBuffers[1].iova,
        const_cast<uint8_t *>(gGpuCpu[2]), gGpuBuffers[2].bytes, gGpuBuffers[2].iova);
    if (attached) {
        gDiag.cp_rc = static_cast<uint32_t>(attached);
        IOLog("NT01 GPU: ring attach failed 0x%x\n", attached);
        return;
    }
    gpuWr64(A740_CP_BV_RB_RPTR_ADDR, gGpuBuffers[2].iova + 8u);
    gpuWr(A740_CP_SQE_CNTL, 1u);

    size_t written = 0;
    const IOReturn list = NativeAdrenoPwrupList::buildA740(
        ringRead, nullptr, const_cast<uint8_t *>(gGpuCpu[3]), gGpuBuffers[3].bytes, &written);
    if (list) {
        gDiag.cp_rc = static_cast<uint32_t>(list);
        IOLog("NT01 GPU: pwrup list failed 0x%x\n", list);
        return;
    }
    __asm__ volatile("dsb sy" ::: "memory");
    const NativeAdrenoCpInitConfig cfg{gGpuBuffers[0].iova, gGpuBuffers[3].iova, 1u};
    uint32_t fence = 0, seen = 0;
    const NativeAdrenoRingClock clock{nullptr, nowUs, ringIdle};
    if (gCpInit.run(&rio, &gRing, &cfg, &fence) || gRing.wait(fence, &clock, 200000u, &seen)) {
        gDiag.cp_rc = static_cast<uint32_t>(kIOReturnTimeout);
        IOLog("NT01 GPU: CP_INIT failed (rbbm=0x%x fault=0x%x)\n", gpuRd(A740_RBBM_STATUS), gpuRd(A740_CP_HW_FAULT));
        return;
    }

    // Smoke-test CP_MEM_WRITE through GPU SMMU bank 0.
    volatile uint32_t *scratch = reinterpret_cast<volatile uint32_t *>(gGpuCpu[4]);
    scratch[0] = 0u;
    __asm__ volatile("dsb sy" ::: "memory");
    uint32_t words[4] = {};
    if (AdrenoPM4Type7(0x3du, 3u, &words[0]) != AdrenoPM4Success) return;
    words[1] = static_cast<uint32_t>(gGpuBuffers[4].iova);
    words[2] = static_cast<uint32_t>(gGpuBuffers[4].iova >> 32);
    words[3] = 0x5e9a750u;
    if (gRing.submit(words, 4u, &fence) || gRing.wait(fence, &clock, 200000u, &seen) || scratch[0] != 0x5e9a750u) {
        gDiag.cp_rc = static_cast<uint32_t>(kIOReturnIOError);
        gDiag.scratch_val = scratch[0];
        IOLog("NT01 GPU: scratch write failed (got=0x%x)\n", scratch[0]);
        return;
    }
    gDiag.cp_rc = 0u;
    gDiag.scratch_val = scratch[0];
    nt01_gpu_stats[5] = 1u;
    IOLog("NT01 GPU: A750 CP_INIT + scratch=0x%x OK\n", scratch[0]);

    const unsigned oas = gDiag.oas;
    if (bootArg("gpu-zap", 1u)) (void)loadZapAndExitSecure(clock, oas);

    uint32_t rb = 0;
    uint64_t router = 0;
    const IOReturn irqRc = armcpu_spi_attach(kGpuIrqIntid, false, gpuIrq, nullptr, &rb, &router);
    gDiag.irq_rc = static_cast<uint32_t>(irqRc);
    gIrqAttached = (irqRc == 0) ? 1u : 0u;
    IOLog("NT01 GPU: SPI 300 (INTID %u) attach=0x%x\n", kGpuIrqIntid, irqRc);

    gDiag.stage = 10u;
    gSubmit = new NativeAdrenoSubmit;
    NativeAdrenoVm *vm = NativeAdrenoGpuContextVm();
    if (!gSubmit || !vm) {
        gDiag.pub_rc = static_cast<uint32_t>(kIOReturnNoMemory);
        IOLog("NT01 GPU: submit/vm unavailable\n");
        return;
    }
    gSubmit->attach(vm, &gRing);
    native_adreno_dram_read32 = dramRead32;
    native_adreno_cached_read32 = cachedRead32;
    native_adreno_line_audit = lineAudit;
    const bool wantOwnedCoh = bootArg("gpu-owned-coherent", 1u) != 0u;
    const bool cohOk = probeCoherence(vm, clock, oas);
    if (cohOk && wantOwnedCoh) {
        native_adreno_io_coherent = 1u;
        native_adreno_owned_coherent = 1u;
        native_adreno_wc_enabled = 0u;
        gDeviceInfo.flags |= NativeAdrenoDeviceCachedCoherent;
    } else {
        native_adreno_io_coherent = 0u;
        native_adreno_owned_coherent = 0u;
        native_adreno_wc_enabled = bootArg("gpu-wc", 1u) ? 1u : 0u;
    }
    const NativeAdrenoTimeIo timerIo{nullptr, timerRead};
    const IOReturn tRc = gTimer.attach(&timerIo, NativeAdrenoTimeCp);
    openCpAperture();
    const unsigned ias = gDiag.ias;
    gDeviceInfo.va_size = ias > 32u ? (1ULL << ias) - GpuClientVaStart : 0ULL;
    native_adreno_set_restart(gpuRestart, nullptr);
    const IOReturn pubRc = native_adreno_publish(
        vm, gSubmit, &gRing, &clock, tRc ? nullptr : &gTimer, &gDeviceInfo, ias, oas);
    gDiag.pub_rc = static_cast<uint32_t>(pubRc);
    if (pubRc) {
        IOLog("NT01 GPU: native_adreno_publish failed 0x%x\n", pubRc);
        return;
    }
    nt01_gpu_stats[6] = 1u;
    IOLog("NT01 GPU: NativeAdreno user-client published (ias=%u oas=%u io_coh=%u owned_coh=%u wc=%u)\n",
          ias, oas, native_adreno_io_coherent, native_adreno_owned_coherent, native_adreno_wc_enabled);
    if (bootArg("gpu-metal", 0u) == 1u) publishMetal();
    if (bootArg("gpu-dcvs", 1u) != 0u &&
        __atomic_exchange_n(&gGpuDcvsStarted, 1u, __ATOMIC_ACQ_REL) == 0u) {
        thread_t dcvsThread = THREAD_NULL;
        if (kernel_thread_start(gpuDcvsWorker, nullptr, &dcvsThread) == KERN_SUCCESS) {
            thread_deallocate(dcvsThread);
        }
    }
}

bool gpuVoteLevel(unsigned targetLevel) {
    if (!gDiag.gx_on) return false;
    uint32_t gx = 3u;
    if (gColdDevice.io.read32(gColdDevice.io.cookie, ShengGmuCore, kGxStatus, &gx) || (gx & 3u)) {
        return false;
    }
    unsigned bw = 1u;
    const unsigned perf = ShengGmuPerfVote(targetLevel, &bw);
    const uint32_t vote[3] = {1u, perf, bw};
    uint32_t out[16] = {}, hfiErr = 0u;
    size_t count = 0u;
    const AdrenoHfiStatus rc = AdrenoHfiExchange(
        &gColdDevice.hfi, 30u, vote, 3u, 1000u, hfiWait, out, 16u, &count, &hfiErr);
    if (rc || hfiErr) return false;
    __atomic_store_n(&nt01_gpu_cur_level, static_cast<uint32_t>(perf), __ATOMIC_RELEASE);
    __atomic_store_n(&nt01_gpu_cur_mhz, (perf < 13u) ? kGpuOppMHz[perf] : 0u, __ATOMIC_RELEASE);
    __atomic_fetch_add(&nt01_gpu_dcvs_changes, 1u, __ATOMIC_RELAXED);
    return true;
}

void gpuDcvsWorker(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "nt01-gpu-dcvs");
    const unsigned minLvl = 1u;
    unsigned maxLvl = bootArg("gpu-dcvs-max", 9u);
    if (maxLvl < 1u) maxLvl = 1u;
    if (maxLvl > 12u) maxLvl = 12u;
    unsigned activeLvl = bootArg("gpu-dcvs-active", 7u);
    if (activeLvl < minLvl) activeLvl = minLvl;
    if (activeLvl > maxLvl) activeLvl = maxLvl;

    uint32_t lastFrames = __atomic_load_n(&native_legacy_transfer_calls, __ATOMIC_RELAXED);
    uint32_t lastIrqs = __atomic_load_n(&gIrqCount, __ATOMIC_RELAXED);
    unsigned quietTicks = 0u;
    unsigned errStreak = 0u;
    IOLog("NT01 GPU: HFI DCVS started (min=%u active=%u max=%u cur=%uMHz)\n",
          minLvl, activeLvl, maxLvl, __atomic_load_n(&nt01_gpu_cur_mhz, __ATOMIC_RELAXED));

    for (;;) {
        assert_wait_timeout(event_t(&gGpuInteractionTime), THREAD_UNINT, 50u, NSEC_PER_MSEC);
        thread_block(THREAD_CONTINUE_NULL);

        const uint64_t now = mach_absolute_time();
        const unsigned cur = __atomic_load_n(&nt01_gpu_cur_level, __ATOMIC_ACQUIRE);
        const uint32_t frames = __atomic_load_n(&native_legacy_transfer_calls, __ATOMIC_RELAXED);
        const uint32_t irqs = __atomic_load_n(&gIrqCount, __ATOMIC_RELAXED);
        const bool busy = (frames != lastFrames) || (irqs != lastIrqs);
        lastFrames = frames;
        lastIrqs = irqs;

        unsigned target = cur ? cur : minLvl;
        if (nt01_display_is_asleep()) {
            target = minLvl;
            quietTicks = 0u;
        } else {
            const uint64_t lastTouch = __atomic_load_n(&gGpuInteractionTime, __ATOMIC_ACQUIRE);
            uint64_t touchAgeNs = UINT64_MAX;
            if (lastTouch != 0ull && now >= lastTouch) {
                absolutetime_to_nanoseconds(now - lastTouch, &touchAgeNs);
            }
            if (touchAgeNs < 1500000000ULL) {
                target = maxLvl;
                quietTicks = 0u;
            } else if (busy) {
                target = activeLvl;
                quietTicks = 0u;
            } else {
                quietTicks = quietTicks + 1u;
                if (quietTicks >= 10u && ((quietTicks - 10u) % 5u) == 0u) {
                    if (cur > 7u) target = 7u;
                    else if (cur > 4u) target = 4u;
                    else if (cur > 2u) target = 2u;
                    else target = minLvl;
                }
            }
        }

        const int32_t gpuDc = nt01_thermal_gpu_deci_c();
        const int32_t cpuDc = nt01_thermal_cpu_max_deci_c();
        int32_t hotDc = NT01_TEMP_NONE_DC;
        if (gpuDc != NT01_TEMP_NONE_DC) hotDc = gpuDc;
        if (cpuDc != NT01_TEMP_NONE_DC && (hotDc == NT01_TEMP_NONE_DC || cpuDc > hotDc)) hotDc = cpuDc;
        if (hotDc != NT01_TEMP_NONE_DC) {
            unsigned cap = maxLvl;
            if (hotDc >= 850) cap = 3u;
            else if (hotDc >= 780) cap = 5u;
            else if (hotDc >= 720) cap = 7u;
            if (target > cap) target = cap;
        }

        if (target != cur) {
            if (gpuVoteLevel(target)) {
                errStreak = 0u;
            } else {
                errStreak = errStreak + 1u;
                if (errStreak >= 5u) {
                    IOLog("NT01 GPU: HFI DCVS stopped after %u errors\n", errStreak);
                    break;
                }
            }
        }
    }
    thread_terminate(current_thread());
}

void finishGpuWorker() {
    nt01_gpu_dump_diag("done");
    if (bootArg("vc-text", 0u) == 1u) {
        while (__atomic_load_n(&native_legacy_transfer_calls, __ATOMIC_ACQUIRE) == 0u) {
            IOSleep(15000);
            if (__atomic_load_n(&native_legacy_transfer_calls, __ATOMIC_ACQUIRE) != 0u) break;
            nt01_gpu_dump_diag("hb");
        }
    }
    thread_terminate(current_thread());
}

void gpuWorker(void *arg, wait_result_t) {
    thread_set_thread_name(current_thread(), "nt01-gpu");
    gMode = static_cast<unsigned>(reinterpret_cast<uintptr_t>(arg));
    if (gMode > 9u) gMode = 9u;
    nt01_gpu_stats[1] = static_cast<uint32_t>(NT01_GPU_BASE);
    nt01_gpu_stats[2] = 0x03d6a000u;
    nt01_gpu_stats[3] = static_cast<uint32_t>(NT01_GPU_SMMU_BASE);
    nt01_gpu_stats[0] = 1u;
    gDiag.stage = 1u;

    if (gMode == 1u) {
        IOLog("NT01 GPU: Adreno750v2 stage=1 GPU=0x%x GMU=0x%x SMMU=0x%x\n",
              nt01_gpu_stats[1], nt01_gpu_stats[2], nt01_gpu_stats[3]);
        finishGpuWorker();
    }

    (void)getScmLock();
    unsigned have = 0;
    for (unsigned w = 0; w < 5u; ++w) {
        IODeviceMemory *m = IODeviceMemory::withRange(kBoardPhys[w], kBoardLen[w]);
        if (m) {
            const IOOptionBits opts = kIOMapAnywhere | kIOMapInhibitCache |
                                      ((w == GPB_WIN_SMMU || w == GPB_WIN_GPU) ? kIOMapReadOnly : 0u);
            gBoardMaps[w] = OSSharedPtr<IOMemoryMap>(m->map(opts), OSNoRetain);
            m->release();
        }
        if (gBoardMaps[w]) {
            gBoardVa[w] = gBoardMaps[w]->getVirtualAddress();
            have |= (1u << w);
        }
    }

    gDiag.stage = 2u;
    const gpb_io io{nullptr, boardRd, boardWr, delayUs};
    gpb_result r{};
    gpb_run(&io, gMode, have, &r);
    nt01_gpu_stats[4] = r.id0;
    gDiag.cx_gdscr = r.cx_gdscr;
    gDiag.smr_valid = r.smr_valid;
    IOLog("NT01 GPU: m=%u gcc=%s cc=%s smmu=%s cx=0x%x->0x%x smr=%u\n",
          gMode, gpb_state_text(r.gcc), gpb_state_text(r.cc), gpb_state_text(r.smmu),
          r.cx_before, r.cx_gdscr, r.smr_valid);
    if (gMode < 4u || r.smmu != GPB_DONE || r.io_error || !gpb_gdsc_on(r.cx_gdscr) || r.smr_valid) {
        finishGpuWorker();
    }

    gDiag.stage = 3u;
    IODeviceMemory *smmuMem = IODeviceMemory::withRange(GPB_SMMU_BASE, kSmmuWindow);
    if (smmuMem) {
        gSmmuMap = OSSharedPtr<IOMemoryMap>(smmuMem->map(kIOMapAnywhere | kIOMapInhibitCache), OSNoRetain);
        smmuMem->release();
    }
    if (!gSmmuMap) {
        gDiag.gmu_ctx_rc = static_cast<uint32_t>(kIOReturnNoMemory);
        IOLog("NT01 GPU: SMMU map failed\n");
        finishGpuWorker();
    }
    const IOReturn gmuCtx = NativeAdrenoGmuContextBringup(
        reinterpret_cast<volatile uint8_t *>(gSmmuMap->getVirtualAddress()),
        kSmmuWindow, 1u, 1u, 2u, 5u, nullptr, &gGmuCtxReport);
    gDiag.gmu_ctx_rc = static_cast<uint32_t>(gmuCtx);
    if (gmuCtx) {
        IOLog("NT01 GPU: GMU SMMU context failed 0x%x step=%u\n", gmuCtx, gGmuCtxReport.step);
        finishGpuWorker();
    }
    if (gMode < 5u) finishGpuWorker();

    gDiag.stage = 4u;
    gpb_gmu_clocks clk{};
    gpb_read_gmu_clocks(&io, &r, &clk);
    if (gMode >= 6u) {
        gpb_gmu_clock_on on{};
        gpb_gmu_clocks_on(&io, &r, &clk, &on);
        gDiag.clk_step = on.step;
        gDiag.clk_fail = on.failed;
        IOLog("NT01 GPU: GMU clocks step=%u fail=%d pll1=0x%x gmu=0x%x\n",
              on.step, on.failed, on.pll1_mode, on.cx_gmu);
        if (on.step != 7u || on.failed) finishGpuWorker();
    }
    if (gMode < 7u) finishGpuWorker();

    gDiag.stage = 5u;
    // Read AOP Command DB and build HFI startup vote table (ACD=0, IFPC=0).
    AdrenoHfiStartupConfig startup{};
    {
        IODeviceMemory *m = IODeviceMemory::withRange(kCmdDbPhys, kCmdDbBytes);
        OSSharedPtr<IOMemoryMap> dbMap(m ? m->map(kIOMapAnywhere | kIOMapInhibitCache | kIOMapReadOnly) : nullptr, OSNoRetain);
        if (m) m->release();
        uint8_t *copy = dbMap ? static_cast<uint8_t *>(IOMallocData(kCmdDbBytes)) : nullptr;
        if (!copy) {
            gDiag.db_rc = -1;
            IOLog("NT01 GPU: command-db unavailable\n");
            finishGpuWorker();
        }
        const volatile uint32_t *src = reinterpret_cast<const volatile uint32_t *>(dbMap->getVirtualAddress());
        uint32_t *dst = reinterpret_cast<uint32_t *>(copy);
        for (size_t i = 0; i < kCmdDbBytes / 4u; ++i) dst[i] = src[i];
        const uint32_t ver = rd32le(copy);
        const uint32_t magic = rd32le(copy + 4u);
        gDiag.db_ver = ver;
        gDiag.db_magic = magic;
        ShengGmuVoteInputs votes{};
        votes.chip_id = kA750ChipId;
        const ShengGmuDbStatus dbRc = (ver == 1u || ver == 2u)
            ? ShengGmuCommandDbInputs(copy, kCmdDbBytes, ver, &votes)
            : ShengGmuDbVersion;
        const AdrenoHfiStartupStatus stRc = (dbRc == ShengGmuDbSuccess)
            ? ShengGmuBuildStartup(&votes, &startup) : AdrenoHfiStartupInvalid;
        gDiag.db_rc = static_cast<int32_t>(dbRc);
        gDiag.db_st_rc = static_cast<int32_t>(stRc);
        IOFreeData(copy, kCmdDbBytes);
        if (stRc != AdrenoHfiStartupSuccess) {
            IOLog("NT01 GPU: HFI vote table failed ver=%u magic=0x%x db=%d st=%d\n", ver, magic, dbRc, stRc);
            finishGpuWorker();
        }
    }

    gDiag.stage = 6u;
    for (unsigned w = 0; w < 5u; ++w) {
        IODeviceMemory *m = IODeviceMemory::withRange(kColdPhys[w], kColdLen[w]);
        if (m) {
            gColdMaps[w] = OSSharedPtr<IOMemoryMap>(m->map(kIOMapAnywhere | kIOMapInhibitCache), OSNoRetain);
            m->release();
        }
        if (!gColdMaps[w]) {
            gDiag.cold_rc = -1;
            IOLog("NT01 GPU: failed to map GMU window %u\n", w);
            finishGpuWorker();
        }
        gColdMmio.windows[w] = {
            reinterpret_cast<volatile unsigned char *>(gColdMaps[w]->getVirtualAddress()),
            kColdPhys[w], kColdLen[w]
        };
    }
    NativeAdrenoGmuPayload payloads[5];
    if (NativeAdrenoGmuContextPayloads(payloads)) {
        gDiag.cold_rc = -2;
        IOLog("NT01 GPU: GMU payloads unavailable\n");
        finishGpuWorker();
    }
    ShengGmuMemory *mem[5] = {
        &gColdConfig.icache, &gColdConfig.dummy, &gColdConfig.debug, &gColdConfig.log, &gColdConfig.hfi
    };
    for (unsigned i = 0; i < 5u; ++i) {
        IODeviceMemory *m = IODeviceMemory::withRange(payloads[i].physical, payloads[i].bytes);
        if (m) {
            gPayloadMaps[i] = OSSharedPtr<IOMemoryMap>(m->map(kIOMapAnywhere | kIOMapWriteCombineCache), OSNoRetain);
            m->release();
        }
        if (!gPayloadMaps[i]) {
            gDiag.cold_rc = -3;
            IOLog("NT01 GPU: failed to map GMU payload %u\n", i);
            finishGpuWorker();
        }
        *mem[i] = {
            reinterpret_cast<volatile uint32_t *>(gPayloadMaps[i]->getVirtualAddress()),
            payloads[i].bytes, payloads[i].iova
        };
    }
    gColdDevice = {};
    if (ShengGmuBindMmio(&gColdMmio, &gColdDevice.io)) {
        gDiag.cold_rc = -4;
        IOLog("NT01 GPU: ShengGmuBindMmio rejected\n");
        finishGpuWorker();
    }
    gColdDevice.services = {nullptr, coldSha256, coldNow, coldWait};
    gColdConfig.chip_id = kA750ChipId;
    gColdConfig.firmware = native_adreno_firmware_image;
    gColdConfig.firmware_bytes = static_cast<size_t>(native_adreno_firmware_image_size);
    gColdConfig.poll_budget = 200u;
    gColdDevice.io.write32(gColdDevice.io.cookie, ShengGmuCore, kAoIrqClr, ~0u);
    gColdDevice.io.write32(gColdDevice.io.cookie, ShengGmuCore, kAoIrqMask, ~kAoFatal);
    gColdDevice.io.barrier(gColdDevice.io.cookie);

    static const ShengGmuStartupLimits limits = {1000u, 100u, 50000u, 2000000u};
    const ShengGmuStatus coldRc = ShengGmuColdStart(&gColdDevice, &gColdConfig, &startup, &limits, &gColdResult);
    gDiag.cold_rc = static_cast<int32_t>(coldRc);
    gDiag.cold_phase = gColdResult.load.phase;
    gDiag.cold_fw = gColdResult.load.firmware_init_result;
    gDiag.cold_hfi = gColdResult.load.hfi_status;
    IOLog("NT01 GPU: GMU cold start st=%d phase=%u prot=%d fw=0x%x hfi=0x%x\n",
          coldRc, gColdResult.load.phase, gColdResult.protocol_status,
          gColdResult.load.firmware_init_result, gColdResult.load.hfi_status);
    if (coldRc != ShengGmuSuccess || gMode < 8u) finishGpuWorker();

    gDiag.stage = 7u;
    ShengGmuIo &gio = gColdDevice.io;
    gio.write32(gio.cookie, ShengGmuCore, kG2hClr, ~0u);
    gio.write32(gio.cookie, ShengGmuCore, kG2hMask, ~(1u << 23));
    gio.barrier(gio.cookie);

    unsigned bw = 1u;
    const unsigned perf = ShengGmuPerfVote(bootArg("gpu-perf", 4u), &bw);
    const uint32_t vote[3] = {1u, perf, bw};
    uint32_t out[16] = {}, hfiErr = 0;
    size_t count = 0;
    const AdrenoHfiStatus voteRc = AdrenoHfiExchange(
        &gColdDevice.hfi, 30u, vote, 3u, 1000u, hfiWait, out, 16u, &count, &hfiErr);
    if (voteRc || hfiErr) {
        gDiag.gx_on = 0u;
        gDiag.gx_after = hfiErr;
        IOLog("NT01 GPU: GX_BW_PERF_VOTE failed rc=%d err=0x%x\n", voteRc, hfiErr);
        finishGpuWorker();
    }
    gio.write32(gio.cookie, ShengGmuCore, kH2gSet, 1u << 30);
    gio.barrier(gio.cookie);
    unsigned polls = 0;
    for (polls = 1u; polls <= 100u; ++polls) {
        uint32_t info = 0;
        gio.read32(gio.cookie, ShengGmuCore, kG2hInfo, &info);
        if (info & (1u << 31)) break;
        IODelay(100);
    }
    gio.write32(gio.cookie, ShengGmuCore, kG2hClr, 1u << 31);
    gio.barrier(gio.cookie);
    uint32_t gxAfter = 3u;
    gio.read32(gio.cookie, ShengGmuCore, kGxStatus, &gxAfter);
    const bool gxOn = (polls <= 100u) && !(gxAfter & 3u);
    gDiag.gx_on = gxOn ? 1u : 0u;
    gDiag.gx_after = gxAfter;
    if (gxOn) {
        __atomic_store_n(&nt01_gpu_cur_level, static_cast<uint32_t>(perf), __ATOMIC_RELEASE);
        __atomic_store_n(&nt01_gpu_cur_mhz, (perf < 13u) ? kGpuOppMHz[perf] : 0u, __ATOMIC_RELEASE);
    }
    IOLog("NT01 GPU: GX power=%u polls=%u gx=0x%x perf=%u/%u\n", gxOn ? 1u : 0u, polls, gxAfter, perf, bw);
    if (gxOn && gMode >= 9u) startGraphics();
    finishGpuWorker();
}

}  // namespace

extern "C" void nt01_scm_lock(void) {
    if (IOLock *lock = getScmLock()) IOLockLock(lock);
}

extern "C" void nt01_scm_unlock(void) {
    if (IOLock *lock = __atomic_load_n(&gScmLock, __ATOMIC_ACQUIRE)) IOLockUnlock(lock);
}

extern "C" void nt01_gpu_dump_diag(const char *tag) {
    const char *label = tag ? tag : "diag";
    const uint32_t rbbm = gDiag.gx_on ? gpuRd(A740_RBBM_STATUS) : 0u;
    const uint32_t fault = gDiag.gx_on ? gpuRd(A740_CP_HW_FAULT) : 0u;
    const uint32_t fsr = gpuFsr();
    IOLog("NT01 GPU[%s]: st=%u cx=%x smr=%u gmuCtx=%x clk=%u/%d db=%x:%x/%d/%d cold=%d/p%u/fw%x/hfi%x gx=%u/%x\n",
          label, gDiag.stage, gDiag.cx_gdscr, gDiag.smr_valid, gDiag.gmu_ctx_rc,
          gDiag.clk_step, gDiag.clk_fail, gDiag.db_ver, gDiag.db_magic, gDiag.db_rc, gDiag.db_st_rc,
          gDiag.cold_rc, gDiag.cold_phase, gDiag.cold_fw, gDiag.cold_hfi, gDiag.gx_on, gDiag.gx_after);
    IOLog("NT01 GPU2[%s]: gpuCtx=%x ias=%u oas=%u actlr=%x scm=%d cp=%x scr=%x rbbm=%x flt=%x fsr=%x coh=%u(%u/%u) zap=%u irq=%x pub=%x mtl=%u ap=%x,%x,%x,%u\n",
          label, gDiag.gpu_ctx_rc, gDiag.ias, gDiag.oas, gDiag.actlr, gDiag.scm_init_a0,
          gDiag.cp_rc, gDiag.scratch_val, rbbm, fault, fsr,
          gDiag.coh_pass, gDiag.coh_nc_hit, gDiag.coh_wb_hit,
          gZapDone, gDiag.irq_rc, gDiag.pub_rc, gDiag.metal_done,
          native_adreno_cp_aperture[0], native_adreno_cp_aperture[1],
          native_adreno_cp_aperture[2], native_adreno_cp_aperture[3]);
    IOLog("NT01 MTL[%s]: add=%d/%d sysv=%d o=%u/%u/%u nr=%u cal=%u sel=%u/%x mk=%u mf=%u/%x r1='%.32s' r2='%.32s'\n",
          label, native_gpu_addon_stage, native_gpu_addon_status, native_gpu_bundle_system_view,
          native_adreno_metal_diag.opens, native_adreno_metal_diag.busy, native_adreno_metal_diag.closes,
          native_adreno_metal_diag.name_reads, native_adreno_metal_diag.calls,
          native_adreno_metal_diag.last_selector, native_adreno_metal_diag.last_status,
          native_adreno_metal_diag.marks_total, native_adreno_mount_fail[0], native_adreno_mount_fail[1],
          native_adreno_metal_diag.report, native_adreno_metal_diag.report2);
}

extern "C" void nt01_gpu_interaction_hint(uint64_t now) {
    uint64_t old = __atomic_load_n(&gGpuInteractionTime, __ATOMIC_RELAXED);
    if (now > old && __atomic_compare_exchange_n(&gGpuInteractionTime, &old, now, false,
                                                  __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {
        thread_wakeup(reinterpret_cast<event_t>(&gGpuInteractionTime));
    }
}

extern "C" void nt01_gpu_power_probe(void) {
    unsigned mode = 0;
    if (!PE_parse_boot_argn("gpu-power", &mode, sizeof(mode)) || mode == 0u || nt01_gpu_stats[0]) {
        return;
    }
    thread_t thread = nullptr;
    if (kernel_thread_start(gpuWorker, reinterpret_cast<void *>(static_cast<uintptr_t>(mode)), &thread) == KERN_SUCCESS) {
        thread_deallocate(thread);
    }
}
