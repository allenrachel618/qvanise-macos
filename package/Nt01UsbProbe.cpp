// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8650 USB DWC3 OTG / Host driver for NT01 (0x0a600000, SID 0x40, GIC SPI 133 -> INTID 165).
//
// Boot argument `usb`:
//   0   disabled
//   1   read-only DWC3 GSNPSID / GSTS / DCTL snapshot
//   2   full Host mode using native AppleUSBXHCI (427-slot PAC-verified subclass on 26C5035r),
//       Apps SMMU SID 0x40 coherent WB-ISH Stage-1 map, PM8550B eUSB2 repeater (SPMI 0x7fd),
//       and optional QMP USB3 PHY (falls back safely to USB2 High-Speed if unavailable).
//   3   full Device mode using native AppleUSBXDCI (384-slot PAC-verified subclass on 26C5035r),
//       PRTCAPDIR=2, AppleUSBCableType="USBHost", and live DSTS/GSTS telemetry.
//
// Built in NT01_LATE_CPP_SOURCES so OSMetaClass constructors for Nt01UsbHostNub and
// Nt01UsbOtgStatus are deferred and registered explicitly inside nt01_usb_probe().
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include <IOKit/pwr_mgt/IOPM.h>
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/thread.h>
#include <libkern/OSKextLib.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSIterator.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSSymbol.h>
#include <libkern/kernel_mach_header.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>
#include <ptrauth.h>
#include <string.h>
#include "Nt01Hardware.h"
#include "Nt01Rpmh.h"
#include "Nt01Usb3Phy.h"
#include "Nt01UsbOtgAbi.h"
#include "Nt01UsbXdciAbi.h"

extern "C" {
IOReturn armcpu_spi_attach(uint32_t intid, bool edge, void (*handler)(void *), void *context,
                           uint32_t *out_flags, uint64_t *out_token);
IOReturn armcpu_spi_mask(uint32_t intid, bool masked);
IOLock *nt01_rpmh_tcs2_lock(void);
uint32_t nt01_rpmh_irq_update(uintptr_t address, uint32_t mask, uint32_t value);
extern void nt01_usb_meta_init(void) __asm__("__GLOBAL__sub_I_Nt01UsbProbe.cpp");
volatile uint32_t nt01_usb_stats[6];
}

extern kmod_info_t g_kernel_kmod_info;

namespace {

constexpr uint64_t kDwc3Base = NT01_DWC3_BASE;
constexpr uint64_t kDwc3GlobalBase = kDwc3Base + 0xc000ULL;
constexpr uint64_t kQscratchBase = kDwc3Base + 0xf8800ULL;
constexpr uint64_t kSmmuBase = NT01_APPS_SMMU_BASE;
constexpr uint64_t kSmmuBytes = NT01_APPS_SMMU_SIZE;
constexpr uint32_t kUsbIrq = NT01_DWC3_SPI + 32u;  // SPI 133 -> INTID 165
constexpr uint32_t kUsbSid = NT01_DWC3_SMMU_SID;
constexpr uint64_t kGicDistBase = NT01_GICD_BASE;
constexpr uint16_t kVtablePtrDiv = 0xcda1u;
constexpr uint32_t kXhciIrCount = 3u;
constexpr uint32_t kImanPendingEnabled = 3u;
constexpr unsigned kGicBank = kUsbIrq / 32u;
constexpr uint32_t kGicBit = 1u << (kUsbIrq % 32u);
constexpr unsigned kGicIspendr = 0x200u / 4u + kGicBank;
constexpr unsigned kGicIcpendr = 0x280u / 4u + kGicBank;
constexpr unsigned kGicIsactiver = 0x300u / 4u + kGicBank;

constexpr uint32_t kCbSctlr = 0x000u;
constexpr uint32_t kCbTcr2 = 0x010u;
constexpr uint32_t kCbTtbr0 = 0x020u;
constexpr uint32_t kCbTtbr1 = 0x028u;
constexpr uint32_t kCbTcr = 0x030u;
constexpr uint32_t kCbMair0 = 0x038u;
constexpr uint32_t kCbMair1 = 0x03cu;
constexpr uint32_t kCbFsr = 0x058u;
constexpr uint32_t kCbTlbiAsid = 0x610u;
constexpr uint32_t kCbTlbSync = 0x7f0u;
constexpr uint32_t kCbTlbStatus = 0x7f4u;

using nt01_usb3_phy::Mmio;
using nt01_usb3_phy::dsb;
using nt01_usb3_phy::mapMmio;
using nt01_usb3_phy::unmapMmio;

static bool gMetaRegistered;
static uint32_t gUsbMode;
static nt01_usb3_phy::State gUsb3;

// ---- SM8650 RPMh rails, GCC clocks, TCSR clkref, eUSB2 HS PHY & PM8550B repeater ----

bool waitBitsMs(volatile uint32_t *reg, uint32_t mask, uint32_t exp, unsigned ms) {
    for (unsigned i = 0u; i < ms * 10u; ++i) {
        if ((*reg & mask) == exp) return true;
        IODelay(100);
    }
    return (*reg & mask) == exp;
}

bool usbPowerRails(void) {
    uint8_t *db = static_cast<uint8_t *>(IOMallocData(NT01_CMD_DB_SIZE));
    if (!db) return false;
    Mmio dbw = {}, rsc = {};
    bool ok = mapMmio(dbw, NT01_CMD_DB_BASE, NT01_CMD_DB_SIZE) &&
              mapMmio(rsc, NT01_RPMH_RSC_DRV2_BASE, NT01_RPMH_RSC_SIZE);
    if (ok) {
        for (uint32_t i = 0u; i < NT01_CMD_DB_SIZE; i += 4u) {
            const uint32_t w = dbw.va[i / 4u];
            memcpy(db + i, &w, 4u);
        }
        const QcomRscLayout layout = qcom_rsc_layout(rsc.va[0]);
        auto send = [&](uint32_t address, uint32_t value) -> bool {
            IOLock *lock = nt01_rpmh_tcs2_lock();
            if (!lock) return false;
            IOLockLock(lock);
            const uint32_t bit = 1u << NT01_RPMH_SHARED_TCS;
            const uint32_t own = NT01_RPMH_RSC_TCS_OFFSET + NT01_RPMH_SHARED_TCS * layout.tcs_stride;
            const uintptr_t tcsVa = reinterpret_cast<uintptr_t>(rsc.va) + NT01_RPMH_RSC_TCS_OFFSET;
            QcomRpmhWrite writes[16];
            const unsigned n = qcom_rpmh_active_request(
                &layout, NT01_RPMH_SHARED_TCS, &address, &value, 1u, writes, 16u);
            const uint32_t waitMask = rsc.va[(own + layout.wait_for_cmpl) / 4u];
            if (!n || waitMask == UINT32_MAX ||
                (rsc.va[(NT01_RPMH_RSC_TCS_OFFSET + layout.irq_status) / 4u] & bit) ||
                rsc.va[(own + layout.status) / 4u] != 1u) {
                IOLockUnlock(lock);
                return false;
            }
            if (nt01_rpmh_irq_update(tcsVa, bit, bit) == UINT32_MAX) {
                IOLockUnlock(lock);
                return false;
            }
            for (unsigned i = 0u; i + 1u < n; ++i) {
                rsc.va[(NT01_RPMH_RSC_TCS_OFFSET + writes[i].offset) / 4u] = writes[i].value;
            }
            rsc.va[(NT01_RPMH_RSC_TCS_OFFSET + writes[n - 1u].offset) / 4u] = writes[n - 1u].value;
            dsb();
            bool done = false;
            for (unsigned i = 0u; i < 2000u; ++i) {
                if ((rsc.va[(NT01_RPMH_RSC_TCS_OFFSET + layout.irq_status) / 4u] & bit) &&
                    rsc.va[(own + layout.status) / 4u] == 1u) {
                    done = true;
                    break;
                }
                IODelay(10);
            }
            rsc.va[(own + layout.control) / 4u] = 1u << 16u;
            const unsigned m = qcom_rpmh_finish(&layout, NT01_RPMH_SHARED_TCS, writes, 16u);
            for (unsigned i = 0u; i < m; ++i) {
                rsc.va[(NT01_RPMH_RSC_TCS_OFFSET + writes[i].offset) / 4u] = writes[i].value;
            }
            rsc.va[(own + layout.wait_for_cmpl) / 4u] = 0u;
            dsb();
            (void)nt01_rpmh_irq_update(tcsVa, bit, 0u);
            IOLockUnlock(lock);
            return done;
        };
        static const struct { const char *name; uint32_t mv; } kRails[] = {
            {"ldoi1", 880u},
            {"ldoi3", 1200u},
            {"ldog3", 912u},
            {"ldob15", 1800u},
            {"ldob5", 3104u},
        };
        for (unsigned i = 0u; i < sizeof(kRails) / sizeof(kRails[0]) && ok; ++i) {
            QcomRpmhResource res = {};
            if (qcom_cmd_db_find(db, NT01_CMD_DB_SIZE, kRails[i].name, &res) != QcomRpmhOk) {
                IOLog("NT01 USB: cmd-db missing rail %s\n", kRails[i].name);
                ok = false;
                break;
            }
            if (!send(res.address + 8u, 7u) || !send(res.address, kRails[i].mv) || !send(res.address + 4u, 1u)) {
                IOLog("NT01 USB: RPMh vote timeout for %s\n", kRails[i].name);
                ok = false;
                break;
            }
        }
        QcomRpmhResource xo = {};
        if (ok && qcom_cmd_db_find(db, NT01_CMD_DB_SIZE, "xo.lvl", &xo) == QcomRpmhOk) {
            if (!send(xo.address, 3u)) {
                IOLog("NT01 USB: RPMh xo.lvl timeout\n");
                ok = false;
            }
        } else if (ok) {
            IOLog("NT01 USB: cmd-db missing xo.lvl\n");
            ok = false;
        }
        Nt01CmdDbBcm sn2 = {};
        bool sn2Ok = false;
        if (ok && nt01_cmd_db_find_bcm(db, NT01_CMD_DB_SIZE, "SN2", 1, &sn2) == QcomRpmhOk &&
            sn2.unit && sn2.width) {
            const uint64_t x = (((2500000ULL * sn2.width + 15ULL) / 16ULL) * 1000ULL + sn2.unit - 1ULL) / sn2.unit;
            const uint32_t vote = x < 1ULL ? 1u : (x > 0x3fffULL ? 0x3fffu : static_cast<uint32_t>(x));
            sn2Ok = send(sn2.address, (1u << 30) | (1u << 29) | (vote << 14) | vote);
        }
        IOLog("NT01 USB: RPMh rails ok=%u sn2=%u\n", ok ? 1u : 0u, sn2Ok ? 1u : 0u);
    }
    unmapMmio(rsc);
    unmapMmio(dbw);
    IOFreeData(db, NT01_CMD_DB_SIZE);
    return ok;
}

bool usbClocksAndResets(void) {
    Mmio gcc = {}, tcsr = {};
    if (!mapMmio(gcc, NT01_GCC_BASE, 0x60000ULL) ||
        !mapMmio(tcsr, NT01_TCSR_CLKREF_BASE, 0x1000ULL)) {
        unmapMmio(tcsr);
        unmapMmio(gcc);
        return false;
    }
    auto enableGdsc = [&](uint32_t off) -> bool {
        volatile uint32_t *reg = gcc.va + off / 4u;
        *reg = (*reg & ~1u) | (1u << 11);
        dsb();
        return waitBitsMs(reg, 0x80000000u, 0x80000000u, 100u);
    };
    auto enableRcg = [&](uint32_t off, uint32_t cfg) -> bool {
        volatile uint32_t *c = gcc.va + off / 4u;
        if ((c[1] & 0x71fu) == cfg) return true;
        c[1] = (c[1] & ~0x71fu) | cfg;
        dsb();
        c[0] = c[0] | 1u;
        dsb();
        return waitBitsMs(c, 1u, 0u, 10u);
    };
    auto enableBranch = [&](uint32_t off) -> bool {
        volatile uint32_t *reg = gcc.va + off / 4u;
        *reg = *reg | 1u;
        dsb();
        return waitBitsMs(reg, 0x80000000u, 0u, 100u);
    };

    const bool coreGdsc = enableGdsc(0x39004u);
    const bool phyGdsc = enableGdsc(0x50018u);
    bool ok = coreGdsc;
    if (ok) {
        volatile uint32_t *coreBcr = gcc.va + 0x39000u / 4u;
        *coreBcr = *coreBcr | 1u;
        dsb();
        IODelay(20);
        *coreBcr = *coreBcr & ~1u;
        dsb();
        ok = enableRcg(0x3902cu, (1u << 8) | 5u) &&
             enableRcg(0x39044u, 0u) &&
             enableBranch(0x39088u) &&
             enableBranch(0x39018u) &&
             enableBranch(0x3908cu) &&
             enableBranch(0x39024u) &&
             enableBranch(0x39028u);
        if (ok) {
            tcsr.va[NT01_TCSR_USB2_CLKREF_OFF / 4u] = tcsr.va[NT01_TCSR_USB2_CLKREF_OFF / 4u] | 1u;
            tcsr.va[NT01_TCSR_USB3_CLKREF_OFF / 4u] = tcsr.va[NT01_TCSR_USB3_CLKREF_OFF / 4u] | 1u;
            dsb();
            volatile uint32_t *phyBcr = gcc.va + 0x12000u / 4u;
            *phyBcr = *phyBcr | 1u;
            dsb();
            IODelay(150);
            *phyBcr = *phyBcr & ~1u;
            dsb();
        }
    }
    IOLog("NT01 USB: GCC core_gdsc=%u phy_gdsc=%u ok=%u\n",
          coreGdsc ? 1u : 0u, phyGdsc ? 1u : 0u, ok ? 1u : 0u);
    unmapMmio(tcsr);
    unmapMmio(gcc);
    return ok;
}

bool initEusb2Phy(void) {
    Mmio phy = {};
    if (!mapMmio(phy, NT01_EUSB2_PHY_BASE, 0x1000ULL)) return false;
    for (const auto &w : nt01_usb3_phy::kSm8650Eusb2Init) {
        volatile uint32_t *reg = phy.va + w.offset / 4u;
        *reg = (*reg & ~static_cast<uint32_t>(w.mask)) | w.value;
        dsb();
    }
    unmapMmio(phy);
    return true;
}

bool spmiWait(volatile uint32_t *chn) {
    for (unsigned i = 0; i < 1000u; ++i) {
        const uint32_t st = chn[0x8u / 4u];
        if (st & 1u) return (st & 0x1eu) == 0u;
        IODelay(10);
    }
    return false;
}

bool spmiReadByte(volatile uint32_t *obs, uint8_t off, uint8_t *out) {
    obs[0x00u / 4u] = (1u << 27) | (static_cast<uint32_t>(off) << 4);
    dsb();
    if (!spmiWait(obs)) return false;
    *out = static_cast<uint8_t>(obs[6]);
    return true;
}

bool spmiWriteByte(volatile uint32_t *chn, uint8_t off, uint8_t val) {
    chn[0x10u / 4u] = val;
    dsb();
    chn[0x00u / 4u] = static_cast<uint32_t>(off) << 4;
    dsb();
    return spmiWait(chn);
}

bool repeaterEnable(bool host) {
    Mmio core = {}, cnfg = {}, obs = {}, chn = {};
    if (!mapMmio(core, NT01_SPMI_CORE_BASE, 0x3000) ||
        !mapMmio(cnfg, NT01_SPMI_CNFG_BASE, 0x2000)) {
        unmapMmio(core);
        unmapMmio(cnfg);
        return false;
    }
    int apid = -1;
    const uint32_t count = core.va[0x4u / 4u] & 0x7ffu;
    for (uint32_t i = 0; i < count && i < 1024u; ++i) {
        const uint32_t m = core.va[(0x2000u + 4u * i) / 4u];
        if (((m >> 8) & 0xfffu) != NT01_PM8550B_EUSB2_PPID) continue;
        const int owner = static_cast<int>(cnfg.va[i] & 7u);
        if (apid < 0 || owner == 0) apid = static_cast<int>(i);
    }
    bool ok = false;
    uint8_t status = 0u;
    if (apid >= 0) {
        const uint64_t obsBytes = ((0x20ULL * static_cast<uint32_t>(apid + 1)) + 0xfffULL) & ~0xfffULL;
        const uint64_t chnBytes = 0x1000ULL * static_cast<uint32_t>(apid + 1);
        if (mapMmio(obs, NT01_SPMI_OBSRVR_BASE, obsBytes) &&
            mapMmio(chn, NT01_SPMI_CHNLS_BASE, chnBytes)) {
            volatile uint32_t *o = obs.va + (0x20u * static_cast<uint32_t>(apid)) / 4u;
            volatile uint32_t *c = chn.va + (0x1000u * static_cast<uint32_t>(apid)) / 4u;
            ok = spmiWriteByte(c, 0x46u, 0x80u);
            const auto *tune = host ? nt01_usb3_phy::kRepeaterTuneHost
                                    : nt01_usb3_phy::kRepeaterTuneDevice;
            const size_t tuneCount = host
                ? (sizeof(nt01_usb3_phy::kRepeaterTuneHost) / sizeof(nt01_usb3_phy::kRepeaterTuneHost[0]))
                : (sizeof(nt01_usb3_phy::kRepeaterTuneDevice) / sizeof(nt01_usb3_phy::kRepeaterTuneDevice[0]));
            for (size_t i = 0; i < tuneCount && ok; ++i) {
                ok = spmiWriteByte(c, tune[i].offset, tune[i].value);
            }
            const uint8_t force = host ? 0x40u : 0x00u;
            ok = ok && spmiWriteByte(c, 0xe8u, force) && spmiWriteByte(c, 0xedu, force);
            if (ok) {
                IODelay(50);
                ok = spmiReadByte(o, 0x08u, &status) && ((status & 0x80u) != 0u);
            }
        }
    }
    IOLog("NT01 USB: PM8550B eUSB2 repeater host=%u apid=%d st=0x%02x ok=%u\n",
          host ? 1u : 0u, apid, status, ok ? 1u : 0u);
    unmapMmio(chn);
    unmapMmio(obs);
    unmapMmio(cnfg);
    unmapMmio(core);
    return ok;
}

// ---- Apps SMMU Stage-1 coherent WB-ISH map for DWC3 SID 0x40 ----

IOBufferMemoryDescriptor *gSmmuTable;
uint32_t gSmmuSlot = 0xffffffffu;
uint32_t gSmmuBank = 0xffffffffu;

bool mapSmmuCoherent(void) {
    Mmio smmu = {};
    if (!mapMmio(smmu, kSmmuBase, kSmmuBytes)) return false;
    const uint32_t idr0 = smmu.va[0x20u / 4u];
    const uint32_t idr1 = smmu.va[0x24u / 4u];
    const uint32_t idr2 = smmu.va[0x28u / 4u];
    const uint32_t oas = (idr2 >> 4) & 7u;
    unsigned groups = idr0 & 0xffu;
    if (groups > 128u) groups = 128u;
    const unsigned banks = idr1 & 0xffu;
    const unsigned pages = 1u << (((idr1 >> 28) & 7u) + 1u);
    if ((idr1 >> 31) || !groups || banks < 2u || banks > 128u || pages > 128u ||
        (pages + banks) * 4096u > kSmmuBytes) {
        unmapMmio(smmu);
        return false;
    }

    // Reuse ANY exact SMR entry for SID 0x40 (including bypass S2CR); fail on overlapping masks.
    unsigned freeSlot = 0xffffffffu;
    unsigned existingSlot = 0xffffffffu;
    uint64_t usedBanks[2] = {};
    for (unsigned i = 0; i < groups; ++i) {
        const uint32_t smr = smmu.va[(0x800u + 4u * i) / 4u];
        if (!(smr & 0x80000000u)) {
            if (freeSlot == 0xffffffffu) freeSlot = i;
            continue;
        }
        const uint32_t s2cr = smmu.va[(0xc00u + 4u * i) / 4u];
        if (((smr ^ kUsbSid) & 0xffffu & ~((smr >> 16) & 0x7fffu)) == 0u) {
            if ((smr & 0x7fff7fffu) == kUsbSid && existingSlot == 0xffffffffu) {
                existingSlot = i;
            } else {
                IOLog("NT01 USB: SID 0x%x overlaps SMR[%u]=0x%x S2CR=0x%x\n", kUsbSid, i, smr, s2cr);
                unmapMmio(smmu);
                return false;
            }
        }
        if (((s2cr >> 16) & 3u) == 0u) {
            const unsigned bank = s2cr & 0x7fu;
            usedBanks[bank / 64u] |= 1ULL << (bank % 64u);
        }
    }
    gSmmuSlot = (existingSlot != 0xffffffffu) ? existingSlot : freeSlot;
    gSmmuBank = 0xffffffffu;
    if (gSmmuSlot != 0xffffffffu) {
        for (unsigned pass = 0u; pass < 2u && gSmmuBank == 0xffffffffu; ++pass) {
            for (unsigned b = banks - 1u; b-- > 0u;) {
                if ((usedBanks[b / 64u] >> (b % 64u)) & 1ULL) continue;
                volatile uint32_t *cand = smmu.va + (pages + b) * 1024u;
                if (cand[kCbSctlr / 4u] & 1u) continue;
                if (pass == 0u &&
                    (smmu.va[(0x1000u + 4u * b) / 4u] != 0u || smmu.va[(0x1800u + 4u * b) / 4u] != 0u)) {
                    continue;
                }
                gSmmuBank = b;
                break;
            }
        }
    }
    if (gSmmuSlot == 0xffffffffu || gSmmuBank == 0xffffffffu || gSmmuBank >= banks) {
        IOLog("NT01 USB: no SMMU slot/bank available for SID 0x%x\n", kUsbSid);
        unmapMmio(smmu);
        return false;
    }

    if (!gSmmuTable) {
        gSmmuTable = IOBufferMemoryDescriptor::withOptions(
            static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous),
            4096, 4096);
        if (!gSmmuTable || gSmmuTable->prepare() != kIOReturnSuccess) {
            OSSafeReleaseNULL(gSmmuTable);
            unmapMmio(smmu);
            return false;
        }
        auto *table = static_cast<uint64_t *>(gSmmuTable->getBytesNoCopy());
        bzero(table, 4096);
        for (uint64_t i = 2; i < 64; ++i) {
            table[i] = (i << 30) | (1ULL << 10) | (3ULL << 8) | (1ULL << 6) | 1ULL;
        }
        for (uintptr_t at = reinterpret_cast<uintptr_t>(table);
             at < reinterpret_cast<uintptr_t>(table) + 4096; at += 64) {
            __asm__ volatile("dc cvac, %0" :: "r"(at) : "memory");
        }
        dsb();
    }

    volatile uint32_t *cb = smmu.va + (pages + gSmmuBank) * 1024u;
    if (cb[kCbSctlr / 4u] & 1u) {
        IOLog("NT01 USB: SMMU bank %u already active\n", gSmmuBank);
        unmapMmio(smmu);
        return false;
    }
    const uint64_t pa = gSmmuTable->getPhysicalSegment(0, nullptr, 0);
    smmu.va[(0x1800u + 4u * gSmmuBank) / 4u] = 1u;
    smmu.va[(0x1000u + 4u * gSmmuBank) / 4u] = (1u << 16) | (0xfu << 12) | (3u << 8);
    cb[kCbTcr2 / 4u] = oas | (7u << 15);
    cb[kCbTcr / 4u] = 28u | (1u << 8) | (1u << 10) | (3u << 12) | (1u << 23);
    cb[kCbTtbr0 / 4u] = static_cast<uint32_t>(pa);
    cb[kCbTtbr0 / 4u + 1] = static_cast<uint32_t>(pa >> 32);
    cb[kCbTtbr1 / 4u] = 0u;
    cb[kCbTtbr1 / 4u + 1] = 0u;
    cb[kCbMair0 / 4u] = 0xffu;
    cb[kCbMair1 / 4u] = 0u;
    dsb();
    cb[kCbTlbiAsid / 4u] = 0u;
    cb[kCbTlbSync / 4u] = 0u;
    dsb();
    for (unsigned i = 0; i < 1000u && (cb[kCbTlbStatus / 4u] & 1u); ++i) IODelay(10);
    cb[kCbFsr / 4u] = cb[kCbFsr / 4u];
    cb[kCbSctlr / 4u] = 1u | (1u << 1) | (1u << 2) | (1u << 5) | (1u << 12);
    dsb();
    smmu.va[(0xc00u + 4u * gSmmuSlot) / 4u] = gSmmuBank;
    dsb();
    smmu.va[(0x800u + 4u * gSmmuSlot) / 4u] = 0x80000000u | kUsbSid;
    dsb();
    const uint32_t sctlrRb = cb[kCbSctlr / 4u];
    const uint32_t s2crRb = smmu.va[(0xc00u + 4u * gSmmuSlot) / 4u];
    const uint32_t smrRb = smmu.va[(0x800u + 4u * gSmmuSlot) / 4u];
    const bool active = ((sctlrRb & 1u) != 0u) &&
                        ((s2crRb & 0xffu) == gSmmuBank) &&
                        (smrRb == (0x80000000u | kUsbSid));
    IOLog("NT01 USB: SMMU slot=%u bank=%u oas=%u new=%u ok=%u\n",
          gSmmuSlot, gSmmuBank, oas, existingSlot == 0xffffffffu ? 1u : 0u, active ? 1u : 0u);
    unmapMmio(smmu);
    return active;
}

// ---- DWC3 Host mode switch ----

bool switchDwc3ToHost(void) {
    Mmio gbl = {}, scratch = {};
    if (!mapMmio(gbl, kDwc3GlobalBase, 0x2000) ||
        !mapMmio(scratch, kQscratchBase & ~0xfffULL, 0x1000)) {
        unmapMmio(gbl);
        unmapMmio(scratch);
        return false;
    }
    volatile uint32_t *qs = scratch.va + ((kQscratchBase & 0xfffULL) / 4u);
    const uint32_t gsnpsid = gbl.va[0x120u / 4u];
    const uint32_t gver = gbl.va[0x1a0u / 4u];

    gbl.va[0x408u / 4u] = gbl.va[0x408u / 4u] | (1u << 31);
    dsb();
    const uint32_t dctl0 = gbl.va[0x704u / 4u] & ~(0xfu << 5);
    if (dctl0 & (1u << 31)) {
        gbl.va[0x704u / 4u] = dctl0 & ~(1u << 31);
        dsb();
        for (unsigned i = 0; i < 1000u && !(gbl.va[0x70cu / 4u] & (1u << 22)); ++i) IODelay(100);
    }
    qs[0x30u / 4u] = qs[0x30u / 4u] & ~(1u << 24);
    qs[0x10u / 4u] = qs[0x10u / 4u] & ~((1u << 20) | (1u << 28));
    dsb();

    gbl.va[0x2c0u / 4u] = gbl.va[0x2c0u / 4u] & ~((1u << 27) | (1u << 17));
    dsb();
    const bool ssOk = nt01_usb3_phy::tryStart(gUsb3, qs);
    if (!ssOk) {
        (void)nt01_usb3_phy::selectPipeClock(qs, false);
    } else if ((gsnpsid >> 16) == 0x3331u) {
        gbl.va[0x11cu / 4u] = gbl.va[0x11cu / 4u] & ~(1u << 26);
        qs[0x1e4u / 4u] = qs[0x1e4u / 4u] & ~(1u << 5);
        gbl.va[0x1010u / 4u] = (gbl.va[0x1010u / 4u] & ~((0xffu << 16) | 0xffu)) | (6u << 16) | 5u;
        dsb();
    }

    gbl.va[0x704u / 4u] = (gbl.va[0x704u / 4u] & ~((1u << 31) | (0xfu << 5))) | (1u << 30);
    dsb();
    for (unsigned i = 0; i < 250u && (gbl.va[0x704u / 4u] & (1u << 30)); ++i) IOSleep(1);
    IOSleep(50);

    // snps,dis_u2_susphy_quirk, dis_enblslpm, clear UX_EXIT_PX + SUSPHY
    gbl.va[0x200u / 4u] = gbl.va[0x200u / 4u] & ~((1u << 6) | (1u << 8));
    gbl.va[0x2c0u / 4u] = gbl.va[0x2c0u / 4u] & ~((1u << 27) | (1u << 17));
    volatile uint32_t *gctl = gbl.va + (0x110u / 4u);
    *gctl = (*gctl & ~((3u << 12) | (3u << 4))) | (1u << 12);
    gbl.va[0x100u / 4u] = (gbl.va[0x100u / 4u] & 0x0000ffffu) | 0xbbbb0000u;
    gbl.va[0x12cu / 4u] = gbl.va[0x12cu / 4u] | (1u << 14);
    dsb();
    for (unsigned i = 0; i < 100u && (gbl.va[0x118u / 4u] & 3u) != 1u; ++i) IODelay(100);

    const bool ok = ((*gctl >> 12) & 3u) == 1u && (gbl.va[0x118u / 4u] & 3u) == 1u;
    IOLog("NT01 USB: dwc3 host=%u ss=%u id=%08x ver=%08x gctl=%08x gsts=%08x\n",
          ok ? 1u : 0u, ssOk ? 1u : 0u, gsnpsid, gver, *gctl, gbl.va[0x118u / 4u]);
    unmapMmio(scratch);
    unmapMmio(gbl);
    return ok;
}

// ---- Runtime AppleUSBXDCI subclass (384-slot PAC-verified vtable, zero .S stubs) ----

constexpr char kXdciBundle[] = "com.apple.driver.AppleUSBXDCI";

class Nt01XdciMetaClass;
static Nt01XdciMetaClass *gXdciMeta;
static void *gXdciVtable[NT01_XDCI_VTABLE_SLOTS] __attribute__((aligned(16)));
static bool gXdciVtableReady;
static uintptr_t gXdciC2Addr;
static bool (*gXdciOrigStart)(void *, IOService *);
static uint32_t (*gXdciOrigDesiredPower)(void *);
static IOReturn (*gXdciOrigControllerReset)(void *);
static Mmio gQscratch;
static volatile uint32_t gXdciPowerOnCount;
static volatile uint32_t gXdciPowerOffCount;

void vbusOverride(volatile uint32_t *qs, bool on) {
    if (!qs) return;
    volatile uint32_t *ss = qs + 0x30u / 4u;
    volatile uint32_t *hs = qs + 0x10u / 4u;
    const uint32_t ssBits = (1u << 24);
    const uint32_t hsBits = (1u << 20) | (1u << 28);
    if (on) {
        *ss = *ss | ssBits;
        *hs = *hs | hsBits;
    } else {
        *ss = *ss & ~ssBits;
        *hs = *hs & ~hsBits;
    }
    dsb();
}

inline volatile uint32_t *xdciRegs(void *self) {
    return *reinterpret_cast<volatile uint32_t **>(static_cast<uint8_t *>(self) + 0x450u);
}

inline uint32_t xdciRd(void *self, uint32_t off) {
    return xdciRegs(self)[off / 4u];
}

inline void xdciWr(void *self, uint32_t off, uint32_t val) {
    xdciRegs(self)[off / 4u] = val;
    dsb();
}

const OSMetaClass *xdciGetMetaClass(const void *) {
    return reinterpret_cast<const OSMetaClass *>(gXdciMeta);
}

bool xdciStart(void *self, IOService *provider) {
    if (!self || !provider || !gXdciOrigStart) return false;
    IOMemoryMap *map = provider->mapDeviceMemoryWithIndex(0, kIOMapInhibitCache);
    if (!map) return false;
    uint8_t *raw = static_cast<uint8_t *>(self);
    *reinterpret_cast<IOMemoryMap **>(raw + 0x448u) = map;
    *reinterpret_cast<uint64_t *>(raw + 0x450u) = map->getVirtualAddress();
    return gXdciOrigStart(self, provider);
}

bool xdciKeepConfigurations(void *) { return false; }

uint32_t xdciDesiredPower(void *self) {
    return gXdciOrigDesiredPower ? gXdciOrigDesiredPower(self) : 0u;
}

bool xdciTransportActive(void *) { return true; }

IOReturn xdciPowerOn(void *self) {
    __atomic_fetch_add(&gXdciPowerOnCount, 1u, __ATOMIC_RELAXED);
    volatile uint32_t *qs = gQscratch.va ? (gQscratch.va + ((kQscratchBase & 0xfffULL) / 4u)) : nullptr;
    vbusOverride(qs, true);
    if (self && xdciRegs(self)) {
        __atomic_store_n(&nt01_usb_stats[4], xdciRd(self, 0x70cu), __ATOMIC_RELEASE);
    }
    return kIOReturnSuccess;
}

IOReturn xdciPowerOff(void *) {
    __atomic_fetch_add(&gXdciPowerOffCount, 1u, __ATOMIC_RELAXED);
    volatile uint32_t *qs = gQscratch.va ? (gQscratch.va + ((kQscratchBase & 0xfffULL) / 4u)) : nullptr;
    vbusOverride(qs, false);
    return kIOReturnSuccess;
}

void xdciParameters(void *self) {
    auto *fields = reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(self) + 0x2628u);
    fields[0] = 1u;
    fields[1] = 0u;
    fields[2] = 4u;
    fields[3] = 4u;
}

IOReturn xdciControllerReset(void *self) {
    if (!self || !gXdciOrigControllerReset) return kIOReturnNotReady;
    const IOReturn rc = gXdciOrigControllerReset(self);
    __atomic_store_n(&nt01_usb_stats[5], static_cast<uint32_t>(rc), __ATOMIC_RELEASE);
    if (rc != kIOReturnSuccess) return rc;
    auto *fields = reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(self) + 0x2628u);
    const uint32_t gctl = xdciRd(self, 0x110u);
    fields[1] = gctl >> 19;
    xdciWr(self, 0x110u, (gctl & ~(3u << 12)) | (2u << 12) | 1u);
    const uint32_t hw0 = xdciRd(self, 0x140u);
    const uint32_t hw6 = xdciRd(self, 0x158u);
    const uint32_t hw7 = xdciRd(self, 0x15cu);
    const uint32_t mdwidth = ((hw0 >> 8) & 0xffu) | (((hw6 >> 8) & 3u) << 8);
    const uint32_t ram2 = hw7 >> 16;
    uint32_t nump = (ram2 * mdwidth / 8u > 40u) ? ((ram2 * mdwidth / 8u - 40u) / 1024u) : 1u;
    fields[2] = nump > 16u ? 16u : (nump ? nump : 1u);
    xdciWr(self, 0x200u, xdciRd(self, 0x200u) & ~((1u << 6) | (1u << 8)));
    xdciWr(self, 0x2c0u, xdciRd(self, 0x2c0u) & ~(1u << 17));
    if (!gUsb3.ready) xdciWr(self, 0x700u, xdciRd(self, 0x700u) & ~7u);
    return rc;
}

uint32_t xdciPeriodicUsage(void *self) {
    return (*reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(self) + 0x58cu) != 0u) ? 1u : 0u;
}

void xdciPeriodicSet(void *, uint32_t) {}

class Nt01XdciMetaClass : public OSMetaClass {
public:
    Nt01XdciMetaClass(const OSMetaClass *superMeta)
        : OSMetaClass("Nt01Xdci", superMeta, NT01_XDCI_INSTANCE_BYTES) {}
    static void *operator new(size_t, void *p) noexcept { return p; }
    OSObject *alloc() const override {
        if (!gXdciVtableReady || !gXdciC2Addr) return nullptr;
        void *mem = OSObject::operator new(NT01_XDCI_INSTANCE_BYTES);
        if (!mem) return nullptr;
        bzero(mem, NT01_XDCI_INSTANCE_BYTES);
        using C2Fn = void (*)(void *, const OSMetaClass *);
        auto c2 = reinterpret_cast<C2Fn>(ptrauth_sign_unauthenticated(
            reinterpret_cast<void *>(gXdciC2Addr), ptrauth_key_function_pointer, 0));
        c2(mem, this);
        *reinterpret_cast<void **>(mem) = ptrauth_sign_unauthenticated(
            &gXdciVtable[0], ptrauth_key_cxx_vtable_pointer,
            ptrauth_blend_discriminator(mem, kVtablePtrDiv));
        instanceConstructed();
        return reinterpret_cast<OSObject *>(mem);
    }
};

bool buildXdciVtable(const OSMetaClass *meta) {
    if (!meta || meta->getClassSize() != NT01_XDCI_INSTANCE_BYTES) {
        IOLog("NT01 USB: AppleUSBXDCI size mismatch got=%u expect=%u\n",
              meta ? meta->getClassSize() : 0u, NT01_XDCI_INSTANCE_BYTES);
        return false;
    }
    const int64_t slide = static_cast<int64_t>(reinterpret_cast<uintptr_t>(meta)) -
                          static_cast<int64_t>(NT01_XDCI_METACLASS_VA);
    auto *orig = reinterpret_cast<void *const *>(static_cast<intptr_t>(NT01_XDCI_VTABLE_VA) + slide);

    IOService *plat = IOService::getPlatform();
    void **platVt = reinterpret_cast<void **>(ptrauth_auth_data(
        *reinterpret_cast<void **>(plat), ptrauth_key_cxx_vtable_pointer,
        ptrauth_blend_discriminator(plat, kVtablePtrDiv)));
    void *expect = ptrauth_auth_function(
        platVt[NT01_XDCI_SLOT_RELEASE], ptrauth_key_function_pointer,
        ptrauth_blend_discriminator(&platVt[NT01_XDCI_SLOT_RELEASE],
                                    nt01_xdci_slot_diversity[NT01_XDCI_SLOT_RELEASE]));
    void *got = ptrauth_auth_function(
        const_cast<void *>(orig[NT01_XDCI_SLOT_RELEASE]), ptrauth_key_function_pointer,
        ptrauth_blend_discriminator(const_cast<void *>(static_cast<const void *>(&orig[NT01_XDCI_SLOT_RELEASE])),
                                    nt01_xdci_slot_diversity[NT01_XDCI_SLOT_RELEASE]));
    if (expect != got) {
        IOLog("NT01 USB: AppleUSBXDCI vtable self-check mismatch\n");
        return false;
    }

    gXdciC2Addr = static_cast<uintptr_t>(static_cast<int64_t>(NT01_XDCI_C2_VA) + slide);
    for (uint32_t i = 0; i < NT01_XDCI_VTABLE_SLOTS; ++i) {
        const uint16_t div = nt01_xdci_slot_diversity[i];
        void *src = const_cast<void *>(orig[i]);
        gXdciVtable[i] = src ? ptrauth_auth_and_resign(
            src, ptrauth_key_function_pointer,
            ptrauth_blend_discriminator(const_cast<void *>(static_cast<const void *>(&orig[i])), div),
            ptrauth_key_function_pointer,
            ptrauth_blend_discriminator(&gXdciVtable[i], div)) : nullptr;
    }

    auto resignOrig = [&](uint32_t slot) -> void * {
        const uint16_t div = nt01_xdci_slot_diversity[slot];
        return ptrauth_auth_and_resign(
            const_cast<void *>(orig[slot]), ptrauth_key_function_pointer,
            ptrauth_blend_discriminator(const_cast<void *>(static_cast<const void *>(&orig[slot])), div),
            ptrauth_key_function_pointer, 0);
    };
    gXdciOrigStart = reinterpret_cast<bool (*)(void *, IOService *)>(resignOrig(NT01_XDCI_SLOT_START));
    gXdciOrigDesiredPower = reinterpret_cast<uint32_t (*)(void *)>(resignOrig(NT01_XDCI_SLOT_DESIRED_POWER));
    gXdciOrigControllerReset = reinterpret_cast<IOReturn (*)(void *)>(resignOrig(NT01_XDCI_SLOT_CONTROLLER_RESET));

    auto ovr = [](uint32_t slot, void *fn) {
        const uint16_t div = nt01_xdci_slot_diversity[slot];
        gXdciVtable[slot] = ptrauth_auth_and_resign(
            fn, ptrauth_key_function_pointer, 0,
            ptrauth_key_function_pointer,
            ptrauth_blend_discriminator(&gXdciVtable[slot], div));
    };
    ovr(NT01_XDCI_SLOT_GET_META_CLASS, reinterpret_cast<void *>(&xdciGetMetaClass));
    ovr(NT01_XDCI_SLOT_START, reinterpret_cast<void *>(&xdciStart));
    ovr(NT01_XDCI_SLOT_KEEP_CONFIGURATIONS, reinterpret_cast<void *>(&xdciKeepConfigurations));
    ovr(NT01_XDCI_SLOT_DESIRED_POWER, reinterpret_cast<void *>(&xdciDesiredPower));
    ovr(NT01_XDCI_SLOT_TRANSPORT_ACTIVE, reinterpret_cast<void *>(&xdciTransportActive));
    ovr(NT01_XDCI_SLOT_POWER_ON, reinterpret_cast<void *>(&xdciPowerOn));
    ovr(NT01_XDCI_SLOT_POWER_OFF, reinterpret_cast<void *>(&xdciPowerOff));
    ovr(NT01_XDCI_SLOT_PARAMETERS, reinterpret_cast<void *>(&xdciParameters));
    ovr(NT01_XDCI_SLOT_CONTROLLER_RESET, reinterpret_cast<void *>(&xdciControllerReset));
    ovr(NT01_XDCI_SLOT_PERIODIC_USAGE, reinterpret_cast<void *>(&xdciPeriodicUsage));
    ovr(NT01_XDCI_SLOT_PERIODIC_SET, reinterpret_cast<void *>(&xdciPeriodicSet));
    gXdciVtableReady = true;
    return true;
}

// ---- Runtime AppleUSBXHCI subclass (427-slot PAC-verified vtable) ----

class Nt01XhciMetaClass;
static Nt01XhciMetaClass *gXhciMeta;
static void *gXhciVtable[NT01_XHCI_VTABLE_SLOTS] __attribute__((aligned(16)));
static bool gXhciVtableReady;
static volatile uint32_t gOtgIrqCount;
static volatile uint32_t gSecondaryKicks;
static IOSimpleLock *gIrqLock;

const OSMetaClass *xhciGetMetaClass(const void *) {
    return reinterpret_cast<const OSMetaClass *>(gXhciMeta);
}

uint32_t xhciDesiredPower(const void *) { return 3u; }

uint64_t xhciRead64(void *, uint64_t base, uint32_t off) {
    auto *at = reinterpret_cast<volatile uint32_t *>(base + off);
    const uint32_t lo = at[0];
    const uint32_t hi = at[1];
    return static_cast<uint64_t>(lo) | (static_cast<uint64_t>(hi) << 32);
}

void xhciWrite32(void *, uint64_t base, uint32_t off, uint32_t val) {
    const uint32_t pageOff = static_cast<uint32_t>((base + off) & 0xfffu);
    if (pageOff == 0x434u) val &= ~0x0001ffffu;      // dis-u1/u2-entry-quirk
    else if (pageOff == 0x424u) val &= ~(1u << 3);   // usb2-lpm-disable
    else if (pageOff == 0x420u && (val & (1u << 16)) && (((val >> 5) & 0xfu) == 3u)) {
        val &= ~((1u << 16) | (0xfu << 5));
    }
    *reinterpret_cast<volatile uint32_t *>(base + off) = val;
    dsb();
}

void xhciWrite64(void *, uint64_t base, uint32_t off, uint64_t val) {
    auto *at = reinterpret_cast<volatile uint32_t *>(base + off);
    at[1] = static_cast<uint32_t>(val >> 32);
    dsb();
    at[0] = static_cast<uint32_t>(val);
    dsb();
}

struct XhciCtorHelper : public IOService {
    explicit XhciCtorHelper(const OSMetaClass *m) : IOService(m) {}
    static void *operator new(size_t, void *p) noexcept { return p; }
};

constexpr char kXhciBundle[] = "com.apple.driver.usb.AppleUSBXHCI";

kalloc_type_view_t xhciAllocationType(void) {
    auto *kc = static_cast<kernel_mach_header_t *>(PE_get_kc_header(KCKindPrimary));
    if (!kc || kc->magic != MH_MAGIC_64 || kc->filetype != MH_FILESET) return nullptr;
    const auto *cur = reinterpret_cast<const uint8_t *>(kc + 1);
    size_t rem = kc->sizeofcmds;
    for (uint32_t i = 0; i < kc->ncmds; ++i) {
        if (rem < sizeof(load_command)) return nullptr;
        const auto *cmd = reinterpret_cast<const load_command *>(cur);
        if (cmd->cmdsize < sizeof(load_command) || cmd->cmdsize > rem || (cmd->cmdsize & 7u)) return nullptr;
        cur += cmd->cmdsize;
        rem -= cmd->cmdsize;
        if (cmd->cmd != LC_FILESET_ENTRY || cmd->cmdsize < sizeof(fileset_entry_command)) continue;
        const auto *ent = reinterpret_cast<const fileset_entry_command *>(cmd);
        const size_t off = ent->entry_id.offset;
        if (off < sizeof(*ent) || off >= cmd->cmdsize) continue;
        const auto *name = reinterpret_cast<const char *>(ent) + off;
        if (cmd->cmdsize - off < sizeof(kXhciBundle) ||
            memcmp(name, kXhciBundle, sizeof(kXhciBundle)) != 0) continue;
        auto *hdr = reinterpret_cast<kernel_mach_header_t *>(ent->vmaddr);
        if (!hdr || hdr->magic != MH_MAGIC_64) return nullptr;
        const auto *sec = getsectbynamefromheader(hdr, KALLOC_TYPE_SEGMENT, "__kalloc_type");
        if (!sec || !sec->addr || sec->size % sizeof(kalloc_type_view)) return nullptr;
        auto *views = reinterpret_cast<kalloc_type_view_t>(sec->addr);
        for (size_t s = 0; s < sec->size / sizeof(*views); ++s) {
            auto *v = &views[s];
            if (v->kt_zv.zv_name && strcmp(v->kt_zv.zv_name, "site.AppleUSBXHCI") == 0) {
                return kalloc_type_size(v) == NT01_XHCI_INSTANCE_BYTES ? v : nullptr;
            }
        }
    }
    return nullptr;
}

class Nt01XhciMetaClass : public OSMetaClass {
    kalloc_type_view_t const allocType;
public:
    Nt01XhciMetaClass(const OSMetaClass *superMeta, kalloc_type_view_t type)
        : OSMetaClass("Nt01Xhci", superMeta, NT01_XHCI_INSTANCE_BYTES), allocType(type) {}
    static void *operator new(size_t, void *p) noexcept { return p; }
    OSObject *alloc() const override {
        if (!gXhciVtableReady || !allocType) return nullptr;
        void *mem = OSObject_typed_operator_new(allocType, NT01_XHCI_INSTANCE_BYTES);
        if (!mem) return nullptr;
        bzero(mem, NT01_XHCI_INSTANCE_BYTES);
        new (mem) XhciCtorHelper(this);
        *reinterpret_cast<void **>(mem) = ptrauth_sign_unauthenticated(
            &gXhciVtable[0], ptrauth_key_cxx_vtable_pointer,
            ptrauth_blend_discriminator(mem, kVtablePtrDiv));
        instanceConstructed();
        return reinterpret_cast<OSObject *>(mem);
    }
};

bool buildXhciVtable(const OSMetaClass *meta) {
    if (!meta || meta->getClassSize() != NT01_XHCI_INSTANCE_BYTES) return false;
    const int64_t delta = static_cast<int64_t>(NT01_XHCI_VTABLE_VA) -
                          static_cast<int64_t>(NT01_XHCI_METACLASS_VA);
    auto *orig = reinterpret_cast<void *const *>(reinterpret_cast<intptr_t>(meta) + delta);

    IOService *plat = IOService::getPlatform();
    void **platVt = reinterpret_cast<void **>(ptrauth_auth_data(
        *reinterpret_cast<void **>(plat), ptrauth_key_cxx_vtable_pointer,
        ptrauth_blend_discriminator(plat, kVtablePtrDiv)));
    void *expect = ptrauth_auth_function(
        platVt[NT01_XHCI_SLOT_FREE], ptrauth_key_function_pointer,
        ptrauth_blend_discriminator(&platVt[NT01_XHCI_SLOT_FREE],
                                    nt01_xhci_slot_diversity[NT01_XHCI_SLOT_FREE]));
    void *got = ptrauth_auth_function(
        const_cast<void *>(orig[NT01_XHCI_SLOT_FREE]), ptrauth_key_function_pointer,
        ptrauth_blend_discriminator(const_cast<void *>(static_cast<const void *>(&orig[NT01_XHCI_SLOT_FREE])),
                                    nt01_xhci_slot_diversity[NT01_XHCI_SLOT_FREE]));
    if (expect != got) {
        IOLog("NT01 USB: AppleUSBXHCI vtable self-check mismatch\n");
        return false;
    }

    for (uint32_t i = 0; i < NT01_XHCI_VTABLE_SLOTS; ++i) {
        const uint16_t div = nt01_xhci_slot_diversity[i];
        void *src = const_cast<void *>(orig[i]);
        gXhciVtable[i] = src ? ptrauth_auth_and_resign(
            src, ptrauth_key_function_pointer,
            ptrauth_blend_discriminator(const_cast<void *>(static_cast<const void *>(&orig[i])), div),
            ptrauth_key_function_pointer,
            ptrauth_blend_discriminator(&gXhciVtable[i], div)) : nullptr;
    }
    auto ovr = [](uint32_t slot, void *fn) {
        const uint16_t div = nt01_xhci_slot_diversity[slot];
        gXhciVtable[slot] = ptrauth_auth_and_resign(
            fn, ptrauth_key_function_pointer, 0,
            ptrauth_key_function_pointer,
            ptrauth_blend_discriminator(&gXhciVtable[slot], div));
    };
    ovr(NT01_XHCI_SLOT_GET_META_CLASS, reinterpret_cast<void *>(&xhciGetMetaClass));
    ovr(NT01_XHCI_SLOT_DESIRED_POWER, reinterpret_cast<void *>(&xhciDesiredPower));
    ovr(NT01_XHCI_SLOT_READ64, reinterpret_cast<void *>(&xhciRead64));
    ovr(NT01_XHCI_SLOT_WRITE32, reinterpret_cast<void *>(&xhciWrite32));
    ovr(NT01_XHCI_SLOT_WRITE64, reinterpret_cast<void *>(&xhciWrite64));
    gXhciVtableReady = true;
    return true;
}

}  // namespace

// ---- Host Nub & Status IOService (late-registered via __GLOBAL__sub_I) ----

class Nt01UsbHostNub : public IOService {
    OSDeclareDefaultStructors(Nt01UsbHostNub)
    struct Source {
        IOInterruptAction handler;
        OSObject *target;
        void *refCon;
        uint32_t delivered;
        bool running;
    };
    static Nt01UsbHostNub *gActive;
    static bool gSpiAttached;
    static bool gSpiMasked;
    Source sources[kXhciIrCount] = {};
    uint32_t enabledMask = 0;
    const volatile uint32_t *runtime = nullptr;
    const volatile uint32_t *opRegs = nullptr;
    volatile uint32_t *gicDist = nullptr;
    bool softPending = false;

    static void updateSpiMask() {
        const bool iman0Blocked = gActive && gActive->runtime &&
                                  !(gActive->enabledMask & 1u) &&
                                  (gActive->runtime[8u] & kImanPendingEnabled) == kImanPendingEnabled;
        const bool masked = !gActive || !gActive->enabledMask || iman0Blocked;
        if (gSpiAttached && masked != gSpiMasked && !armcpu_spi_mask(kUsbIrq, masked)) {
            gSpiMasked = masked;
        }
    }

    bool pendSecondaryLocked() {
        if (!gicDist || !runtime || gSpiMasked) return false;
        for (unsigned i = 1; i < kXhciIrCount; ++i) {
            if ((enabledMask & (1u << i)) && !sources[i].running &&
                (runtime[8u * (i + 1u)] & kImanPendingEnabled) == kImanPendingEnabled) {
                if (!((gicDist[kGicIspendr] | gicDist[kGicIsactiver]) & kGicBit)) {
                    softPending = true;
                    gicDist[kGicIspendr] = kGicBit;
                    dsb();
                    __atomic_fetch_add(&gSecondaryKicks, 1u, __ATOMIC_RELAXED);
                    return true;
                }
                break;
            }
        }
        return false;
    }

    static void spiIsr(void *) {
        __atomic_fetch_add(&gOtgIrqCount, 1u, __ATOMIC_RELAXED);
        auto st = IOSimpleLockLockDisableInterrupt(gIrqLock);
        Nt01UsbHostNub *nub = gActive;
        if (nub && nub->gicDist && nub->softPending) {
            nub->gicDist[kGicIcpendr] = kGicBit;
            dsb();
            nub->softPending = false;
        }
        IOSimpleLockUnlockEnableInterrupt(gIrqLock, st);

        bool dispatched = false;
        for (unsigned i = 0; i < kXhciIrCount; ++i) {
            st = IOSimpleLockLockDisableInterrupt(gIrqLock);
            nub = gActive;
            if (nub && nub->runtime && (nub->enabledMask & (1u << i)) &&
                (nub->runtime[8u * (i + 1u)] & kImanPendingEnabled) == kImanPendingEnabled) {
                Source &e = nub->sources[i];
                IOInterruptAction h = e.handler;
                OSObject *t = e.target;
                void *r = e.refCon;
                e.running = true;
                ++e.delivered;
                dispatched = true;
                IOSimpleLockUnlockEnableInterrupt(gIrqLock, st);
                h(t, r, nub, static_cast<int>(i));
                st = IOSimpleLockLockDisableInterrupt(gIrqLock);
                e.running = false;
            }
            IOSimpleLockUnlockEnableInterrupt(gIrqLock, st);
        }
        st = IOSimpleLockLockDisableInterrupt(gIrqLock);
        if (!dispatched) updateSpiMask();
        IOSimpleLockUnlockEnableInterrupt(gIrqLock, st);
    }

public:
    static void route(Nt01UsbHostNub *nub, const volatile uint32_t *rt,
                      const volatile uint32_t *op, volatile uint32_t *gic) {
        auto st = IOSimpleLockLockDisableInterrupt(gIrqLock);
        if (nub) {
            nub->runtime = rt;
            nub->opRegs = op;
            nub->gicDist = gic;
            nub->softPending = false;
        }
        gActive = nub;
        updateSpiMask();
        IOSimpleLockUnlockEnableInterrupt(gIrqLock, st);
    }

    static bool pollSecondary() {
        auto st = IOSimpleLockLockDisableInterrupt(gIrqLock);
        Nt01UsbHostNub *nub = gActive;
        bool connected = false;
        if (nub && nub->opRegs) {
            connected = ((nub->opRegs[0x400u / 4u] | nub->opRegs[0x410u / 4u]) & 1u) != 0u;
            if (connected) (void)nub->pendSecondaryLocked();
        }
        IOSimpleLockUnlockEnableInterrupt(gIrqLock, st);
        return connected;
    }

    IOReturn getInterruptType(int source, int *type) override {
        if (static_cast<unsigned>(source) >= kXhciIrCount || !type) return kIOReturnBadArgument;
        *type = kIOInterruptTypeLevel;
        return kIOReturnSuccess;
    }

    IOReturn registerInterrupt(int source, OSObject *t, IOInterruptAction h, void *r) override {
        if (static_cast<unsigned>(source) >= kXhciIrCount || !h || !runtime) return kIOReturnBadArgument;
        if (!gSpiAttached) {
            uint32_t flags = 0;
            uint64_t token = 0;
            if (armcpu_spi_attach(kUsbIrq, false, &Nt01UsbHostNub::spiIsr, nullptr, &flags, &token) != 0)
                return kIOReturnError;
            auto st = IOSimpleLockLockDisableInterrupt(gIrqLock);
            gSpiAttached = true;
            updateSpiMask();
            IOSimpleLockUnlockEnableInterrupt(gIrqLock, st);
        }
        auto st = IOSimpleLockLockDisableInterrupt(gIrqLock);
        sources[source].target = t;
        sources[source].refCon = r;
        sources[source].handler = h;
        IOSimpleLockUnlockEnableInterrupt(gIrqLock, st);
        return kIOReturnSuccess;
    }

    IOReturn unregisterInterrupt(int source) override {
        if (static_cast<unsigned>(source) >= kXhciIrCount) return kIOReturnBadArgument;
        auto st = IOSimpleLockLockDisableInterrupt(gIrqLock);
        enabledMask &= ~(1u << source);
        sources[source].handler = nullptr;
        updateSpiMask();
        IOSimpleLockUnlockEnableInterrupt(gIrqLock, st);
        return kIOReturnSuccess;
    }

    IOReturn enableInterrupt(int source) override {
        if (static_cast<unsigned>(source) >= kXhciIrCount) return kIOReturnBadArgument;
        auto st = IOSimpleLockLockDisableInterrupt(gIrqLock);
        if (sources[source].handler) enabledMask |= (1u << source);
        updateSpiMask();
        if (this == gActive) (void)pendSecondaryLocked();
        IOSimpleLockUnlockEnableInterrupt(gIrqLock, st);
        return kIOReturnSuccess;
    }

    IOReturn disableInterrupt(int source) override {
        if (static_cast<unsigned>(source) >= kXhciIrCount) return kIOReturnBadArgument;
        auto st = IOSimpleLockLockDisableInterrupt(gIrqLock);
        enabledMask &= ~(1u << source);
        updateSpiMask();
        IOSimpleLockUnlockEnableInterrupt(gIrqLock, st);
        return kIOReturnSuccess;
    }
};
OSDefineMetaClassAndStructors(Nt01UsbHostNub, IOService)
Nt01UsbHostNub *Nt01UsbHostNub::gActive = nullptr;
bool Nt01UsbHostNub::gSpiAttached = false;
bool Nt01UsbHostNub::gSpiMasked = false;

class Nt01UsbDeviceNub : public IOService {
    OSDeclareDefaultStructors(Nt01UsbDeviceNub)
    static Nt01UsbDeviceNub *gActive;
    static bool gSpiAttached;
    IOInterruptAction action = nullptr;
    OSObject *target = nullptr;
    void *refCon = nullptr;
    bool enabled = false;

    static void spiIsr(void *) {
        __atomic_fetch_add(&gOtgIrqCount, 1u, __ATOMIC_RELAXED);
        Nt01UsbDeviceNub *self = __atomic_load_n(&gActive, __ATOMIC_ACQUIRE);
        if (self && self->action) self->action(self->target, self->refCon, self, 0);
    }
    void updateMask() {
        if (gSpiAttached && __atomic_load_n(&gActive, __ATOMIC_ACQUIRE) == this) {
            (void)armcpu_spi_mask(kUsbIrq, !enabled);
        }
    }
public:
    static void route(Nt01UsbDeviceNub *nub) {
        if (gSpiAttached) (void)armcpu_spi_mask(kUsbIrq, true);
        __atomic_store_n(&gActive, nub, __ATOMIC_RELEASE);
        if (nub) nub->updateMask();
    }
    IOReturn getInterruptType(int source, int *type) override {
        if (source != 0 || !type) return kIOReturnNoInterrupt;
        *type = kIOInterruptTypeLevel;
        return kIOReturnSuccess;
    }
    IOReturn registerInterrupt(int source, OSObject *owner, IOInterruptAction handler, void *ctx) override {
        if (source != 0 || !handler) return kIOReturnNoInterrupt;
        if (action) return kIOReturnNoResources;
        target = owner;
        refCon = ctx;
        action = handler;
        enabled = false;
        if (!gSpiAttached) {
            uint32_t flags = 0;
            uint64_t token = 0;
            if (armcpu_spi_attach(kUsbIrq, false, &Nt01UsbDeviceNub::spiIsr, nullptr, &flags, &token) != 0) {
                action = nullptr;
                return kIOReturnNoResources;
            }
            gSpiAttached = true;
        }
        updateMask();
        return kIOReturnSuccess;
    }
    IOReturn unregisterInterrupt(int source) override {
        if (source != 0) return kIOReturnNoInterrupt;
        enabled = false;
        updateMask();
        action = nullptr;
        target = nullptr;
        refCon = nullptr;
        return kIOReturnSuccess;
    }
    IOReturn enableInterrupt(int source) override {
        if (source != 0) return kIOReturnNoInterrupt;
        enabled = true;
        updateMask();
        return kIOReturnSuccess;
    }
    IOReturn disableInterrupt(int source) override {
        if (source != 0) return kIOReturnNoInterrupt;
        enabled = false;
        updateMask();
        return kIOReturnSuccess;
    }
};
OSDefineMetaClassAndStructors(Nt01UsbDeviceNub, IOService)
Nt01UsbDeviceNub *Nt01UsbDeviceNub::gActive = nullptr;
bool Nt01UsbDeviceNub::gSpiAttached = false;

static void attachNubPower(IOService *nub) {
    static IOPMPowerState kStates[2] = {
        {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
        {1, kIOPMDeviceUsable, kIOPMPowerOn, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    };
    IOService *platform = IOService::getPlatform();
    if (!nub || !platform) return;
    nub->PMinit();
    platform->joinPMtree(nub);
    if (nub->registerPowerDriver(nub, kStates, 2) == kIOReturnSuccess) {
        nub->makeUsable();
        nub->changePowerStateTo(1);
        nub->changePowerStateToPriv(1);
    }
}

class Nt01UsbOtgStatus : public IOService {
    OSDeclareDefaultStructors(Nt01UsbOtgStatus)
public:
    void publish(uint32_t stage, bool ssReady, uint32_t gsnpsid, uint32_t gsts,
                 uint32_t dctl = 0u, uint32_t dsts = 0u) {
        setProperty("Nt01UsbMode", static_cast<uint64_t>(gUsbMode), 32);
        setProperty("Nt01UsbStage", static_cast<uint64_t>(stage), 32);
        setProperty("Nt01Usb3PhyReady", ssReady);
        setProperty("Nt01Dwc3Gsnpsid", static_cast<uint64_t>(gsnpsid), 32);
        setProperty("Nt01Dwc3Gsts", static_cast<uint64_t>(gsts), 32);
        setProperty("Nt01Dwc3Dctl", static_cast<uint64_t>(dctl), 32);
        setProperty("Nt01Dwc3Dsts", static_cast<uint64_t>(dsts), 32);
        setProperty("Nt01UsbIrqCount", static_cast<uint64_t>(__atomic_load_n(&gOtgIrqCount, __ATOMIC_RELAXED)), 32);
        setProperty("Nt01UsbSecondaryKicks", static_cast<uint64_t>(__atomic_load_n(&gSecondaryKicks, __ATOMIC_RELAXED)), 32);
        setProperty("Nt01XdciPowerOnCount", static_cast<uint64_t>(__atomic_load_n(&gXdciPowerOnCount, __ATOMIC_RELAXED)), 32);
        setProperty("Nt01XdciRc", static_cast<uint64_t>(__atomic_load_n(&nt01_usb_stats[5], __ATOMIC_RELAXED)), 32);
    }
};
OSDefineMetaClassAndStructors(Nt01UsbOtgStatus, IOService)

namespace {

static void secondaryWorker(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "nt01-usb-irq");
    for (;;) {
        IOSleep(Nt01UsbHostNub::pollSecondary() ? 1 : 50);
    }
}

static void pinPortsOn(void) {
    static const char *const kPorts[2] = {"AppleUSB20XHCIPort", "AppleUSB30XHCIPort"};
    for (unsigned c = 0; c < 2u; ++c) {
        OSDictionary *m = IOService::serviceMatching(kPorts[c]);
        OSIterator *it = m ? IOService::getMatchingServices(m) : nullptr;
        while (OSObject *obj = it ? it->getNextObject() : nullptr) {
            if (IOService *p = OSDynamicCast(IOService, obj)) {
                (void)p->setIdleTimerPeriod(0);
                if (p->getPowerState() != 3ul) {
                    (void)p->changePowerStateTo(3);
                    (void)p->changePowerStateToPriv(3);
                }
            }
        }
        OSSafeReleaseNULL(it);
        OSSafeReleaseNULL(m);
    }
}

static void usbWorker(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "nt01-usb");

    // Settle briefly so storage and display finish early registration first.
    if (gUsbMode >= 2u) IOSleep(6000);

    // Bring up SM8650 RPMh rails, GDSCs, GCC clocks, and TCSR clkrefs BEFORE touching 0x0a600000.
    if (!usbPowerRails() || !usbClocksAndResets()) {
        nt01_usb_stats[0] = 0xfffffffeu;
        IOLog("NT01 USB: rails/clocks failed; aborting safely before DWC3 MMIO\n");
        thread_terminate(current_thread());
        return;
    }

    Mmio dwc = {};
    if (!mapMmio(dwc, kDwc3Base, NT01_DWC3_SIZE)) {
        nt01_usb_stats[0] = 0xffffffffu;
        thread_terminate(current_thread());
        return;
    }
    nt01_usb_stats[1] = dwc.va[0xc120u / 4u];
    nt01_usb_stats[2] = dwc.va[0xc118u / 4u];
    nt01_usb_stats[3] = dwc.va[0xc704u / 4u];
    nt01_usb_stats[0] = 1u;
    IOLog("NT01 USB: DWC3 @0x%llx GSNPSID=0x%x GSTS=0x%x DCTL=0x%x mode=%u\n",
          static_cast<unsigned long long>(kDwc3Base),
          nt01_usb_stats[1], nt01_usb_stats[2], nt01_usb_stats[3], gUsbMode);
    if (gUsbMode < 2u) {
        unmapMmio(dwc);
        thread_terminate(current_thread());
        return;
    }

    if (!gMetaRegistered) {
        void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
        if (handle) {
            nt01_usb_meta_init();
            if (OSMetaClass::postModLoad(handle) == kOSReturnSuccess) gMetaRegistered = true;
        }
    }
    if (!gMetaRegistered) {
        IOLog("NT01 USB: deferred OSMetaClass registration failed\n");
        unmapMmio(dwc);
        thread_terminate(current_thread());
        return;
    }

    Nt01UsbOtgStatus *statusSvc = nullptr;
    if (IOService *res = IOService::getResourceService()) {
        statusSvc = OSTypeAlloc(Nt01UsbOtgStatus);
        if (statusSvc && statusSvc->init() && statusSvc->attach(res)) {
            statusSvc->setName("Nt01UsbOtgStatus");
            statusSvc->publish(1u, false, nt01_usb_stats[1], nt01_usb_stats[2]);
            statusSvc->registerService();
        } else {
            OSSafeReleaseNULL(statusSvc);
        }
    }

    if (gUsbMode == 3u) {
        if (!mapSmmuCoherent() || !initEusb2Phy() || !repeaterEnable(false) ||
            !mapMmio(gQscratch, kQscratchBase & ~0xfffULL, 0x1000)) {
            IOLog("NT01 USB: device hardware init aborted\n");
            unmapMmio(gQscratch);
            unmapMmio(dwc);
            thread_terminate(current_thread());
            return;
        }
        volatile uint32_t *qs = gQscratch.va + ((kQscratchBase & 0xfffULL) / 4u);
        const bool ssOk = nt01_usb3_phy::tryStart(gUsb3, qs);
        if (!ssOk) (void)nt01_usb3_phy::selectPipeClock(qs, false);
        dwc.va[0xc110u / 4u] = (dwc.va[0xc110u / 4u] & ~(3u << 12)) | (2u << 12) | 1u;
        dwc.va[0xc200u / 4u] = dwc.va[0xc200u / 4u] & ~((1u << 6) | (1u << 8));
        dwc.va[0xc2c0u / 4u] = dwc.va[0xc2c0u / 4u] & ~(1u << 17);
        dsb();

        (void)OSKextLoadKextWithIdentifier(kXdciBundle);
        const OSSymbol *dsym = OSSymbol::withCString("AppleUSBXDCI");
        const OSMetaClass *xdciMeta = dsym ? OSMetaClass::getMetaClassWithName(dsym) : nullptr;
        OSSafeReleaseNULL(dsym);
        if (!xdciMeta || !buildXdciVtable(xdciMeta)) {
            IOLog("NT01 USB: AppleUSBXDCI subclass unavailable\n");
            unmapMmio(gQscratch);
            unmapMmio(dwc);
            thread_terminate(current_thread());
            return;
        }
        static uint8_t sXdciMetaStorage[sizeof(Nt01XdciMetaClass)] __attribute__((aligned(16)));
        void *dh = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
        if (!dh) {
            unmapMmio(gQscratch);
            unmapMmio(dwc);
            thread_terminate(current_thread());
            return;
        }
        gXdciMeta = new (sXdciMetaStorage) Nt01XdciMetaClass(xdciMeta);
        if (OSMetaClass::postModLoad(dh) != kOSReturnSuccess) {
            IOLog("NT01 USB: Nt01Xdci postModLoad failed\n");
            unmapMmio(gQscratch);
            unmapMmio(dwc);
            thread_terminate(current_thread());
            return;
        }

        Nt01UsbDeviceNub *dnub = OSTypeAlloc(Nt01UsbDeviceNub);
        IODeviceMemory *drange = IODeviceMemory::withRange(kDwc3GlobalBase, 0x1000);
        const OSObject *drangeObj = drange;
        OSArray *dranges = drangeObj ? OSArray::withObjects(&drangeObj, 1) : nullptr;
        OSData *dzero = OSData::withBytes("\0", 1);
        IOService *controller = nullptr;
        bool dstarted = false;
        if (dnub && dnub->init() && dranges && dzero) {
            dnub->setDeviceMemory(dranges);
            dnub->setName("usb-drd0");
            dnub->setProperty("bus-number", dzero);
            dnub->setProperty("configuration-string", const_cast<char *>("standardMuxOnly"), 16);
            dnub->setProperty("u1-init-disable", true);
            dnub->setProperty("u2-init-disable", true);
            if (dnub->attach(IOService::getPlatform())) {
                attachNubPower(dnub);
                dnub->registerService();
                OSObject *obj = gXdciMeta->alloc();
                controller = OSDynamicCast(IOService, obj);
                if (controller && controller->init() && controller->attach(dnub)) {
                    dstarted = controller->start(dnub);
                    if (!dstarted) controller->detach(dnub);
                }
                if (!dstarted) OSSafeReleaseNULL(obj);
            }
        }
        OSSafeReleaseNULL(dranges);
        OSSafeReleaseNULL(drange);
        OSSafeReleaseNULL(dzero);

        if (dstarted && controller && dnub) {
            Nt01UsbDeviceNub::route(dnub);
            IOService::getResourceService()->setProperty("AppleUSBCableType", "USBHost");
            const uint32_t before = __atomic_load_n(&gXdciPowerOnCount, __ATOMIC_RELAXED);
            (void)controller->changePowerStateTo(4);
            for (unsigned w = 0; w < 15u && __atomic_load_n(&gXdciPowerOnCount, __ATOMIC_RELAXED) == before; ++w) {
                IOSleep(10);
            }
            if (__atomic_load_n(&gXdciPowerOnCount, __ATOMIC_RELAXED) == before) {
                (void)controller->powerStateWillChangeTo(kIOPMPowerOn, 4, controller);
                (void)controller->setPowerState(4, controller);
                (void)controller->powerStateDidChangeTo(kIOPMPowerOn, 4, controller);
            }
            __atomic_store_n(&nt01_usb_stats[0], 3u, __ATOMIC_RELEASE);
            IOLog("NT01 USB: AppleUSBXDCI Device controller STARTED (usb3=%u)\n", ssOk ? 1u : 0u);
            unsigned tick = 0u;
            for (;;) {
                const uint32_t gsts = dwc.va[0xc118u / 4u];
                const uint32_t dctl = dwc.va[0xc704u / 4u];
                const uint32_t dsts = dwc.va[0xc70cu / 4u];
                __atomic_store_n(&nt01_usb_stats[2], gsts, __ATOMIC_RELEASE);
                __atomic_store_n(&nt01_usb_stats[3], dctl, __ATOMIC_RELEASE);
                __atomic_store_n(&nt01_usb_stats[4], dsts, __ATOMIC_RELEASE);
                if (statusSvc && (tick % 5u) == 0u) {
                    statusSvc->publish(3u, ssOk, nt01_usb_stats[1], gsts, dctl, dsts);
                }
                ++tick;
                IOSleep(1000);
            }
        }
        IOLog("NT01 USB: AppleUSBXDCI start failed\n");
        unmapMmio(gQscratch);
        unmapMmio(dwc);
        thread_terminate(current_thread());
        return;
    }

    (void)OSKextLoadKextWithIdentifier(kXhciBundle);
    const OSSymbol *sym = OSSymbol::withCString("AppleUSBXHCI");
    const OSMetaClass *xhciMeta = sym ? OSMetaClass::getMetaClassWithName(sym) : nullptr;
    OSSafeReleaseNULL(sym);
    const auto allocType = xhciAllocationType();
    if (!xhciMeta || !allocType || !buildXhciVtable(xhciMeta)) {
        IOLog("NT01 USB: AppleUSBXHCI subclass unavailable\n");
        unmapMmio(dwc);
        thread_terminate(current_thread());
        return;
    }

    static uint8_t sMetaStorage[sizeof(Nt01XhciMetaClass)] __attribute__((aligned(16)));
    void *h = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!h) {
        unmapMmio(dwc);
        thread_terminate(current_thread());
        return;
    }
    gXhciMeta = new (sMetaStorage) Nt01XhciMetaClass(xhciMeta, allocType);
    if (OSMetaClass::postModLoad(h) != kOSReturnSuccess) {
        IOLog("NT01 USB: Nt01Xhci postModLoad failed\n");
        unmapMmio(dwc);
        thread_terminate(current_thread());
        return;
    }

    if (!mapSmmuCoherent() || !initEusb2Phy() || !repeaterEnable(true) || !switchDwc3ToHost()) {
        IOLog("NT01 USB: host hardware init aborted\n");
        unmapMmio(dwc);
        thread_terminate(current_thread());
        return;
    }

    Mmio gic = {};
    if (!mapMmio(gic, kGicDistBase, 0x1000)) {
        unmapMmio(dwc);
        thread_terminate(current_thread());
        return;
    }
    gIrqLock = IOSimpleLockAlloc();
    const uint32_t capLen = dwc.va[0] & 0xffu;
    const uint32_t rtOff = dwc.va[0x18u / 4u] & ~0x1fu;
    Nt01UsbHostNub *nub = OSTypeAlloc(Nt01UsbHostNub);
    IODeviceMemory *range = IODeviceMemory::withRange(kDwc3Base, 0x8000);
    const OSObject *rangeObj = range;
    OSArray *ranges = rangeObj ? OSArray::withObjects(&rangeObj, 1) : nullptr;
    OSData *zero = OSData::withBytes("\0\0\0\0", 4);
    bool started = false;
    if (gIrqLock && nub && nub->init() && ranges && zero &&
        capLen >= 0x20u && !(capLen & 3u) && rtOff && rtOff <= 0x4000u - 0x20u * (kXhciIrCount + 1u)) {
        nub->setDeviceMemory(ranges);
        nub->setName("usb-host0");
        nub->setProperty("bus-number", zero);
        if (nub->attach(IOService::getPlatform())) {
            nub->registerService();
            Nt01UsbHostNub::route(nub, dwc.va + rtOff / 4u, dwc.va + capLen / 4u, gic.va);
            OSObject *obj = gXhciMeta->alloc();
            IOService *host = OSDynamicCast(IOService, obj);
            if (host && host->init() && host->attach(nub)) {
                started = host->start(nub);
                if (!started) host->detach(nub);
            }
            if (!started) {
                Nt01UsbHostNub::route(nullptr, nullptr, nullptr, nullptr);
                OSSafeReleaseNULL(obj);
            }
        }
    }
    OSSafeReleaseNULL(ranges);
    OSSafeReleaseNULL(range);
    OSSafeReleaseNULL(zero);

    if (started) {
        nt01_usb_stats[0] = 2u;
        pinPortsOn();
        if (statusSvc) statusSvc->publish(2u, gUsb3.ready, nt01_usb_stats[1], dwc.va[0xc118u / 4u]);
        thread_t irqTh = nullptr;
        if (kernel_thread_start(secondaryWorker, nullptr, &irqTh) == KERN_SUCCESS) thread_deallocate(irqTh);
        IOLog("NT01 USB: AppleUSBXHCI Host controller STARTED (usb3=%u)\n", gUsb3.ready ? 1u : 0u);
    } else {
        unmapMmio(gic);
        unmapMmio(dwc);
        IOLog("NT01 USB: AppleUSBXHCI start failed\n");
    }
    thread_terminate(current_thread());
}

}  // namespace

extern "C" void nt01_usb_probe(void) {
    unsigned mode = 0;
    if (!PE_parse_boot_argn("usb", &mode, sizeof(mode)) || mode == 0u || nt01_usb_stats[0]) {
        return;
    }
    gUsbMode = mode;
    thread_t thread = nullptr;
    if (kernel_thread_start(usbWorker, nullptr, &thread) == KERN_SUCCESS) {
        thread_deallocate(thread);
    }
}
