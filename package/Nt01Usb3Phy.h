/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* SM8650 QMP USB3 Combo PHY (0x088e8000) & Type-C orientation GPIO 29 helper for NT01.
 * All MMIO accesses use aligned 32-bit loads/stores + DSB barrier. */
#ifndef NT01_USB3_PHY_H
#define NT01_USB3_PHY_H

#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <stdint.h>
#include "Nt01Hardware.h"

namespace nt01_usb3_phy {

constexpr uint64_t kGccUsbBase = 0x00139000ULL;
constexpr uint64_t kGccPhyBase = 0x00150000ULL;
constexpr uint64_t kQmpBase = NT01_QMP_USB3_PHY_BASE;
constexpr uint64_t kOrientationGpio = NT01_TLMM_BASE + NT01_USB_TYPEC_ORIENT_GPIO * 0x1000ULL;

constexpr unsigned kAux = 0x60u;
constexpr unsigned kCommonAux = 0x64u;
constexpr unsigned kPipe = 0x68u;
constexpr unsigned kPipeSource = 0x6cu;
constexpr unsigned kAuxCommand = 0x70u;
constexpr unsigned kAuxConfiguration = 0x74u;
constexpr unsigned kPhyReset = 0x00u;
constexpr unsigned kCommonReset = 0x08u;
constexpr unsigned kPower = 0x18u;
constexpr unsigned kPowerStatus = 0x1cu;
constexpr unsigned kPcsReset = 0x1c00u;
constexpr unsigned kPcsStatus = 0x1c14u;
constexpr unsigned kPcsPower = 0x1c40u;
constexpr unsigned kPcsStart = 0x1c44u;
constexpr uint32_t kPhyBusy = 1u << 6;
constexpr uint32_t kPowerUpComplete = 1u << 16;
constexpr uint32_t kAuxMask = 0x71fu;

struct Mmio {
    IOMemoryMap *map;
    volatile uint32_t *va;
};

inline void dsb() { __asm__ volatile("dsb sy" ::: "memory"); }

inline bool mapMmio(Mmio &r, uint64_t pa, uint64_t bytes) {
    IODeviceMemory *d = IODeviceMemory::withRange(pa, bytes);
    r.map = d ? d->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    OSSafeReleaseNULL(d);
    r.va = r.map ? reinterpret_cast<volatile uint32_t *>(r.map->getVirtualAddress()) : nullptr;
    return r.va != nullptr;
}

inline void unmapMmio(Mmio &r) {
    if (r.map) { r.map->release(); r.map = nullptr; }
    r.va = nullptr;
}

inline uint32_t rd32(const Mmio &r, unsigned off) { return r.va[off / 4u]; }
inline void wr32(const Mmio &r, unsigned off, uint32_t val) { r.va[off / 4u] = val; dsb(); }
inline void rmw32(const Mmio &r, unsigned off, uint32_t mask, uint32_t val) {
    wr32(r, off, (rd32(r, off) & ~mask) | (val & mask));
}

inline bool waitBits(const Mmio &r, unsigned off, uint32_t mask, uint32_t exp,
                     unsigned tries, unsigned intervalUs) {
    for (unsigned i = 0; i < tries; ++i) {
        const uint32_t v = rd32(r, off);
        if (v == UINT32_MAX) return false;
        if ((v & mask) == exp) return true;
        IODelay(intervalUs);
    }
    return false;
}

struct Setting {
    uint16_t offset;
    uint8_t value;
};

struct MaskedWrite {
    uint16_t offset;
    uint8_t mask;
    uint8_t value;
};

struct RegVal8 {
    uint8_t offset;
    uint8_t value;
};

/* SM8650 eUSB2 HS PHY (hsphy@88e3000, compatible qcom,sm8550-snps-eusb2-phy) for 38.4 MHz TCSR_USB2_CLKREF_EN. */
static constexpr MaskedWrite kSm8650Eusb2Init[] = {
    {0x94, 0x02, 0x02},  /* CFG0: CMN_CTRL_OVERRIDE_EN */
    {0x50, 0x02, 0x02},  /* UTMI_CTRL5: POR */
    {0x54, 0x09, 0x09},  /* HS_PHY_CTRL_COMMON0: PHY_ENABLE, RETENABLEN */
    {0x130, 0x04, 0x04}, /* APB_ACCESS_CMD: APB_LOGIC_RESET */
    {0x98, 0x40, 0x00},  /* UTMI_PHY_CMN_CTRL0: TESTBURNIN */
    {0xb8, 0x01, 0x01},  /* FSEL_SEL */
    {0x54, 0x70, 0x40},  /* FSEL 38.4 MHz */
    {0x5c, 0xff, 0xc8},  /* CFG_CTRL_2: PLL_FB_DIV_7_0 */
    {0x60, 0x0f, 0x00},  /* CFG_CTRL_3: PLL_FB_DIV_11_8 */
    {0x60, 0xf0, 0x00},  /* CFG_CTRL_3: PLL_REF_DIV */
    {0x58, 0xfe, 0x00},  /* CFG_CTRL_1: PLL_CPBIAS_CNTRL */
    {0x68, 0xfc, 0x20},  /* CFG_CTRL_4: PLL_INT_CNTRL 8 */
    {0x68, 0x03, 0x01},  /* CFG_CTRL_4: PLL_GMP_CNTRL */
    {0x6c, 0x1f, 0x10},  /* CFG_CTRL_5: PLL_PROP_CNTRL */
    {0x70, 0x07, 0x00},  /* CFG_CTRL_6: PLL_VCO_CNTRL */
    {0x6c, 0xc0, 0x40},  /* CFG_CTRL_5: PLL_VREF_TUNE */
    {0x64, 0x10, 0x10},  /* HS_PHY_CTRL2: VBUS_DET_EXT_SEL */
    {0x7c, 0x07, 0x00},  /* CFG_CTRL_9: TX pre-emphasis */
    {0x7c, 0x60, 0x40},  /* CFG_CTRL_9: TX rise and fall time */
    {0x7c, 0x18, 0x08},  /* CFG_CTRL_9: source impedance */
    {0x78, 0x38, 0x18},  /* CFG_CTRL_8: HS DC voltage */
    {0x78, 0xc0, 0x00},  /* CFG_CTRL_8: HS crossover */
    {0x64, 0x0c, 0x0c},  /* HS_PHY_CTRL2: USB2_SUSPEND_N_SEL, USB2_SUSPEND_N */
    {0x3c, 0x01, 0x01},  /* UTMI_CTRL0: SLEEPM */
    {0x54, 0x02, 0x02},  /* COMMON0: SIDDQ_SEL */
    {0x54, 0x04, 0x00},  /* COMMON0: SIDDQ */
    {0x50, 0x02, 0x00},  /* UTMI_CTRL5: POR */
    {0x64, 0x08, 0x00},  /* HS_PHY_CTRL2: USB2_SUSPEND_N_SEL */
    {0x94, 0x02, 0x00},  /* CFG0: CMN_CTRL_OVERRIDE_EN */
};

static constexpr RegVal8 kRepeaterTuneDevice[] = {
    {0x51, 0x0d}, {0x53, 0x06}, {0x54, 0x06}, {0x57, 0x03},
};

static constexpr RegVal8 kRepeaterTuneHost[] = {
    {0x51, 0x0d}, {0x53, 0x06}, {0x54, 0x04}, {0x57, 0x03},
};

static constexpr Setting kSm8650QmpInit[] = {
    {0x1000, 0xc0}, {0x1004, 0x01}, {0x1010, 0x02}, {0x1014, 0x16}, {0x1018, 0x36},
    {0x101c, 0x04}, {0x1020, 0x16}, {0x1024, 0x41}, {0x1028, 0x41}, {0x102c, 0x00},
    {0x1030, 0x55}, {0x1034, 0x75}, {0x1038, 0x01}, {0x103c, 0x01}, {0x1048, 0x25},
    {0x104c, 0x02}, {0x1050, 0x5c}, {0x1054, 0x0f}, {0x1058, 0x5c}, {0x105c, 0x0f},
    {0x1060, 0xc0}, {0x1064, 0x01}, {0x1070, 0x02}, {0x1074, 0x16}, {0x1078, 0x36},
    {0x1080, 0x08}, {0x1084, 0x1a}, {0x1088, 0x41}, {0x108c, 0x00}, {0x1090, 0x55},
    {0x1094, 0x75}, {0x1098, 0x01}, {0x10a8, 0x25}, {0x10ac, 0x02}, {0x10bc, 0x0a},
    {0x10c0, 0x01}, {0x10cc, 0x62}, {0x10d0, 0x02}, {0x10e8, 0x0c}, {0x1110, 0x1a},
    {0x1124, 0x14}, {0x1140, 0x04}, {0x1170, 0x20}, {0x1174, 0x16}, {0x11a4, 0xb6},
    {0x11a8, 0x4b}, {0x11ac, 0x37}, {0x11b4, 0x0c}, {0x1234, 0x00}, {0x1238, 0x00},
    {0x123c, 0x1f}, {0x1240, 0x09}, {0x1284, 0xf5}, {0x128c, 0x3f}, {0x1290, 0x3f},
    {0x1294, 0x5f}, {0x12a4, 0x12}, {0x12e4, 0x21}, {0x1408, 0x0a}, {0x1414, 0x06},
    {0x1430, 0x2f}, {0x1434, 0x7f}, {0x143c, 0xff}, {0x1440, 0x0f}, {0x1444, 0x99},
    {0x144c, 0x08}, {0x1450, 0x08}, {0x1454, 0x00}, {0x1458, 0x0a}, {0x1460, 0xa0},
    {0x14d4, 0x54}, {0x14d8, 0x0f}, {0x14dc, 0x13}, {0x14ec, 0x0f}, {0x14f0, 0x4a},
    {0x14f4, 0x0a}, {0x14f8, 0x07}, {0x14fc, 0x00}, {0x1510, 0x47}, {0x151c, 0x04},
    {0x1524, 0x0e}, {0x155c, 0x3f}, {0x1560, 0xbf}, {0x1564, 0xff}, {0x1568, 0xdf},
    {0x156c, 0xed}, {0x1570, 0xdc}, {0x1574, 0x5c}, {0x1578, 0x9f}, {0x157c, 0x1d},
    {0x1580, 0x3d}, {0x15a0, 0x04}, {0x15a4, 0x38}, {0x15a8, 0x0c}, {0x15b0, 0x10},
    {0x15e4, 0x14}, {0x15f8, 0x08}, {0x1634, 0x00}, {0x1638, 0x00}, {0x163c, 0x1f},
    {0x1640, 0x09}, {0x1684, 0xf5}, {0x168c, 0x3f}, {0x1690, 0x3f}, {0x1694, 0x5f},
    {0x16a4, 0x12}, {0x16e4, 0x05}, {0x1808, 0x0a}, {0x1814, 0x06}, {0x1830, 0x2f},
    {0x1834, 0x7f}, {0x183c, 0xff}, {0x1840, 0x0f}, {0x1844, 0x99}, {0x184c, 0x08},
    {0x1850, 0x08}, {0x1854, 0x00}, {0x1858, 0x0a}, {0x1860, 0xa0}, {0x18d4, 0x54},
    {0x18d8, 0x0f}, {0x18dc, 0x13}, {0x18ec, 0x0f}, {0x18f0, 0x4a}, {0x18f4, 0x0a},
    {0x18f8, 0x07}, {0x18fc, 0x00}, {0x1910, 0x47}, {0x191c, 0x04}, {0x1924, 0x0e},
    {0x195c, 0xbf}, {0x1960, 0xbf}, {0x1964, 0xbf}, {0x1968, 0xdf}, {0x196c, 0xfd},
    {0x1970, 0xdc}, {0x1974, 0x5c}, {0x1978, 0x9f}, {0x197c, 0x1d}, {0x1980, 0x3d},
    {0x19a0, 0x04}, {0x19a4, 0x38}, {0x19a8, 0x0c}, {0x19b0, 0x10}, {0x19e4, 0x14},
    {0x19f8, 0x08}, {0x1cc4, 0xc4}, {0x1cc8, 0x89}, {0x1ccc, 0x20}, {0x1cd8, 0x13},
    {0x1cdc, 0x21}, {0x1d88, 0x99}, {0x1d90, 0xe7}, {0x1d94, 0x03}, {0x1db0, 0x0a},
    {0x1dc0, 0x88}, {0x1dc4, 0x13}, {0x1dd0, 0x0c}, {0x1ddc, 0x4b}, {0x1dec, 0x10},
    {0x1f00, 0x68}, {0x1f18, 0xf8}, {0x1f3c, 0x07}, {0x1f40, 0x40}, {0x1f44, 0x00},
};

struct State {
    Mmio gcc, domain, phy;
    bool ready;
    bool reverse;
};

inline bool readOrientation(bool &reverse) {
    Mmio pin = {};
    if (!mapMmio(pin, kOrientationGpio, 0x1000)) return false;
    const uint32_t a = rd32(pin, 4u);
    IODelay(100);
    const uint32_t b = rd32(pin, 4u);
    unmapMmio(pin);
    if (a == UINT32_MAX || b == UINT32_MAX || ((a ^ b) & 1u)) return false;
    reverse = (a & 1u) != 0u;
    return true;
}

inline bool selectPipeClock(volatile uint32_t *qs, bool superspeed) {
    constexpr uint32_t sel = 1u | (1u << 3);
    constexpr uint32_t dis = 1u << 8;
    const uint32_t want = superspeed ? 0u : sel;
    qs[0x08u / 4u] = qs[0x08u / 4u] | dis;
    dsb();
    IODelay(100);
    qs[0x08u / 4u] = (qs[0x08u / 4u] & ~sel) | want;
    dsb();
    IODelay(100);
    qs[0x08u / 4u] = qs[0x08u / 4u] & ~dis;
    dsb();
    return (qs[0x08u / 4u] & (sel | dis)) == want;
}

inline bool tryStart(State &st, volatile uint32_t *qs) {
    if (st.ready) return true;
    const bool haveOri = readOrientation(st.reverse);
    if (!mapMmio(st.gcc, kGccUsbBase, 0x1000) ||
        !mapMmio(st.domain, kGccPhyBase, 0x1000) ||
        !mapMmio(st.phy, kQmpBase, 0x3000)) {
        unmapMmio(st.phy); unmapMmio(st.domain); unmapMmio(st.gcc);
        return false;
    }
    const uint32_t pwr = rd32(st.domain, kPower);
    if (pwr == UINT32_MAX || rd32(st.gcc, kAuxConfiguration) == UINT32_MAX) {
        unmapMmio(st.phy); unmapMmio(st.domain); unmapMmio(st.gcc);
        return false;
    }
    rmw32(st.domain, kPower, 1u, 0u);
    if (!waitBits(st.domain, kPowerStatus, kPowerUpComplete, kPowerUpComplete, 200, 10)) {
        unmapMmio(st.phy); unmapMmio(st.domain); unmapMmio(st.gcc);
        return false;
    }
    rmw32(st.domain, kPower, 1u << 11, 1u << 11);
    if (rd32(st.gcc, kPipe) & 1u) rmw32(st.gcc, kPipe, 1u, 0u);
    rmw32(st.domain, kPhyReset, 1u, 1u);
    rmw32(st.domain, kCommonReset, 1u, 1u);
    IODelay(10);
    rmw32(st.domain, kCommonReset, 1u, 0u);
    rmw32(st.domain, kPhyReset, 1u, 0u);
    if ((rd32(st.gcc, kAuxConfiguration) & kAuxMask) != 1u) {
        rmw32(st.gcc, kAuxConfiguration, kAuxMask, 1u);
        rmw32(st.gcc, kAuxCommand, 1u, 1u);
        if (!waitBits(st.gcc, kAuxCommand, 1u, 0u, 100, 10)) {
            unmapMmio(st.phy); unmapMmio(st.domain); unmapMmio(st.gcc);
            return false;
        }
    }
    rmw32(st.gcc, kAux, 1u, 1u);
    rmw32(st.gcc, kCommonAux, 1u, 1u);
    rmw32(st.gcc, kPipeSource, 3u, 0u);
    rmw32(st.gcc, kPipe, 1u, 1u);
    IODelay(10);

    rmw32(st.phy, 0x08u, 1u, 1u);
    rmw32(st.phy, 0x1cu, 0xfu, 0xfu);
    wr32(st.phy, 0x10u, haveOri ? (st.reverse ? 3u : 2u) : 0u);
    wr32(st.phy, 0x00u, 3u);
    rmw32(st.phy, 0x1cu, 0xcu, 0u);
    rmw32(st.phy, 0x0cu, 3u, 0u);
    rmw32(st.phy, 0x04u, 1u, 0u);
    rmw32(st.phy, kPcsPower, 1u, 1u);
    for (const auto &s : kSm8650QmpInit) wr32(st.phy, s.offset, s.value);
    IODelay(20);
    if (!selectPipeClock(qs, true)) {
        (void)selectPipeClock(qs, false);
        unmapMmio(st.phy); unmapMmio(st.domain); unmapMmio(st.gcc);
        return false;
    }
    rmw32(st.phy, kPcsReset, 1u, 0u);
    rmw32(st.phy, kPcsStart, 3u, 3u);
    IODelay(200);
    st.ready = waitBits(st.phy, kPcsStatus, kPhyBusy, 0u, 50, 200) &&
               waitBits(st.gcc, kPipe, 0x80000001u, 1u, 100, 10);
    if (!st.ready) {
        (void)selectPipeClock(qs, false);
        unmapMmio(st.phy); unmapMmio(st.domain); unmapMmio(st.gcc);
    }
    return st.ready;
}

}  // namespace nt01_usb3_phy

#endif  /* NT01_USB3_PHY_H */
