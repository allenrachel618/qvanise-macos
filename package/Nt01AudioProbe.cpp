// SPDX-License-Identifier: BSD-2-Clause-Patent
// Quad AW882xx SmartPA (0x34..0x37) probe on GENI I2C0 (0x0098c000, SPI 467) for NT01.
// `audio=1`: verifies I2C0 firmware/clock readiness and probes AW882xx chip ID register 0x00.
#include <IOKit/IOLib.h>
#include <sys/sysctl.h>
#include <string.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include "Nt01Hardware.h"
#include "Nt01GeniI2c.h"
#include "Nt01Aw882xx.h"

extern "C" {
volatile int32_t nt01_audio_stats[8];  // [0] stage, [1] geni_cfg, [2] found_mask, [3..6] chip ids
}

namespace {
uint32_t ioRead(void *ctx, uint32_t reg) {
    return static_cast<volatile uint32_t *>(ctx)[reg / 4u];
}
void ioWrite(void *ctx, uint32_t reg, uint32_t val) {
    static_cast<volatile uint32_t *>(ctx)[reg / 4u] = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

int pollRead16(Nt01GeniI2c *g, volatile uint32_t *se, uint8_t reg, uint16_t *out) {
    if (nt01_geni_i2c_start_read_n(g, reg, 2u) != 0) return -1;
    for (unsigned i = 0; i < 1250u; ++i) {
        const uint32_t st = se[NT01_GENI_M_IRQ_STATUS / 4u];
        if (st) {
            if (st & NT01_GENI_M_TX_WATERMARK) se[NT01_GENI_TX_WATERMARK / 4u] = 0u;
            se[NT01_GENI_M_IRQ_CLEAR / 4u] = st;
            const int res = nt01_geni_i2c_event(g, st);
            if (res == Nt01GeniDone) {
                const uint8_t hi = (uint8_t)(g->rx & 0xffu);
                const uint8_t lo = (uint8_t)((g->rx >> 8u) & 0xffu);
                *out = (uint16_t)(((uint16_t)hi << 8u) | lo);
                return 0;
            }
            if (res == Nt01GeniFailed) return -2;
        }
        IODelay(20);
    }
    (void)nt01_geni_i2c_timeout(g);
    return -3;
}

void audioWorker(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "nt01-audio");
    Nt01Aw882xxDev devs[NT01_AW882XX_COUNT];
    (void)nt01_aw882xx_init_table(devs);
    IODeviceMemory *mem = IODeviceMemory::withRange(NT01_I2C0_BASE, 0x4000ULL);
    IOMemoryMap *map = mem ? mem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (mem) mem->release();
    if (!map) {
        nt01_audio_stats[0] = -1;
        thread_terminate(current_thread());
        return;
    }
    volatile uint32_t *se = reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress());
    uint32_t cfg = 0u;
    int32_t foundMask = 0;
    for (unsigned i = 0; i < NT01_AW882XX_COUNT; ++i) {
        Nt01GeniI2c bus = {};
        const Nt01GeniIo io = {ioRead, ioWrite, (void *)se};
        if (nt01_geni_i2c_prepare(&bus, &io, devs[i].addr, &cfg) != 0) {
            nt01_audio_stats[1] = (int32_t)cfg;
            nt01_audio_stats[0] = -2;
            map->release();
            thread_terminate(current_thread());
            return;
        }
        uint16_t id = 0u;
        if (pollRead16(&bus, se, NT01_AW882XX_REG_ID, &id) == 0 && nt01_aw882xx_is_known_id(id)) {
            devs[i].chip_id = id;
            foundMask |= (1 << (int)i);
        }
        nt01_audio_stats[3u + i] = (int32_t)id;
    }
    nt01_audio_stats[1] = (int32_t)cfg;
    nt01_audio_stats[2] = foundMask;
    nt01_audio_stats[0] = 1;
    IOLog("NT01 Audio: I2C0 cfg=0x%x AW882xx mask=0x%x (rx=0x%x tx=0x%x)\n",
          cfg, (unsigned)foundMask, NT01_AW_RX_PORT_ID, NT01_AW_TX_PORT_ID);
    map->release();
    thread_terminate(current_thread());
}

struct sysctl_oid gAudioDiagOid;
int gAudioDiagRegistered;

int audioDiagSysctl(struct sysctl_oid *, void *, int, struct sysctl_req *req) {
    char buf[256];
    snprintf(buf, sizeof(buf),
             "STAGE=%d CFG=%x MASK=%x ID=%x,%x,%x,%x (audio=1 probes I2C0 AW882xx IDs)",
             (int)nt01_audio_stats[0], (unsigned)nt01_audio_stats[1], (unsigned)nt01_audio_stats[2], (unsigned)nt01_audio_stats[3], (unsigned)nt01_audio_stats[4], (unsigned)nt01_audio_stats[5], (unsigned)nt01_audio_stats[6]);
    return SYSCTL_OUT(req, buf, strlen(buf) + 1u);
}

void registerAudioDiagSysctl() {
    if (gAudioDiagRegistered) return;
    gAudioDiagRegistered = 1;
    gAudioDiagOid.oid_parent = &sysctl__kern_children;
    gAudioDiagOid.oid_number = OID_AUTO;
    gAudioDiagOid.oid_kind = int(CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_OID2);
    gAudioDiagOid.oid_name = "nt01_audio_diag";
    gAudioDiagOid.oid_handler = audioDiagSysctl;
    gAudioDiagOid.oid_fmt = "A";
    gAudioDiagOid.oid_descr = "NT01 Audio probe stats";
    gAudioDiagOid.oid_version = SYSCTL_OID_VERSION;
    sysctl_register_oid(&gAudioDiagOid);
}

}  // namespace

extern "C" void nt01_audio_probe(void) {
    registerAudioDiagSysctl();
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("audio", &enabled, sizeof(enabled)) || enabled == 0u || nt01_audio_stats[0]) {
        return;
    }
    thread_t thread = nullptr;
    if (kernel_thread_start(audioWorker, nullptr, &thread) == KERN_SUCCESS) thread_deallocate(thread);
    else nt01_audio_stats[0] = -3;
}
