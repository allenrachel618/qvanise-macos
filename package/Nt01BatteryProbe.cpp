// SPDX-License-Identifier: BSD-2-Clause-Patent
// IOPMPowerSource battery & USB charging driver for NT01 (10100 mAh design capacity).
// Registers immediately with a safe 100% baseline under `battery=1`, and upgrades live
// telemetry + SDP 900 mA negotiation over PMIC GLINK (`PMIC_RTR_ADSP_APPS`) when `adsp=2`.
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include <IOKit/pwr_mgt/IOPMPowerSource.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSSymbol.h>
#include <sys/sysctl.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <mach/kmod.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <string.h>
#include "Nt01Adsp.h"
#include "Nt01Battmgr.h"
extern "C" {
void nt01_dock_attach_channel(Nt01AdspChannel *ch);
void nt01_dock_on_link_state(int up);
void nt01_dock_on_pmic_msg(const uint8_t *data, uint32_t length);
}
#include "Nt01Hardware.h"

extern kmod_info_t g_kernel_kmod_info;
extern "C" void nt01_battery_static_init(void) __asm__("__GLOBAL__sub_I_Nt01BatteryProbe.cpp");

extern "C" {
volatile int32_t nt01_battery_stage;
// [0] pct, [1] mV, [2] mA (normalized), [3] raw mA, [4] usb_online, [5] charging,
// [6] status, [7] usb_mv, [8] usb_ma, [9] usb_limit_ma, [10] usb_type, [11] cycles_done,
// [12] responses, [13] ucsi_rx, [14] altmode_rx, [15] glink_up
volatile int32_t nt01_battery_stats[16];
}

class Nt01Battery : public IOPMPowerSource {
    OSDeclareDefaultStructors(Nt01Battery)
public:
    void putBool(const char *k, bool v) {
        if (const OSSymbol *sym = OSSymbol::withCString(k)) {
            setPSProperty(sym, v ? kOSBooleanTrue : kOSBooleanFalse);
            sym->release();
        }
    }
    void putU32(const char *k, uint32_t v) {
        const OSSymbol *sym = OSSymbol::withCString(k);
        OSNumber *n = OSNumber::withNumber(v, 32);
        if (sym && n) setPSProperty(sym, n);
        OSSafeReleaseNULL(sym);
        OSSafeReleaseNULL(n);
    }
    bool startBattery() {
        setBatteryInstalled(true);
        setMaxCapacity(100);
        setCurrentCapacity(100);
        setExternalConnected(false);
        setIsCharging(false);
        putBool("FullyCharged", false);
        putU32("DesignCapacity", NT01_BATTERY_CAPACITY_MAH);
        putU32("NominalChargeCapacity", NT01_BATTERY_CAPACITY_MAH);
        setProperty("DeviceName", "nt01-battery");
        if (OSDictionary *chg = OSDictionary::withCapacity(1)) {
            if (OSNumber *ncr = OSNumber::withNumber(0ULL, 32)) {
                chg->setObject("NotChargingReason", ncr);
                ncr->release();
            }
            if (const OSSymbol *sym = OSSymbol::withCString("ChargerData")) {
                setPSProperty(sym, chg);
                sym->release();
            }
            chg->release();
        }
        updateStatus();
        registerService();
        return true;
    }
    void applySnapshot(const Nt01BatterySnapshot &s) {
        setBatteryInstalled(s.present != 0);
        if (s.external_known) {
            setExternalConnected(s.external != 0);
            putBool("AppleRawExternalConnected", s.external != 0);
            setExternalChargeCapable(s.external != 0);
        }
        setIsCharging(s.charging != 0);
        putBool("FullyCharged", s.fully_charged != 0);
        if (s.charge_known) {
            setCurrentCapacity(s.percent);
            setMaxCapacity(100);
        }
        if (s.voltage_mv > 0) setVoltage(s.voltage_mv);
        setAmperage(s.current_ma);
        putU32("InstantAmperage", static_cast<uint32_t>(s.current_ma));
        if (s.raw_mah > 0) putU32("AppleRawCurrentCapacity", static_cast<uint32_t>(s.raw_mah));
        const uint32_t fullMah = (s.full_mah > 0) ? static_cast<uint32_t>(s.full_mah) : NT01_BATTERY_CAPACITY_MAH;
        const uint32_t designMah = (s.design_mah > 0) ? static_cast<uint32_t>(s.design_mah) : NT01_BATTERY_CAPACITY_MAH;
        putU32("AppleRawMaxCapacity", fullMah);
        putU32("NominalChargeCapacity", fullMah);
        putU32("DesignCapacity", designMah);
        if (s.cycles >= 0) putU32("CycleCount", static_cast<uint32_t>(s.cycles));
        if (s.temp_valid) putU32("Temperature", static_cast<uint32_t>((s.temperature_dc + 27315) / 10));
        if (s.charging && s.time_to_full_min >= 0) setTimeRemaining(s.time_to_full_min);
        else if (!s.charging && s.time_to_empty_min >= 0) setTimeRemaining(s.time_to_empty_min);
        if (OSDictionary *chg = OSDictionary::withCapacity(1)) {
            if (OSNumber *ncr = OSNumber::withNumber(0ULL, 32)) {
                chg->setObject("NotChargingReason", ncr);
                ncr->release();
            }
            if (const OSSymbol *sym = OSSymbol::withCString("ChargerData")) {
                setPSProperty(sym, chg);
                sym->release();
            }
            chg->release();
        }
        if (s.external && s.usb_mv > 0) {
            if (OSDictionary *ad = OSDictionary::withCapacity(3)) {
                if (OSNumber *v = OSNumber::withNumber(static_cast<uint32_t>(s.usb_mv), 32)) { ad->setObject("Voltage", v); v->release(); }
                if (OSNumber *c = OSNumber::withNumber(static_cast<uint32_t>(s.usb_ma > 0 ? s.usb_ma : s.usb_limit_ma), 32)) {
                    ad->setObject("Current", c);
                    c->release();
                }
                if (const OSSymbol *sym = OSSymbol::withCString("AdapterDetails")) {
                    setPSProperty(sym, ad);
                    sym->release();
                }
                ad->release();
            }
        }
        updateStatus();
    }
};

OSDefineMetaClassAndStructors(Nt01Battery, IOPMPowerSource)

namespace {

Nt01Battery *gBattery;
IOLock *gBattLock;
Nt01AdspChannel *gChan;
Nt01Battmgr gBm;
volatile uint32_t gLinkUp;
volatile uint32_t gNeedEnable;
volatile uint32_t gNeedPublish;
uint32_t gWakeEvent;
int gLastExternal = -1;
struct sysctl_oid gBattDiagOid;
int gBattDiagRegistered;

int battDiagSysctl(struct sysctl_oid *, void *, int, struct sysctl_req *req) {
    char buf[256];
    snprintf(buf, sizeof(buf),
             "ST=%d UP=%d PCT=%d MV=%d MA=%d RAW=%d USB=%d CHG=%d STAT=%d UMV=%d UMA=%d ICL=%d UT=%d CYC=%d RSP=%d UCSI=%d ALT=%d",
             static_cast<int>(__atomic_load_n(&nt01_battery_stage, __ATOMIC_RELAXED)),
             static_cast<int>(__atomic_load_n(&nt01_battery_stats[15], __ATOMIC_RELAXED)),
             static_cast<int>(__atomic_load_n(&nt01_battery_stats[0], __ATOMIC_RELAXED)),
             static_cast<int>(__atomic_load_n(&nt01_battery_stats[1], __ATOMIC_RELAXED)),
             static_cast<int>(__atomic_load_n(&nt01_battery_stats[2], __ATOMIC_RELAXED)),
             static_cast<int>(__atomic_load_n(&nt01_battery_stats[3], __ATOMIC_RELAXED)),
             static_cast<int>(__atomic_load_n(&nt01_battery_stats[4], __ATOMIC_RELAXED)),
             static_cast<int>(__atomic_load_n(&nt01_battery_stats[5], __ATOMIC_RELAXED)),
             static_cast<int>(__atomic_load_n(&nt01_battery_stats[6], __ATOMIC_RELAXED)),
             static_cast<int>(__atomic_load_n(&nt01_battery_stats[7], __ATOMIC_RELAXED)),
             static_cast<int>(__atomic_load_n(&nt01_battery_stats[8], __ATOMIC_RELAXED)),
             static_cast<int>(__atomic_load_n(&nt01_battery_stats[9], __ATOMIC_RELAXED)),
             static_cast<int>(__atomic_load_n(&nt01_battery_stats[10], __ATOMIC_RELAXED)),
             static_cast<int>(__atomic_load_n(&nt01_battery_stats[11], __ATOMIC_RELAXED)),
             static_cast<int>(__atomic_load_n(&nt01_battery_stats[12], __ATOMIC_RELAXED)),
             static_cast<int>(__atomic_load_n(&nt01_battery_stats[13], __ATOMIC_RELAXED)),
             static_cast<int>(__atomic_load_n(&nt01_battery_stats[14], __ATOMIC_RELAXED)));
    return SYSCTL_OUT(req, buf, strlen(buf) + 1u);
}

void registerBattDiagSysctl() {
    if (gBattDiagRegistered) return;
    gBattDiagRegistered = 1;
    gBattDiagOid.oid_parent = &sysctl__kern_children;
    gBattDiagOid.oid_number = OID_AUTO;
    gBattDiagOid.oid_kind = int(CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_OID2);
    gBattDiagOid.oid_name = "nt01_battery_diag";
    gBattDiagOid.oid_handler = battDiagSysctl;
    gBattDiagOid.oid_fmt = "A";
    gBattDiagOid.oid_descr = "NT01 PMIC GLINK battery and charging telemetry";
    gBattDiagOid.oid_version = SYSCTL_OID_VERSION;
    sysctl_register_oid(&gBattDiagOid);
}

void onGlinkState(void *, int up) {
    IOLockLock(gBattLock);
    __atomic_store_n(&gLinkUp, up ? 1u : 0u, __ATOMIC_RELEASE);
    nt01_dock_on_link_state(up);
    __atomic_store_n(&nt01_battery_stats[15], up ? 1 : 0, __ATOMIC_RELEASE);
    if (up) {
        nt01_battmgr_init(&gBm);
        nt01_battmgr_refresh(&gBm);
        __atomic_store_n(&gNeedEnable, 1u, __ATOMIC_RELEASE);
    }
    IOLockUnlock(gBattLock);
    thread_wakeup(reinterpret_cast<event_t>(&gWakeEvent));
}

void onGlinkReceive(void *, const uint8_t *data, uint32_t length) {
    IOLockLock(gBattLock);
    const int rc = nt01_battmgr_receive(&gBm, data, length);
    if (rc == NbUcsi || rc == NbAltmode) nt01_dock_on_pmic_msg(data, length);
    if (rc == NbCycleDone) __atomic_store_n(&gNeedPublish, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&nt01_battery_stats[13], static_cast<int32_t>(gBm.ucsi_rx), __ATOMIC_RELAXED);
    __atomic_store_n(&nt01_battery_stats[14], static_cast<int32_t>(gBm.altmode_rx), __ATOMIC_RELAXED);
    IOLockUnlock(gBattLock);
    thread_wakeup(reinterpret_cast<event_t>(&gWakeEvent));
}

void battWorker(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "nt01-battmgr");
    uint64_t inFlightStartNs = 0ull;
    uint64_t lastPollNs = 0ull;
    uint8_t msg[NT01_BATTMGR_ENABLE_BYTES];
    for (;;) {
        assert_wait_timeout(reinterpret_cast<event_t>(&gWakeEvent), THREAD_UNINT, 500u, kMillisecondScale);
        thread_block(THREAD_CONTINUE_NULL);

        if (!__atomic_load_n(&gLinkUp, __ATOMIC_ACQUIRE) || !gChan) continue;

        if (__atomic_exchange_n(&gNeedEnable, 0u, __ATOMIC_ACQ_REL) != 0u) {
            const uint32_t n = nt01_battmgr_enable_request(msg);
            (void)nt01_adsp_send(gChan, msg, n);
        }

        uint64_t nowNs = 0ull;
        absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);
        uint32_t sendLen = 0u;
        bool publish = false;
        Nt01BatterySnapshot snap = {};

        IOLockLock(gBattLock);
        if (gBm.in_flight || gBm.sdp_in_flight) {
            if (!inFlightStartNs) inFlightStartNs = nowNs;
            else if (nowNs - inFlightStartNs >= 1500000000ULL) {
                inFlightStartNs = 0ull;
                nt01_battmgr_timeout(&gBm);
            }
        } else {
            inFlightStartNs = 0ull;
        }
        if (lastPollNs == 0ull || nowNs - lastPollNs >= 3000000000ULL) {
            lastPollNs = nowNs;
            nt01_battmgr_refresh(&gBm);
        }
        sendLen = nt01_battmgr_next(&gBm, msg);
        if (sendLen) inFlightStartNs = nowNs;
        if (__atomic_exchange_n(&gNeedPublish, 0u, __ATOMIC_ACQ_REL) != 0u) {
            nt01_battmgr_snapshot(&gBm, &snap);
            nt01_battery_stats[0] = snap.percent;
            nt01_battery_stats[1] = snap.voltage_mv;
            nt01_battery_stats[2] = snap.current_ma;
            nt01_battery_stats[3] = snap.raw_current_ma;
            nt01_battery_stats[4] = snap.external;
            nt01_battery_stats[5] = snap.charging;
            nt01_battery_stats[6] = snap.status;
            nt01_battery_stats[7] = snap.usb_mv;
            nt01_battery_stats[8] = snap.usb_ma;
            nt01_battery_stats[9] = snap.usb_limit_ma;
            nt01_battery_stats[10] = snap.usb_type;
            nt01_battery_stats[11] = static_cast<int32_t>(gBm.cycles_done);
            nt01_battery_stats[12] = static_cast<int32_t>(gBm.responses);
            publish = true;
        }
        IOLockUnlock(gBattLock);

        if (sendLen) (void)nt01_adsp_send(gChan, msg, sendLen);
        if (publish && gBattery) {
            gBattery->applySnapshot(snap);
            if (snap.external_known && snap.external != gLastExternal) {
                const bool wake = (gLastExternal == 0 && snap.external == 1);
                gLastExternal = snap.external;
                if (wake) {
                    if (IOPMrootDomain *root = IOService::getPMRootDomain()) {
                        root->requestUserActive(gBattery, "nt01-ac-attach");
                    }
                }
            }
        }
    }
}

}  // namespace

extern "C" void nt01_battery_probe(void) {
    registerBattDiagSysctl();
    unsigned enabled = 0u, adsp = 0u;
    PE_parse_boot_argn("adsp", &adsp, sizeof(adsp));
    if (!PE_parse_boot_argn("battery", &enabled, sizeof(enabled))) enabled = (adsp >= 2u) ? 1u : 0u;
    if (enabled != 1u || nt01_battery_stage) return;

    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) {
        nt01_battery_stage = -1;
        return;
    }
    nt01_battery_static_init();
    if (OSMetaClass::postModLoad(handle)) {
        nt01_battery_stage = -2;
        return;
    }
    Nt01Battery *batt = OSTypeAlloc(Nt01Battery);
    IOService *parent = IOService::getPlatform();
    if (!batt || !parent || !batt->init() || !batt->attach(parent) || !batt->startBattery()) {
        OSSafeReleaseNULL(batt);
        nt01_battery_stage = -3;
        return;
    }
    gBattery = batt;
    nt01_battery_stage = 1;
    IOLog("NT01 Battery: IOPMPowerSource registered (%u mAh design, adsp=%u)\n",
          NT01_BATTERY_CAPACITY_MAH, adsp);

    if (adsp >= 2u) {
        gBattLock = IOLockAlloc();
        nt01_battmgr_init(&gBm);
        if (gBattLock) {
            const Nt01AdspClient client = {onGlinkState, onGlinkReceive};
            gChan = nt01_adsp_channel("PMIC_RTR_ADSP_APPS", 1024u, 8u, 1, &client, nullptr);
            if (gChan) nt01_dock_attach_channel(gChan);
            if (gChan) {
                nt01_battery_stage = 2;
                thread_t th = THREAD_NULL;
                if (kernel_thread_start(battWorker, nullptr, &th) == KERN_SUCCESS) {
                    thread_deallocate(th);
                }
            }
        }
    }
}
