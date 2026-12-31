// SPDX-License-Identifier: BSD-2-Clause-Patent
// NT01 Bluetooth entry: when `bluetooth=1` is passed, start the full WCN7850
// HCI UART driver (ported from BSD-2-Clause caihong PadBluetooth/QcaBluetooth).
// Without `bluetooth=1` this returns without touching hardware. Read-only
// telemetry is exposed via kern.nt01_bt_diag.
#include <IOKit/IOLib.h>
#include <sys/sysctl.h>
#include <pexpert/pexpert.h>
#include <string.h>

extern "C" {
volatile uint32_t nt01_bt_stats[6];
void opd2404_bluetooth_start(void);
unsigned opd2404_bluetooth_report(char *out, size_t room);
}

namespace {
struct sysctl_oid gBtDiagOid;
int gBtDiagRegistered;

int btDiagSysctl(struct sysctl_oid *, void *, int, struct sysctl_req *req) {
    char probe[160];
    snprintf(probe, sizeof(probe), "BT_FULL_STAGE=%u; ", (unsigned)nt01_bt_stats[0]);
    char detail[1792];
    detail[0] = '\0';
    (void)opd2404_bluetooth_report(detail, sizeof(detail));
    char buf[2048];
    snprintf(buf, sizeof(buf), "%s%s", probe, detail[0] ? detail : "full driver not started");
    return SYSCTL_OUT(req, buf, strlen(buf) + 1u);
}

void registerBtDiagSysctl() {
    if (gBtDiagRegistered) return;
    gBtDiagRegistered = 1;
    gBtDiagOid.oid_parent = &sysctl__kern_children;
    gBtDiagOid.oid_number = OID_AUTO;
    gBtDiagOid.oid_kind = int(CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_OID2);
    gBtDiagOid.oid_name = "nt01_bt_diag";
    gBtDiagOid.oid_handler = btDiagSysctl;
    gBtDiagOid.oid_fmt = "A";
    gBtDiagOid.oid_descr = "NT01 WCN7850 full Bluetooth driver telemetry";
    gBtDiagOid.oid_version = SYSCTL_OID_VERSION;
    sysctl_register_oid(&gBtDiagOid);
}
}  // namespace

extern "C" void nt01_bluetooth_probe(void) {
    registerBtDiagSysctl();
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("bluetooth", &enabled, sizeof(enabled)) || enabled == 0u || nt01_bt_stats[0]) {
        return;
    }
    nt01_bt_stats[0] = 100u;
    unsigned stage = 0;
    if (PE_parse_boot_argn("btstage", &stage, sizeof(stage)) && stage == 1u) return;
    opd2404_bluetooth_start();
}
