// SPDX-License-Identifier: BSD-2-Clause-Patent
// NT01 USB-C dock integration: UCSI (QcomUcsi.h) + Qualcomm AltMode PAN handshake
// multiplexed onto NT01's existing PMIC_RTR_ADSP_APPS GLINK channel (adsp=2).
// Isolation rule: NEVER touch owner 32778 (battery/charger) messages or in_flight state;
// only owners 32779 (UCSI) and 32780 (AltMode) are consumed here. DP link bring-up is
// strictly gated behind boot-arg dock-dp=1; default boots only run UCSI/AltMode + telemetry.
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/kmod.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/sysctl.h>
#include <stdint.h>
#include <string.h>

#include "Nt01Adsp.h"
#include "QcomUcsi.h"
#include "PadDp.h"

extern "C" {
extern volatile uint32_t native_ufs_dpu_state;
extern volatile uint32_t native_ufs_dpu_smmu[24];
extern volatile uint32_t native_legacy_direct[14];
extern volatile uint32_t nt01_usb_stats[6];
}

namespace {

constexpr uint32_t kAltOwner = 32780u;
constexpr uint32_t kMaxTxBytes = 600u;  // matches bumped NT01_ADSP_MAX_MESSAGE (12+528+4=544 fits)

struct TxSlot {
    uint32_t len;
    uint8_t data[kMaxTxBytes];
};

IOLock *gDockLock = nullptr;
Nt01AdspChannel *gPmicChan = nullptr;
volatile uint32_t gLinkUp = 0;
volatile uint32_t gInitDone = 0;
unsigned gDockDpArg = 0;
unsigned gDpUorArg = 0;

struct QcomUcsi gUcsi;
bool gUcsiStarted = false;
uint64_t gNextUcsiTickNs = 0;

bool gAltNeedEnable = false;
bool gAltEnableAcked = false;
uint8_t gAltEnRetries = 0;
uint64_t gNextAltEnNs = 0;
uint64_t gAltPokeDeadlineNs = 0;
bool gAltPokeDone = false;

bool gAltNeedAck = false;
uint32_t gAltAckPort = 0;

uint32_t gAltNotifySeq = 0;
uint16_t gAltSvid = 0;
uint8_t gAltPort = 0, gAltOri = 0, gAltMux = 0;
uint32_t gAltW[4] = {};

uint32_t gAltEnTxCount = 0, gAltAckRxCount = 0, gAltRxCount = 0, gAltAckTxCount = 0, gAltOtherRx = 0;
int32_t gAltLastAckRc = 0;
uint32_t gAltLastOp = 0;

TxSlot gTxQ[24];
uint32_t gTxHead = 0, gTxCount = 0;
uint32_t gTxDropped = 0, gTxSent = 0;

struct sysctl_oid gDpDiagOid, gDpuDiagOid;
int gDpDiagReg = 0;

uint64_t nowNs(void) {
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns;
}

bool pushTxLocked(const uint8_t *data, uint32_t len) {
    if (!data || !len || len > kMaxTxBytes || gTxCount >= 24u) {
        gTxDropped++;
        return false;
    }
    uint32_t tail = (gTxHead + gTxCount) % 24u;
    gTxQ[tail].len = len;
    memcpy(gTxQ[tail].data, data, len);
    gTxCount++;
    return true;
}

void handleUcsiLocked(const uint8_t *data, uint32_t length) {
    uint8_t out[kMaxTxBytes];
    uint32_t n = ucsi_receive(&gUcsi, data, length, out);
    if (n && n <= sizeof(out)) pushTxLocked(out, n);
}

void handleAltLocked(const uint8_t *data, uint32_t bytes) {
    if (bytes < 12u) return;
    uint32_t hdr2 = (uint32_t)data[8] | ((uint32_t)data[9] << 8) | ((uint32_t)data[10] << 16) | ((uint32_t)data[11] << 24);
    const uint32_t op = hdr2 & 0xffu;
    const uint16_t svid = static_cast<uint16_t>(hdr2 >> 16);
    gAltLastOp = hdr2;
    if (op == 0x15u) {
        gAltEnableAcked = true;
        gAltAckRxCount++;
        if (bytes >= 16u) {
            int32_t rc = 0;
            memcpy(&rc, data + 12, sizeof(rc));
            gAltLastAckRc = rc;
        }
        return;
    }
    if ((op == 0x16u || op == 0x13u) && bytes >= 16u) {
        if (op == 0x16u) {
            gAltPort = data[12];
            gAltOri = data[13];
            gAltMux = data[14];
        } else {
            uint32_t notif = 0;
            memcpy(&notif, data + 12, 4);
            gAltPort = static_cast<uint8_t>(notif & 0xffu);
            gAltOri = static_cast<uint8_t>((notif >> 8) & 0xffu);
            gAltMux = static_cast<uint8_t>((notif >> 16) & 0xffu);
        }
        uint32_t w[4] = {};
        const uint32_t copyLen = bytes > 28u ? 16u : (bytes - 12u);
        memcpy(w, data + 12, copyLen);
        gAltSvid = svid;
        memcpy(gAltW, w, sizeof(w));
        gAltNotifySeq++;
        gAltRxCount++;
        gAltNeedAck = true;
        gAltAckPort = gAltPort;
    } else {
        gAltOtherRx++;
    }
}

extern "C" unsigned opd2404_dp_compact(char *out, unsigned cap);

int dpDiagSysctl(struct sysctl_oid *, void *, int, struct sysctl_req *req) {
    char buf[1100];
    char dp[520];
    IOLockLock(gDockLock);
    const uint32_t uState = static_cast<uint32_t>(gUcsi.state);
    const uint32_t uVer = gUcsi.version;
    const uint32_t uSt = gUcsi.status;
    const int uConn = gUcsi.connected, uUsb = gUcsi.usb, uPart = gUcsi.partner;
    const uint32_t uChg = gUcsi.changes, uErr = gUcsi.errors;
    const uint32_t tSent = gTxSent, tDrop = gTxDropped;
    IOLockUnlock(gDockLock);

    unsigned dl = opd2404_dp_compact(dp, sizeof(dp));
    int n = snprintf(buf, sizeof(buf),
        "UCSI st=%u/9 ver=%#x stat=%#x conn=%d usb=%d part=%d opm=%u chg=%u err=%u | ALT en=%u ack=%u(rc=%d) rx=%u acktx=%u svid=%#x ori=%u mux=%u | tx=%u/%u up=%u\n%s",
        uState, uVer, uSt, uConn, uUsb, uPart, (uSt >> 16) & 7u, uChg, uErr,
        gAltEnTxCount, gAltAckRxCount, static_cast<int>(gAltLastAckRc), gAltRxCount, gAltAckTxCount,
        gAltSvid, gAltOri, gAltMux, tSent, tDrop, __atomic_load_n(&gLinkUp, __ATOMIC_RELAXED), dp);
    (void)dl;
    if (n < 0 || n >= static_cast<int>(sizeof(buf))) n = static_cast<int>(sizeof(buf)) - 1;
    return SYSCTL_OUT(req, buf, static_cast<size_t>(n) + 1);
}

int dpuDiagSysctl(struct sysctl_oid *, void *, int, struct sysctl_req *req) {
    char buf[1024];
    uint32_t d[14];
    for (int i = 0; i < 14; ++i) d[i] = native_legacy_direct[i];
    uint32_t u[6];
    for (int i = 0; i < 6; ++i) u[i] = nt01_usb_stats[i];
    uint32_t s0 = native_ufs_dpu_smmu[0], s4 = native_ufs_dpu_smmu[4], s6 = native_ufs_dpu_smmu[6],
             s7 = native_ufs_dpu_smmu[7], s9 = native_ufs_dpu_smmu[9];
    int n = snprintf(buf, sizeof(buf),
        "DPU state=0x%08x smmu[0]=0x%08x smr(bank|smr)=0x%08x s2cr=0x%08x cbar=0x%08x sctlr=0x%08x\n"
        "DIR direct_flips=%u maps=%u map_fail=%u late_latch=%u max_latch_us=%u refuse=%u fence_wait=%u copy_path_swaps=%u blank=%u r10=%u\n"
        "USB stats[0..5]=%08x %08x %08x %08x %08x %08x\n",
        native_ufs_dpu_state, s0, s4, s6, s7, s9,
        d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7], d[8], d[10],
        u[0], u[1], u[2], u[3], u[4], u[5]);
    if (n < 0 || n >= static_cast<int>(sizeof(buf))) n = static_cast<int>(sizeof(buf)) - 1;
    return SYSCTL_OUT(req, buf, static_cast<size_t>(n) + 1);
}

void registerSysctls(void) {
    if (!__sync_bool_compare_and_swap(&gDpDiagReg, 0, 1)) return;
    gDpuDiagOid.oid_parent = &sysctl__kern_children;
    gDpuDiagOid.oid_number = OID_AUTO;
    gDpuDiagOid.oid_kind = int(CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_OID2);
    gDpuDiagOid.oid_name = "nt01_dpu_diag";
    gDpuDiagOid.oid_handler = dpuDiagSysctl;
    gDpuDiagOid.oid_fmt = "A";
    gDpuDiagOid.oid_descr = "NT01 DPU direct scanout and USB stats";
    gDpuDiagOid.oid_version = SYSCTL_OID_VERSION;
    sysctl_register_oid(&gDpuDiagOid);

    gDpDiagOid.oid_parent = &sysctl__kern_children;
    gDpDiagOid.oid_number = OID_AUTO;
    gDpDiagOid.oid_kind = int(CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_OID2);
    gDpDiagOid.oid_name = "nt01_dp_diag";
    gDpDiagOid.oid_handler = dpDiagSysctl;
    gDpDiagOid.oid_fmt = "A";
    gDpDiagOid.oid_descr = "NT01 UCSI, AltMode and DisplayPort diagnostics";
    gDpDiagOid.oid_version = SYSCTL_OID_VERSION;
    sysctl_register_oid(&gDpDiagOid);
}

void dockWorker(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "nt01-dock-ucsi");
    uint32_t lastFwdSeq = 0;
    unsigned uorRetries = 0;
    uint32_t uorGen = 0;
    unsigned manualTpgTries = 0;
    uint64_t nextManualTpgNs = nowNs() + 45000000000ULL;

    for (;;) {
        IOSleep(50u);
        Nt01AdspChannel *chan = gPmicChan;
        const uint32_t linkUp = __atomic_load_n(&gLinkUp, __ATOMIC_ACQUIRE);
        const uint64_t tNow = nowNs();

        // 1. Flush queued RX-thread UCSI responses.
        if (chan && linkUp) {
            for (unsigned i = 0; i < 4u; ++i) {
                TxSlot slot;
                IOLockLock(gDockLock);
                if (!gTxCount) { IOLockUnlock(gDockLock); break; }
                slot = gTxQ[gTxHead];
                gTxHead = (gTxHead + 1u) % 24u;
                gTxCount--;
                IOLockUnlock(gDockLock);
                if (nt01_adsp_send(chan, slot.data, slot.len) == 0) {
                    __atomic_add_fetch(&gTxSent, 1u, __ATOMIC_RELAXED);
                } else {
                    // Queue full on ADSP side: retry once after a short pause, else count drop.
                    IOSleep(5u);
                    if (nt01_adsp_send(chan, slot.data, slot.len) == 0)
                        __atomic_add_fetch(&gTxSent, 1u, __ATOMIC_RELAXED);
                    else
                        __atomic_add_fetch(&gTxDropped, 1u, __ATOMIC_RELAXED);
                }
            }
        }

        if (!chan || !linkUp) {
            IOSleep(100u);
            continue;
        }

        // 2. AltMode PAN enable handshake (non-blocking queue send from worker thread).
        if (gAltNeedEnable && tNow >= gNextAltEnNs && gAltEnRetries < 8u) {
            uint8_t req[24];
            uint32_t hdr[6] = {kAltOwner, 1u, 0x15u, 0x10u, 0u, 0u};
            memcpy(req, hdr, sizeof(req));
            if (nt01_adsp_send(chan, req, sizeof(req)) == 0) {
                gAltNeedEnable = false;
                gAltEnRetries++;
                gAltEnTxCount++;
                gNextAltEnNs = tNow + 500000000ULL;
            }
        } else if (!gAltNeedEnable && !gAltEnableAcked && gAltRxCount == 0 &&
                   gAltEnRetries < 8u && tNow >= gNextAltEnNs) {
            gAltNeedEnable = true;
        } else if (!gAltNeedEnable && !gAltPokeDone && gAltRxCount == 0 && gUcsi.status_valid &&
                   ((gUcsi.status >> 19) & 1u) && gAltPokeDeadlineNs && tNow >= gAltPokeDeadlineNs) {
            gAltPokeDone = true;
            gAltNeedEnable = true;
        }

        // 3. AltMode PAN ACK for notifications.
        IOLockLock(gDockLock);
        const bool needAck = gAltNeedAck;
        const uint32_t ackPort = gAltAckPort;
        gAltNeedAck = false;
        const uint32_t seq = gAltNotifySeq;
        const uint16_t svid = gAltSvid;
        const uint8_t port = gAltPort, ori = gAltOri, mux = gAltMux;
        const uint32_t w0 = gAltW[0], w1 = gAltW[1], w2 = gAltW[2], w3 = gAltW[3];
        IOLockUnlock(gDockLock);

        if (needAck) {
            uint8_t req[24];
            uint32_t hdr[6] = {kAltOwner, 1u, 0x15u, 0x11u, ackPort, 0u};
            memcpy(req, hdr, sizeof(req));
            if (nt01_adsp_send(chan, req, sizeof(req)) == 0) gAltAckTxCount++;
        }

        // 4. UCSI periodic poll tick (every 20 ms while polling).
        if (gUcsi.polling && tNow >= gNextUcsiTickNs) {
            uint8_t out[kMaxTxBytes];
            uint32_t n = ucsi_tick(&gUcsi, out);
            gNextUcsiTickNs = tNow + 20000000ULL;
            if (n && n <= sizeof(out)) (void)nt01_adsp_send(chan, out, n);
        }

        // 5. Optional SET_UOR data-host for UFP PD-source docks that do not expose DP altmode.
        if (gDpUorArg && gUcsi.state == kUcsiReady && !gUcsi.polling) {
            if (!uorGen || uorRetries < 3u) {
                uint8_t out[kMaxTxBytes];
                uint32_t n = ucsi_request_data_host(&gUcsi, out);
                if (n && n <= sizeof(out)) {
                    (void)nt01_adsp_send(chan, out, n);
                    uorGen = gUcsi.connection_generation;
                    uorRetries++;
                }
            }
        }

        // 6. Forward latest AltMode state to PadDp (records orientation/HPD even before DP start).
        if (seq != lastFwdSeq) {
            lastFwdSeq = seq;
            opd2404_dp_altmode_notify(svid, port, ori, mux, w0, w1, w2, w3);
        }

        // 7. Dock DP link bring-up + TPG only when explicitly enabled by boot arg dock-dp=1.
        if (gDockDpArg) {
            const bool hpdKnown = (svid == 0xff01u);
            if (hpdKnown && tNow >= nextManualTpgNs && manualTpgTries < 4u && !opd2404_dp_is_ready()) {
                // Give PadDp's own mux 2/3 hotplug path first shot; manual cmd=1 forces TPG path
                // for docks using 2-lane or vendor-specific mux codes.
                opd2404_dp_set_control(1);
                manualTpgTries++;
                nextManualTpgNs = tNow + 12000000000ULL;
            }
        }
    }
}

}  // namespace

extern "C" void nt01_dock_init_once(void) {
    registerSysctls();
    if (!gDockLock) {
        IOLock *lk = IOLockAlloc();
        __atomic_store_n(&gDockLock, lk, __ATOMIC_RELEASE);
    }
    if (!__sync_bool_compare_and_swap(&gInitDone, 0u, 1u)) return;
    bzero(&gUcsi, sizeof(gUcsi));
    gUcsi.state = kUcsiIdleOff;
    unsigned v = 0u;
    PE_parse_boot_argn("dock-dp", &v, sizeof(v));
    gDockDpArg = v;
    v = 0u;
    PE_parse_boot_argn("dp-uor", &v, sizeof(v));
    gDpUorArg = v;
    thread_t th = THREAD_NULL;
    if (kernel_thread_start(dockWorker, nullptr, &th) == KERN_SUCCESS && th) {
        thread_deallocate(th);
    } else {
        __atomic_store_n(&gInitDone, 0u, __ATOMIC_RELEASE);
    }
    if (gDockDpArg) {
        // DP TPG worker handles its own bring-up after boot settle.
        opd2404_dp_start();
    }
}

extern "C" void nt01_dock_attach_channel(Nt01AdspChannel *ch) {
    nt01_dock_init_once();
    gPmicChan = ch;
}

extern "C" void nt01_dock_on_link_state(int up) {
    IOLock *lk = __atomic_load_n(&gDockLock, __ATOMIC_ACQUIRE);
    if (!lk) return;
    IOLockLock(lk);
    __atomic_store_n(&gLinkUp, up ? 1u : 0u, __ATOMIC_RELEASE);
    if (up) {
        uint8_t out[kMaxTxBytes];
        uint32_t n = ucsi_start(&gUcsi, out);
        gUcsiStarted = true;
        gAltNeedEnable = true;
        gAltEnableAcked = false;
        gAltEnRetries = 0;
        gNextAltEnNs = nowNs();
        gAltPokeDone = false;
        gAltPokeDeadlineNs = nowNs() + 3000000000ULL;
        if (n && n <= sizeof(out)) pushTxLocked(out, n);
    } else {
        bzero(&gUcsi, sizeof(gUcsi));
        gUcsi.state = kUcsiIdleOff;
        gUcsiStarted = false;
        gAltNeedEnable = false;
        gAltNeedAck = false;
    }
    IOLockUnlock(lk);
}

extern "C" void nt01_dock_on_pmic_msg(const uint8_t *data, uint32_t length) {
    if (!data || length < 12u || length > 1200u) return;
    IOLock *lk = __atomic_load_n(&gDockLock, __ATOMIC_ACQUIRE);
    if (!lk) return;
    uint32_t owner = (uint32_t)data[0] | ((uint32_t)data[1] << 8) | ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
    IOLockLock(lk);
    if (owner == QCOM_UCSI_OWNER) handleUcsiLocked(data, length);
    else if (owner == kAltOwner) handleAltLocked(data, length);
    IOLockUnlock(lk);
}
