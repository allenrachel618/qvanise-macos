// SPDX-License-Identifier: BSD-2-Clause-Patent
// NT01 built-in kernel boot arguments (strong override of static_if_common.c weak symbol).
// Keeps DarwinBoot's command line comfortably below 1000 bytes; any explicit argument on the
// boot loader command line overrides the matching default below (e.g. timebase-user=0).
#include <stddef.h>

char PE_builtin_boot_args[] =
    "sched_preemption_disable_debug_mode=0 interrupt-masked-debug-mode=0 validation_disables=0x11040 "
    "timebase-user=1 cs-lazy=1 armcpu-edge=1 boot-payload-release=1 "
    "acm_fastsim=1 disable-watchdogd=1 kernel_stack_pages=2 gpu-owned-coherent=1 "
    "gpu-bundle-system=1 gpu-pool=0 gop-timed-present=1 "
    "exec-env=iconservicesagent:CI_ENABLE_MPS=0 disable-jobs=com.apple.ReportMemoryException "
    "vmm-hide=adid,fairplayd,fairplaydeviceidentityd,akd,corebrightnessd,apsd,"
    "identityservicesd,imagent,AirPlayXPCHelper,AirPlayUIAgent,sharingd,rapportd,"
    "ControlCenter,wifip2pd,Weather,WeatherWidget,bluetoothd,BlueTool,bluetoothuserd";

// Referenced from Nt01DisplayProbe.cpp so the archive linker always pulls in Nt01BootPolicy.o.
const char *nt01_builtin_boot_args_anchor(void) {
    return PE_builtin_boot_args;
}
