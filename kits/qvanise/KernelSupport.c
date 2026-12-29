// qvanise kernel-support build input, derived from package/KernelSupport.c
// after Stage 1 direct-UFS identifier adaptation (scripts/adapt_qvanise_direct_ufs.py).
// SPDX-License-Identifier: BSD-2-Clause-Patent
// Optional board interfaces required by the selected macOS source profile.
#include <mach/boolean.h>
#include <mach/exception_types.h>
#include <mach/arm/exception.h>
#include <mach/vm_param.h>
#include <kern/backtrace.h>
#include <kern/startup.h>
#include <arm/thread.h>
#include <sys/proc.h>
#include <sys/signal.h>
#include <sys/types.h>
#include <sys/systm.h>
#include <pexpert/pexpert.h>

// Board-level built-in XNU boot arguments (overrides weak empty definition in
// osfmk/kern/static_if_common.c without consuming DarwinBoot's 1024-byte
// CommandLine). Disables DEVELOPMENT runtime debug overhead (SCHED_HYGIENE_DEBUG
// preemption/IRQ backtrace+PMC sampling, MACH_ASSERT, lck_rw_debug,
// madvise_free_debug, PROC_REF_DEBUG stack traces) and enables trap-free
// 5/4-scaled userspace mach_absolute_time() (timebase-user=1). Command-line
// arguments always take precedence (e.g. validation_disables=0 when debugging).
extern char PE_builtin_boot_args[];
char PE_builtin_boot_args[] =
    "sched_preemption_disable_debug_mode=0 interrupt-masked-debug-mode=0 "
    "validation_disables=0x31c40 timebase-user=1";
#if defined(XNU_PAD_DIRECT_UFS) && XNU_PAD_DIRECT_UFS
#include <IOKit/IOPlatformExpert.h>
#include <kern/kalloc.h>
#include <sys/proc_internal.h>
#include <sys/proc_private.h>
#include <sys/sysctl.h>
#endif

// The stock QVANISE FDT selects the SMC conduit. SYSTEM_RESET only returns
// when firmware refuses the request.
static uint64_t
pad_psci_system_off(void)
{
    register uint64_t x0 __asm__("x0") = 0x84000008;
    register uint64_t x1 __asm__("x1") = 0;
    register uint64_t x2 __asm__("x2") = 0;
    register uint64_t x3 __asm__("x3") = 0;
    __asm__ volatile("dsb sy\n\tsmc #0" : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3)
        :: "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13",
        "x14", "x15", "x16", "x17", "cc", "memory");
    return x0;
}

static uint64_t
pad_psci_smc2(uint64_t fn, uint64_t a1)
{
    register uint64_t x0 __asm__("x0") = fn;
    register uint64_t x1 __asm__("x1") = a1;
    register uint64_t x2 __asm__("x2") = 0;
    register uint64_t x3 __asm__("x3") = 0;
    __asm__ volatile("dsb sy\n\tsmc #0" : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3)
        :: "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13",
        "x14", "x15", "x16", "x17", "cc", "memory");
    return x0;
}

static uint64_t
pad_psci_system_reset(void)
{
    register uint64_t x0 __asm__("x0") = 0x84000009;
    register uint64_t x1 __asm__("x1") = 0;
    register uint64_t x2 __asm__("x2") = 0;
    register uint64_t x3 __asm__("x3") = 0;
    __asm__ volatile("dsb sy\n\tsmc #0" : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3)
        :: "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13",
        "x14", "x15", "x16", "x17", "cc", "memory");
    return x0;
}

#if defined(XNU_PAD_DIRECT_UFS) && XNU_PAD_DIRECT_UFS
extern int qvanise_read_monotonic_rtc(uint64_t [2]) __attribute__((weak_import));
extern unsigned qvanise_iris33_report(char *, size_t) __attribute__((weak_import));
extern size_t qvanise_camera_report(char *, size_t) __attribute__((weak_import));
extern int qvanise_camera_capture_test(int) __attribute__((weak_import));
extern const void *qvanise_camera_snapshot_buf(size_t *) __attribute__((weak_import));
extern unsigned qvanise_usb_report(char *, size_t) __attribute__((weak_import));
extern int qvanise_usb_get_role(void) __attribute__((weak_import));
extern int qvanise_usb_set_role(int) __attribute__((weak_import));
extern int qvanise_usb_otg_get_enable(void) __attribute__((weak_import));
extern int qvanise_usb_otg_set_enable(int) __attribute__((weak_import));
extern unsigned qvanise_dp_report(char *, size_t) __attribute__((weak_import));
extern int qvanise_dp_get_control(void) __attribute__((weak_import));
extern int qvanise_dp_set_control(int) __attribute__((weak_import));
extern size_t qvanise_pencil_report(char *, size_t) __attribute__((weak_import));
extern int qvanise_camera_get_focus(void) __attribute__((weak_import));
extern int qvanise_camera_set_focus(int) __attribute__((weak_import));
extern int qvanise_camera_get_torch(void) __attribute__((weak_import));
extern int qvanise_camera_set_torch(int) __attribute__((weak_import));
extern unsigned qvanise_audio_report(char *, size_t) __attribute__((weak_import));
extern unsigned qvanise_audio_driver_report(char *, size_t) __attribute__((weak_import));
extern unsigned qvanise_audio_dsp_get(char *, size_t) __attribute__((weak_import));
extern int qvanise_audio_dsp_set(const char *) __attribute__((weak_import));
extern unsigned qvanise_cpufreq_report(char *, size_t) __attribute__((weak_import));
extern unsigned qvanise_cpu_idle_report(char *, size_t) __attribute__((weak_import));
extern unsigned qvanise_sleep_report(char *, size_t) __attribute__((weak_import));
extern int qvanise_sleep_trigger_timed(int) __attribute__((weak_import));
extern void armcpu_sleep_set_wake_after(uint32_t) __attribute__((weak_import));
extern uint32_t armcpu_sleep_get_wake_after(void) __attribute__((weak_import));
extern unsigned qvanise_thermal_report(char *, size_t) __attribute__((weak_import));
extern unsigned qvanise_power_button_report(char *, size_t) __attribute__((weak_import));
extern int qvanise_keepawake_get(void) __attribute__((weak_import));
extern void qvanise_keepawake_set(int) __attribute__((weak_import));
extern bool qvanise_gop_asleep(void) __attribute__((weak_import));
extern void qvanise_display_sleep_request(bool) __attribute__((weak_import));
extern unsigned qvanise_sensors_report(char *, size_t) __attribute__((weak_import));
extern int qvanise_sensors_get_hall_sleep(void) __attribute__((weak_import));
extern void qvanise_sensors_set_hall_sleep(int) __attribute__((weak_import));
extern unsigned qvanise_haptics_report(char *, size_t) __attribute__((weak_import));
extern int qvanise_haptics_pulse(int) __attribute__((weak_import));
extern unsigned qvanise_smc_report(char *, size_t) __attribute__((weak_import));
extern int qvanise_volume_key_pulse(int) __attribute__((weak_import));
extern unsigned qvanise_backlight_report(char *, size_t) __attribute__((weak_import));
extern int qvanise_backlight_get_level(int32_t *) __attribute__((weak_import));
extern int qvanise_backlight_set_level(uint32_t) __attribute__((weak_import));
extern unsigned qvanise_touch_report(char *, size_t, bool) __attribute__((weak_import));
extern unsigned qvanise_pogo_report(char *, size_t) __attribute__((weak_import));
extern unsigned qvanise_display_power_report(char *, size_t) __attribute__((weak_import));
extern int qvanise_cover_wireless_cmd(const uint8_t *, size_t) __attribute__((weak_import));
extern int qvanise_pogo_pad_inject(const uint8_t *, size_t) __attribute__((weak_import));
extern int qvanise_pogo_get_power(int32_t *) __attribute__((weak_import));
extern int qvanise_pogo_set_power(int32_t) __attribute__((weak_import));
extern unsigned qvanise_bluetooth_report(char *, size_t) __attribute__((weak_import));
extern unsigned qvanise_wifi_power_report(char *, size_t) __attribute__((weak_import));
extern unsigned qvanise_wifi_sysctl_report(char *, size_t) __attribute__((weak_import));
extern unsigned qvanise_watchdog_report(char *, size_t) __attribute__((weak_import));
extern int qvanise_watchdog_arm_sec(int) __attribute__((weak_import));
extern int qvanise_watchdog_trigger_test(int) __attribute__((weak_import));
extern void qvanise_pmic_wdt_disable(void) __attribute__((weak_import));
extern void qvanise_pmic_wdt_arm_emergency(uint8_t) __attribute__((weak_import));
extern void qvanise_pmic_sw_hard_reset(void) __attribute__((weak_import));
extern void qvanise_sdi_disable_atomic(void) __attribute__((weak_import));
extern unsigned qvanise_pmic_report(char *, size_t) __attribute__((weak_import));
extern int qvanise_fastchg_get_enable(void) __attribute__((weak_import));
extern uint64_t qvanise_cpu_id_regs[8][12] __attribute__((weak_import));
extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern int qvanise_fastchg_set_enable(int) __attribute__((weak_import));
extern int qvanise_gpu_fault_reset(int) __attribute__((weak_import));
extern volatile int qvanise_ufs_zerocopy_enable __attribute__((weak_import));
extern volatile int qvanise_ufs_coherent_enable __attribute__((weak_import));
extern volatile int qvanise_ufs_async_enable __attribute__((weak_import));
extern volatile int qvanise_ufs_unmap_enable __attribute__((weak_import));
extern unsigned qvanise_ufs_report(char *, size_t) __attribute__((weak_import));
extern unsigned qvanise_ufs_wb_report(char *, size_t) __attribute__((weak_import));
extern unsigned qvanise_ufs_mcq_report(char *, size_t) __attribute__((weak_import));
extern int qvanise_ufs_mcq_trigger(int) __attribute__((weak_import));
extern unsigned qvanise_ufs_ice_report(char *, size_t) __attribute__((weak_import));
extern int qvanise_ufs_ice_trigger(int) __attribute__((weak_import));

#include "PadCoverProtocol.h"

static int
pad_cover_wireless SYSCTL_HANDLER_ARGS
{
    if (!qvanise_cover_wireless_cmd) {
        return ENODEV;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    if (!req->newptr || req->newlen == 0 || req->newlen > kPadCoverCommandBytes) {
        return EINVAL;
    }
    uint8_t buf[kPadCoverCommandBytes];
    int error = SYSCTL_IN(req, buf, req->newlen);
    if (error) {
        return error;
    }
    return qvanise_cover_wireless_cmd(buf, req->newlen);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_cover_wireless, CTLTYPE_OPAQUE | CTLFLAG_WR | CTLFLAG_LOCKED,
    NULL, 0, pad_cover_wireless, "S", "QVANISE dual-mode wireless cover HID bridge (root only)");

static int
pad_pogo_pad_inject SYSCTL_HANDLER_ARGS
{
    if (!qvanise_pogo_pad_inject) {
        return ENODEV;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    if (!req->newptr || req->newlen == 0 || req->newlen > 30) {
        return EINVAL;
    }
    uint8_t buf[30];
    int error = SYSCTL_IN(req, buf, req->newlen);
    if (error) {
        return error;
    }
    return qvanise_pogo_pad_inject(buf, req->newlen);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_pogo_pad_inject, CTLTYPE_OPAQUE | CTLFLAG_WR | CTLFLAG_LOCKED,
    NULL, 0, pad_pogo_pad_inject, "S", "QVANISE pogo trackpad raw packet inject (root only)");

static int
pad_pogo_power SYSCTL_HANDLER_ARGS
{
    if (!qvanise_pogo_get_power || !qvanise_pogo_set_power) {
        return ENODEV;
    }
    int32_t value = 1;
    int error = qvanise_pogo_get_power(&value);
    if (error) {
        return error;
    }
    error = sysctl_handle_int(oidp, &value, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    return qvanise_pogo_set_power(value ? 1 : 0);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_pogo_power, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_pogo_power, "I", "QVANISE pogo keyboard VCC power enable (1=wired auto, 0=detached/BLE)");

static int
pad_bluetooth_status SYSCTL_HANDLER_ARGS
{
    char text[1024];
    if (!qvanise_bluetooth_report || !qvanise_bluetooth_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_bluetooth_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_bluetooth_status, "A", "QVANISE WCN7850 Bluetooth HCI and VSC shim status");

static int
pad_input_status SYSCTL_HANDLER_ARGS
{
    char text[1536];
    size_t used = 0;
    text[0] = '\0';
    if (qvanise_touch_report && used + 1 < sizeof(text)) {
        used += qvanise_touch_report(text + used, sizeof(text) - used, false);
    }
    if (qvanise_pogo_report && used + 1 < sizeof(text)) {
        used += qvanise_pogo_report(text + used, sizeof(text) - used);
    }
    if (qvanise_display_power_report && used + 1 < sizeof(text)) {
        used += qvanise_display_power_report(text + used, sizeof(text) - used);
    }
    if (!used) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_input_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_input_status, "A", "QVANISE touch, pogo cover, and display power status");

static int
pad_audio_status SYSCTL_HANDLER_ARGS
{
    char text[2048];
    size_t used = 0;
    text[0] = '\0';
    if (qvanise_audio_report && used + 1 < sizeof(text)) {
        used += qvanise_audio_report(text + used, sizeof(text) - used);
    }
    if (qvanise_audio_driver_report && used + 1 < sizeof(text)) {
        used += qvanise_audio_driver_report(text + used, sizeof(text) - used);
    }
    if (!used) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_audio_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_audio_status, "A", "QVANISE LPASS audio framework readiness");

static int
pad_audio_dsp SYSCTL_HANDLER_ARGS
{
    if (!qvanise_audio_dsp_get || !qvanise_audio_dsp_set) {
        return ENODEV;
    }
    char text[384];
    if (!qvanise_audio_dsp_get(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    if (req->oldptr) {
        int error = SYSCTL_OUT(req, text, strlen(text) + 1);
        if (error) {
            return error;
        }
    } else if (!req->newptr) {
        return SYSCTL_OUT(req, text, strlen(text) + 1);
    }
    if (!req->newptr) {
        return 0;
    }
    if (req->newlen == 0 || req->newlen >= 256) {
        return EINVAL;
    }
    char cmd[256];
    int error = SYSCTL_IN(req, cmd, req->newlen);
    if (error) {
        return error;
    }
    cmd[req->newlen] = '\0';
    return qvanise_audio_dsp_set(cmd) == 0 ? 0 : EINVAL;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_audio_dsp, CTLTYPE_STRING | CTLFLAG_RW | CTLFLAG_ANYBODY | CTLFLAG_LOCKED,
    NULL, 0, pad_audio_dsp, "A", "QVANISE 6-speaker DSP preset/EQ/crossover/spatial/spin/mic runtime control");

static int
pad_camera_status SYSCTL_HANDLER_ARGS
{
    char text[1024];
    if (!qvanise_camera_report || !qvanise_camera_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_camera_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_camera_status, "A", "QVANISE SM8650 camera subsystem status");

static int
pad_camera_test SYSCTL_HANDLER_ARGS
{
    if (!qvanise_camera_capture_test) {
        return ENODEV;
    }
    int sel = 0;
    int error = sysctl_handle_int(oidp, &sel, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    return qvanise_camera_capture_test(sel);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_camera_test, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_camera_test, "I", "QVANISE trigger live camera capture (1=front, 2=rear, 10=rear stream, 11=front stream)");

static int
pad_camera_focus SYSCTL_HANDLER_ARGS
{
    if (!qvanise_camera_get_focus || !qvanise_camera_set_focus) {
        return ENODEV;
    }
    int pos = qvanise_camera_get_focus();
    int error = sysctl_handle_int(oidp, &pos, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    return qvanise_camera_set_focus(pos);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_camera_focus, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_camera_focus, "I", "QVANISE rear camera GT9772 VCM focus (-1=auto CDAF, 0..1023=manual)");

static int
pad_camera_torch SYSCTL_HANDLER_ARGS
{
    if (!qvanise_camera_get_torch || !qvanise_camera_set_torch) {
        return ENODEV;
    }
    int pct = qvanise_camera_get_torch();
    int error = sysctl_handle_int(oidp, &pct, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    return qvanise_camera_set_torch(pct);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_torch, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_camera_torch, "I", "QVANISE PM8550 rear LED torch brightness (0..100%)");

static int
pad_pencil_status SYSCTL_HANDLER_ARGS
{
    char text[768];
    if (!qvanise_pencil_report || !qvanise_pencil_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_pencil_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_pencil_status, "A", "QVANISE CPS8601 stylus wireless charger status");

static int
pad_sensors_status SYSCTL_HANDLER_ARGS
{
    char text[2048];
    if (!qvanise_sensors_report || !qvanise_sensors_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_sensors_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_sensors_status, "A", "QVANISE ADSP SSC/SEE sensors and Hall lid status");

static int
pad_hall_sleep SYSCTL_HANDLER_ARGS
{
    if (!qvanise_sensors_get_hall_sleep || !qvanise_sensors_set_hall_sleep) {
        return ENODEV;
    }
    int en = qvanise_sensors_get_hall_sleep();
    int error = sysctl_handle_int(oidp, &en, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    qvanise_sensors_set_hall_sleep(en);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_hall_sleep, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_hall_sleep, "I", "QVANISE Hall magnetic cover auto display sleep/wake (0/1)");

static int
pad_haptics_status SYSCTL_HANDLER_ARGS
{
    char text[768];
    if (!qvanise_haptics_report || !qvanise_haptics_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_haptics_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_haptics_status, "A", "QVANISE PM8550B high-voltage LRA haptics status");

static int
pad_haptics_pulse SYSCTL_HANDLER_ARGS
{
    if (!qvanise_haptics_pulse) {
        return ENODEV;
    }
    int pct = 0;
    int error = sysctl_handle_int(oidp, &pct, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    int rc = qvanise_haptics_pulse(pct);
    return rc == 0 ? 0 : (rc < 0 ? -rc : EIO);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_haptics_pulse, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_haptics_pulse, "I", "QVANISE PM8550B LRA haptics pulse test (0=stop, 1..100=strength %, root only)");

static int
pad_smc_status SYSCTL_HANDLER_ARGS
{
    char text[768];
    if (!qvanise_smc_report || !qvanise_smc_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_smc_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_smc_status, "A", "QVANISE AppleSMC battery/thermal keys and unknown-key telemetry");

static int
pad_keepawake SYSCTL_HANDLER_ARGS
{
    if (!qvanise_keepawake_get || !qvanise_keepawake_set) {
        return ENODEV;
    }
    int en = qvanise_keepawake_get();
    int error = sysctl_handle_int(oidp, &en, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    qvanise_keepawake_set(en);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_keepawake, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_keepawake, "I", "QVANISE keep-awake assertion toggle (0/1)");

static int
pad_display_sleep SYSCTL_HANDLER_ARGS
{
    if (!qvanise_gop_asleep || !qvanise_display_sleep_request) {
        return ENODEV;
    }
    int asleep = qvanise_gop_asleep() ? 1 : 0;
    int error = sysctl_handle_int(oidp, &asleep, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    qvanise_display_sleep_request(asleep != 0);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_display_sleep, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_display_sleep, "I", "QVANISE display sleep state (0=awake, 1=asleep)");

static int
pad_camera_frame SYSCTL_HANDLER_ARGS
{
    if (!qvanise_camera_snapshot_buf) {
        return ENODEV;
    }
    size_t len = 0;
    const void *buf = qvanise_camera_snapshot_buf(&len);
    if (!buf || !len) {
        return ENOENT;
    }
    return SYSCTL_OUT(req, buf, len);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_camera_frame, CTLTYPE_OPAQUE | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_camera_frame, "S", "QVANISE last captured 1280x720 YUY2 camera frame");

static int
pad_usb_status SYSCTL_HANDLER_ARGS
{
    char text[1536];
    if (!qvanise_usb_report || !qvanise_usb_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_usb_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_usb_status, "A", "QVANISE SM8650 DWC3 dual-role USB status");

static int
pad_usb_role SYSCTL_HANDLER_ARGS
{
    if (!qvanise_usb_get_role || !qvanise_usb_set_role) {
        return ENODEV;
    }
    int role = qvanise_usb_get_role();
    int error = sysctl_handle_int(oidp, &role, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    return qvanise_usb_set_role(role);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_usb_role, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_usb_role, "I", "QVANISE USB role override (0=auto, 1=device, 2=host, 3=off)");

static int
pad_usb_otg SYSCTL_HANDLER_ARGS
{
    if (!qvanise_usb_otg_get_enable || !qvanise_usb_otg_set_enable) {
        return ENODEV;
    }
    int en = qvanise_usb_otg_get_enable();
    int error = sysctl_handle_int(oidp, &en, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    return qvanise_usb_otg_set_enable(en);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_usb_otg, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_usb_otg, "I", "QVANISE Type-C OTG/DRP enable (0=sink-only, 1=DRP/OTG)");

static int
pad_dp_status SYSCTL_HANDLER_ARGS
{
    char text[2048];
    if (!qvanise_dp_report || !qvanise_dp_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_dp_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_dp_status, "A", "QVANISE DisplayPort AltMode controller status");

static int
pad_dp_ctrl SYSCTL_HANDLER_ARGS
{
    if (!qvanise_dp_get_control || !qvanise_dp_set_control) {
        return ENODEV;
    }
    int cmd = qvanise_dp_get_control();
    int error = sysctl_handle_int(oidp, &cmd, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    return qvanise_dp_set_control(cmd) == 0 ? 0 : EINVAL;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_dp_ctrl, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dp_ctrl, "I", "QVANISE DisplayPort control (root only)");

static int
pad_charger_status SYSCTL_HANDLER_ARGS
{
    char text[1024];
    if (!qvanise_pmic_report || !qvanise_pmic_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_charger_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_charger_status, "A", "QVANISE PM8550B PMIC GLINK charger and fast-charge status");

static int
pad_fastchg_enable SYSCTL_HANDLER_ARGS
{
    if (!qvanise_fastchg_get_enable || !qvanise_fastchg_set_enable) {
        return ENODEV;
    }
    int enabled = qvanise_fastchg_get_enable();
    int error = sysctl_handle_int(oidp, &enabled, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    return qvanise_fastchg_set_enable(enabled);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_fastchg_enable, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_fastchg_enable, "I", "QVANISE macOS PD/QC fast charging control (0=5V standard, 1=enabled)");

static int
pad_thermal_status SYSCTL_HANDLER_ARGS
{
    char text[1024];
    if (!qvanise_thermal_report || !qvanise_thermal_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_thermal_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_thermal_status, "A", "QVANISE SM8650 TSENS thermal sensors and mTPL pressure level");

static int
pad_buttons_status SYSCTL_HANDLER_ARGS
{
    char text[768];
    if (!qvanise_power_button_report || !qvanise_power_button_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_buttons_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_buttons_status, "A", "QVANISE SPMI hardware buttons status (Power, VolUp, VolDown)");

static int
pad_button_inject SYSCTL_HANDLER_ARGS
{
    if (!qvanise_volume_key_pulse) {
        return ENODEV;
    }
    int which = 0;
    int error = sysctl_handle_int(oidp, &which, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    int rc = qvanise_volume_key_pulse(which);
    return rc == 0 ? 0 : (rc < 0 ? -rc : EIO);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_button_inject, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_button_inject, "I", "QVANISE volume button HID pulse test (1=VolUp, 2=VolDown, root only)");

static int
pad_watchdog_status SYSCTL_HANDLER_ARGS
{
    char text[768];
    if (!qvanise_watchdog_report || !qvanise_watchdog_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_watchdog_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_watchdog_status, "A", "QVANISE hardware watchdog and hang-detector status");

static int
pad_watchdog_arm_sec SYSCTL_HANDLER_ARGS
{
    if (!qvanise_watchdog_arm_sec) return ENODEV;
    int sec = 0;
    int error = sysctl_handle_int(oidp, &sec, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    int rc = qvanise_watchdog_arm_sec(sec);
    return rc == 0 ? 0 : EIO;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_watchdog_arm_sec, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_watchdog_arm_sec, "I", "QVANISE userspace deadman watchdog seconds (0=disarm, 10..600, root only)");

static int
pad_watchdog_test SYSCTL_HANDLER_ARGS
{
    if (!qvanise_watchdog_trigger_test) return ENODEV;
    int mode = 0;
    int error = sysctl_handle_int(oidp, &mode, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    int rc = qvanise_watchdog_trigger_test(mode);
    return rc == 0 ? 0 : EINVAL;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_watchdog_test, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_watchdog_test, "I", "QVANISE watchdog test (1=Bark/PMIC, 2=PADBTPAN+reset, 3=16s timer WDT, 4=10s pure PMIC HW WDT, 5=3s safe S1 bark check, root only)");

static int
pad_gpu_fault_reset SYSCTL_HANDLER_ARGS
{
    if (!qvanise_gpu_fault_reset) return ENODEV;
    int mode = 0;
    int error = sysctl_handle_int(oidp, &mode, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    return qvanise_gpu_fault_reset(mode) == 0 ? 0 : EIO;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_gpu_fault_reset, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_gpu_fault_reset, "I", "QVANISE reset GPU SMMU context fault latch and unmask SPI (root only)");

static int
pad_ufs_zerocopy SYSCTL_HANDLER_ARGS
{
    if (!&qvanise_ufs_zerocopy_enable) return ENODEV;
    int val = __atomic_load_n(&qvanise_ufs_zerocopy_enable, __ATOMIC_ACQUIRE);
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    __atomic_store_n(&qvanise_ufs_zerocopy_enable, val ? 1 : 0, __ATOMIC_RELEASE);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_ufs_zerocopy, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_ufs_zerocopy, "I", "QVANISE UFS zero-copy PRD DMA enable (0=bounce buffer, 1=zero-copy, root only)");

static int
pad_ufs_coherent SYSCTL_HANDLER_ARGS
{
    if (!&qvanise_ufs_coherent_enable) return ENODEV;
    int val = __atomic_load_n(&qvanise_ufs_coherent_enable, __ATOMIC_ACQUIRE);
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    __atomic_store_n(&qvanise_ufs_coherent_enable, val ? 1 : 0, __ATOMIC_RELEASE);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_ufs_coherent, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_ufs_coherent, "I", "QVANISE UFS hardware IO-coherent DMA enable (root only)");

static int
pad_ufs_stats SYSCTL_HANDLER_ARGS
{
    if (!qvanise_ufs_report) return ENODEV;
    char buf[1280];
    unsigned len = qvanise_ufs_report(buf, sizeof(buf));
    return SYSCTL_OUT(req, buf, len + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_ufs_stats, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_ufs_stats, "A", "QVANISE UFS link, slots, coherence and I/O statistics");

static int
pad_ufs_async SYSCTL_HANDLER_ARGS
{
    if (!&qvanise_ufs_async_enable) return ENODEV;
    int val = __atomic_load_n(&qvanise_ufs_async_enable, __ATOMIC_ACQUIRE);
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    __atomic_store_n(&qvanise_ufs_async_enable, val ? 1 : 0, __ATOMIC_RELEASE);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_ufs_async, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_ufs_async, "I", "QVANISE UFS non-blocking async I/O enable (root only)");

static int
pad_ufs_wb SYSCTL_HANDLER_ARGS
{
    if (!qvanise_ufs_wb_report) return ENODEV;
    char buf[768];
    unsigned len = qvanise_ufs_wb_report(buf, sizeof(buf));
    return SYSCTL_OUT(req, buf, len + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_ufs_wb, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_ufs_wb, "A", "QVANISE UFS 4.0 WriteBooster SLC cache status");

static int
pad_ufs_mcq SYSCTL_HANDLER_ARGS
{
    if (!qvanise_ufs_mcq_report) return ENODEV;
    char buf[1024];
    unsigned len = qvanise_ufs_mcq_report(buf, sizeof(buf));
    return SYSCTL_OUT(req, buf, len + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_ufs_mcq, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_ufs_mcq, "A", "QVANISE UFS 4.0 Multi-Circular Queue status");

static int
pad_ufs_ice SYSCTL_HANDLER_ARGS
{
    if (!qvanise_ufs_ice_report) return ENODEV;
    char buf[1024];
    unsigned len = qvanise_ufs_ice_report(buf, sizeof(buf));
    return SYSCTL_OUT(req, buf, len + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_ufs_ice, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_ufs_ice, "A", "QVANISE SM8650 UFS Inline Crypto Engine status");

static int
pad_ufs_mcq_enable SYSCTL_HANDLER_ARGS
{
    if (!qvanise_ufs_mcq_trigger) return ENODEV;
    int mode = 0;
    int error = sysctl_handle_int(oidp, &mode, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    if (!mode) return 0;
    int rc = qvanise_ufs_mcq_trigger(mode);
    return rc == 0 ? 0 : (rc < 0 ? -rc : EIO);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_ufs_mcq_enable, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_ufs_mcq_enable, "I", "QVANISE UFS 4.0 MCQ live activation trigger (root only)");

static int
pad_ufs_ice_test SYSCTL_HANDLER_ARGS
{
    if (!qvanise_ufs_ice_trigger) return ENODEV;
    int run = 0;
    int error = sysctl_handle_int(oidp, &run, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    if (!run) return 0;
    int rc = qvanise_ufs_ice_trigger(run);
    return rc == 0 ? 0 : (rc < 0 ? -rc : EIO);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_ufs_ice_test, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_ufs_ice_test, "I", "QVANISE UFS ICE init & AES-256-XTS self-test trigger (1=init, 2=selftest, 3=cge+selftest)");

static int
pad_hw_probe SYSCTL_HANDLER_ARGS
{
    char buf[2048];
    const int32_t psci_ver = (int32_t)pad_psci_smc2(0x84000000ull, 0);
    int32_t psci_cpu_susp = -1, psci_set_mode = -1, psci_sys_susp = -1;
    if (psci_ver >= 0x10000) {
        psci_cpu_susp = (int32_t)pad_psci_smc2(0x8400000aull, 0xc4000001ull);
        psci_set_mode = (int32_t)pad_psci_smc2(0x8400000aull, 0x8400000full);
        psci_sys_susp = (int32_t)pad_psci_smc2(0x8400000aull, 0xc400000eull);
    }
    static vm_offset_t rpmh_sram_va = 0;
    if (!rpmh_sram_va) {
        rpmh_sram_va = ml_io_map(0x0c3f0000ull, 0x1000);
    }
    uint32_t sram[8] = {0};
    if (rpmh_sram_va) {
        const volatile uint32_t *p = (const volatile uint32_t *)rpmh_sram_va;
        for (unsigned i = 0; i < 8; ++i) sram[i] = p[i];
    }
    int n = snprintf(buf, sizeof(buf),
        "psci: ver=0x%x cpu_suspend=0x%x set_mode=0x%x sys_suspend=0x%x\n"
        "rpmh_sram@c3f0000: %08x %08x %08x %08x %08x %08x %08x %08x\n",
        (unsigned)psci_ver, (unsigned)psci_cpu_susp, (unsigned)psci_set_mode, (unsigned)psci_sys_susp,
        sram[0], sram[1], sram[2], sram[3], sram[4], sram[5], sram[6], sram[7]);
    if (&qvanise_cpu_id_regs && n > 0 && (size_t)n < sizeof(buf)) {
        for (unsigned c = 0; c < 8 && (size_t)n < sizeof(buf); ++c) {
            const uint64_t *r = qvanise_cpu_id_regs[c];
            if (!r[0]) continue;
            const unsigned pmuver = (unsigned)((r[8] >> 8) & 0xfu);
            const unsigned pmcr_n = (unsigned)((r[9] >> 11) & 0x1fu);
            const unsigned api = (unsigned)((r[3] >> 8) & 0xfu);
            const unsigned apa = (unsigned)((r[3] >> 4) & 0xfu);
            const unsigned apa3 = (unsigned)((r[4] >> 12) & 0xfu);
            const unsigned specres = (unsigned)((r[3] >> 40) & 0xfu);
            const int w = snprintf(buf + n, sizeof(buf) - (size_t)n,
                "cpu%u: midr=%08llx isar1=%016llx isar2=%016llx dfr0=%016llx pmuv=%u pmcr=%08llx(N=%u) pac=%u/%u/%u specres=%u tcr=%016llx sctlr=%016llx\n",
                c, (unsigned long long)r[0], (unsigned long long)r[3], (unsigned long long)r[4],
                (unsigned long long)r[8], pmuver, (unsigned long long)r[9], pmcr_n,
                api, apa, apa3, specres, (unsigned long long)r[10], (unsigned long long)r[11]);
            if (w > 0) n += w;
        }
    }
    if (n < 0) n = 0;
    if ((size_t)n >= sizeof(buf)) n = (int)sizeof(buf) - 1;
    return SYSCTL_OUT(req, buf, (size_t)n + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_hw_probe, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_hw_probe, "A", "QVANISE Stage 0 read-only PSCI, RPMh stats SRAM, and per-CPU ARMv9.2/PMUv3 probe");

static int
pad_brightness SYSCTL_HANDLER_ARGS
{
    if (!qvanise_backlight_get_level || !qvanise_backlight_set_level) {
        return ENODEV;
    }
    int32_t level = 0;
    if (!req->newptr) {
        int rc = qvanise_backlight_get_level(&level);
        if (rc) return rc < 0 ? -rc : EIO;
        return SYSCTL_OUT(req, &level, sizeof(level));
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    int error = SYSCTL_IN(req, &level, sizeof(level));
    if (error) return error;
    if (level < 0 || level > 2047) return EINVAL;
    int rc = qvanise_backlight_set_level((uint32_t)level);
    return rc == 0 ? 0 : (rc < 0 ? -rc : EIO);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_brightness, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_brightness, "I", "QVANISE dual-KTZ8866 panel brightness (0..2047)");

static int
pad_backlight_status SYSCTL_HANDLER_ARGS
{
    char text[1024];
    if (!qvanise_backlight_report || !qvanise_backlight_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_backlight_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_backlight_status, "A", "QVANISE dual-KTZ8866 backlight hardware status");

static int
pad_cpufreq_status SYSCTL_HANDLER_ARGS
{
    char text[1024];
    if (!qvanise_cpufreq_report || !qvanise_cpufreq_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_cpufreq_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_cpufreq_status, "A", "QVANISE SM8650 4-domain EPSS CPU and L3 DVFS status");

static int
pad_cpu_idle_status SYSCTL_HANDLER_ARGS
{
    char text[2048];
    if (!qvanise_cpu_idle_report || !qvanise_cpu_idle_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_cpu_idle, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_cpu_idle_status, "A", "QVANISE SM8650 CPU hardware deep idle (PSCI C4 / broadcast timer) status");

static int
pad_sleep_status SYSCTL_HANDLER_ARGS
{
    char text[1024];
    if (!qvanise_sleep_report || !qvanise_sleep_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_sleep_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_sleep_status, "A", "QVANISE IOPMrootDomain platform sleep status and wake counters");

static int
pad_sleep_wake_after SYSCTL_HANDLER_ARGS
{
    int val = (&armcpu_sleep_get_wake_after != NULL) ? (int)armcpu_sleep_get_wake_after() : 0;
    int err = sysctl_handle_int(oidp, &val, 0, req);
    if (err || !req->newptr) return err;
    if (proc_suser(current_proc()) != 0) return EPERM;
    if (val < 0 || val > 86400) return EINVAL;
    if (&armcpu_sleep_set_wake_after == NULL) return ENODEV;
    armcpu_sleep_set_wake_after((uint32_t)val);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_sleep_wake_after, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_sleep_wake_after, "I", "QVANISE platform sleep automatic timer wake-after seconds (0=off)");

static int
pad_sleep_test SYSCTL_HANDLER_ARGS
{
    int val = 0;
    int err = sysctl_handle_int(oidp, &val, 0, req);
    if (err || !req->newptr) return err;
    if (proc_suser(current_proc()) != 0) return EPERM;
    if (!qvanise_sleep_trigger_timed) return ENODEV;
    if (val <= 0) return EINVAL;
    int rc = qvanise_sleep_trigger_timed(val);
    return rc < 0 ? -rc : 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_sleep_test, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_sleep_test, "I", "Trigger timed QVANISE platform sleep for N seconds");

static int
pad_iris33_status SYSCTL_HANDLER_ARGS
{
    char text[768];
    if (!qvanise_iris33_report) {
        strlcpy(text, "disabled\n", sizeof(text));
    } else if (!qvanise_iris33_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_iris33_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_iris33_status, "A", "QVANISE IRIS33 firmware and HFI startup status");

static int
pad_wifi_status SYSCTL_HANDLER_ARGS
{
    char text[4096];
    unsigned used = 0;
    text[0] = '\0';
    if (qvanise_wifi_power_report) {
        used += qvanise_wifi_power_report(text, sizeof(text));
    }
    if (!qvanise_wifi_sysctl_report) {
        if (!used) {
            strlcpy(text, "disabled\n", sizeof(text));
        }
    } else {
        unsigned added = qvanise_wifi_sysctl_report(text + used, sizeof(text) - used);
        if (!added && !used) {
            strlcpy(text, "pending\n", sizeof(text));
        } else if (!added && used < sizeof(text)) {
            strlcat(text, "QVANISE ath12k: pending\n", sizeof(text));
        }
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_wifi_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_wifi_status, "A", "QVANISE WCN7850 ath12k runtime, DP ring and recent log status");

/* Batch 1 + Batch 2 telemetry & live A/B switches */
uint64_t qvanise_aks_stats[6];
uint64_t qvanise_display_pacing[12];
int qvanise_timed_present_mode = 1;
int qvanise_relbuf_notify_mode = 1;
int qvanise_panel_active_hz = 120;
int qvanise_panel_auto_hz = 0;
int qvanise_panel_auto_min_hz = 30;
uint32_t qvanise_panel_hz_switches = 0;
/* [0]=up, [1]=dn, [2]=video, [3]=max_hold_us, [4]=confirm_fails, [5]=input_wakes, [6..12]=residency_ms(30,48,50,60,90,120,144) */
uint64_t qvanise_panel_auto_stats[16];
uint32_t qvanise_dpu_detach_stats[52];
int qvanise_dpu_ubwc_scanout = 2;
uint32_t qvanise_dpu_ubwc_flips = 0;
extern int qvanise_panel_set_hz(int hz) __attribute__((weak_import));

static int
pad_panel_hz SYSCTL_HANDLER_ARGS
{
    int value = __atomic_load_n(&qvanise_panel_active_hz, __ATOMIC_ACQUIRE);
    int error = sysctl_handle_int(oidp, &value, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    if (!qvanise_panel_set_hz) {
        return ENODEV;
    }
    if (value != 0 && value != 30 && value != 48 && value != 50 && value != 60 &&
        value != 90 && value != 120 && value != 144) {
        return EINVAL;
    }
    int rc = qvanise_panel_set_hz(value);
    return rc == 0 ? 0 : EIO;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_panel_hz, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_panel_hz, "I", "QVANISE CSOT refresh (0=auto, 30/48/50/60/90/120/144 Hz)");

extern int qvanise_panel_set_cabc(unsigned) __attribute__((weak_import));
extern int qvanise_dpu_capture(unsigned, uint16_t *, unsigned, unsigned) __attribute__((weak_import));
static int
pad_panel_cabc SYSCTL_HANDLER_ARGS
{
    static int last;
    int value = __atomic_load_n(&last, __ATOMIC_ACQUIRE);
    int error = sysctl_handle_int(oidp, &value, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc())) return EPERM;
    if (value < 0 || value > 3) return EINVAL;
    if (!qvanise_panel_set_cabc) return ENODEV;
    if (qvanise_panel_set_cabc((unsigned)value)) return EIO;
    __atomic_store_n(&last, value, __ATOMIC_RELEASE);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_panel_cabc, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_panel_cabc, "I", "CSOT CABC (0 off, 1 UI, 2 still, 3 video)");

static int
pad_dpu_writeback SYSCTL_HANDLER_ARGS
{
    int value = 0;
    int error = sysctl_handle_int(oidp, &value, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc())) return EPERM;
    if (value < 1 || value > 6) return EINVAL;
    if (!qvanise_dpu_capture) return ENODEV;
    return qvanise_dpu_capture((unsigned)value-1, NULL, 0, 0) ? EIO : 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_dpu_writeback, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_writeback, "I", "Verify one concurrent writeback (1 mixer, 2 DSPP, add 2 for trace or 4 for full-frame hashes)");

static int
pad_psci_status SYSCTL_HANDLER_ARGS
{
    char text[768];
    const uint32_t ver = (uint32_t)pad_psci_smc2(0x84000000ULL, 0);
    const int32_t f_suspend = (int32_t)pad_psci_smc2(0x8400000AULL, 0xC4000001ULL);
    const int32_t f_setmode = (int32_t)pad_psci_smc2(0x8400000AULL, 0x8400000EULL);
    const int32_t f_res = (int32_t)pad_psci_smc2(0x8400000AULL, 0xC4000010ULL);
    const int32_t f_cnt = (int32_t)pad_psci_smc2(0x8400000AULL, 0xC4000011ULL);
    const int32_t f_syssusp = (int32_t)pad_psci_smc2(0x8400000AULL, 0xC400000EULL);
    const int32_t f_cpuoff = (int32_t)pad_psci_smc2(0x8400000AULL, 0x84000002ULL);
    snprintf(text, sizeof(text),
        "psci: ver=%u.%u (%#x) cpu_suspend=%#x set_suspend_mode=%#x stat_res=%#x stat_cnt=%#x sys_suspend=%#x cpu_off=%#x\n",
        ver >> 16, ver & 0xffffu, ver,
        (unsigned)f_suspend, (unsigned)f_setmode, (unsigned)f_res, (unsigned)f_cnt,
        (unsigned)f_syssusp, (unsigned)f_cpuoff);
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_psci_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_psci_status, "A", "QVANISE SM8650 PSCI 1.0 read-only capability probe");

extern unsigned armcpu_pad_sgi_probe(char *out, unsigned size) __attribute__((weak_import));

static int
pad_sgi_probe SYSCTL_HANDLER_ARGS
{
    char text[768];
    if (&armcpu_pad_sgi_probe) {
        armcpu_pad_sgi_probe(text, sizeof(text));
    } else {
        snprintf(text, sizeof(text), "unavailable\n");
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_sgi_probe, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_sgi_probe, "A", "QVANISE GICv3 hardware SGI1R probe and live IPI fastpath");

uint64_t qvanise_clutch_ageout_stats[3];
void qvanise_sched_note_gpu_client_thread(void);
void qvanise_sched_note_gpu_client_thread(void) {}
uint64_t qvanise_conn_tg_count = 0;
char qvanise_conn_tg_names[256] = "";
/* Upstream ArmCpu / GopFramebuffer / RamBlock optional weak_import fallbacks for static Linux ld. */
void *arm64_platform_idle_enter_hook = 0;
volatile uint32_t native_external_display_active = 0;
volatile uint32_t sheng_system_sleeping = 0;
bool sheng_sched_has_active_gpu_render(void);
bool sheng_sched_has_active_gpu_render(void) { return false; }
void qvanise_gpu_note_display_wait(void);
void qvanise_gpu_note_display_wait(void) {}
int qvanise_dpu_vblank_register(void (*cb)(void *), void *ctx);
int qvanise_dpu_vblank_register(void (*cb)(void *), void *ctx) { (void)cb; (void)ctx; return -1; }
void qvanise_dpu_vblank_arm(bool enable);
void qvanise_dpu_vblank_arm(bool enable) { (void)enable; }
uint64_t qvanise_dpu_vblank_last_abs(void);
uint64_t qvanise_dpu_vblank_last_abs(void) { return 0; }
void qvanise_display_standby_notify(bool off);
void qvanise_display_standby_notify(bool off) { (void)off; }
bool qvanise_display_standby_mmio_ready(void);
bool qvanise_display_standby_mmio_ready(void) { return true; }
bool qvanise_display_standby_wait_awake(void);
bool qvanise_display_standby_wait_awake(void) { return true; }
int qcom_dsi_backlight_set_level(int32_t level_q16);
int qcom_dsi_backlight_set_level(int32_t level_q16) { (void)level_q16; return -536870201; }
int qcom_dsi_backlight_set_nits(int32_t nits_q16);
int qcom_dsi_backlight_set_nits(int32_t nits_q16) { (void)nits_q16; return -536870201; }
int qvanise_backlight_set_level(uint32_t level);
int qvanise_backlight_set_level(uint32_t level) { (void)level; return -536870201; }
bool native_dpu_ubwc_ready(void);
bool native_dpu_ubwc_ready(void) { return false; }
void native_dpu_set_scanout_slot(unsigned slot, uint64_t physical);
void native_dpu_set_scanout_slot(unsigned slot, uint64_t physical) { (void)slot; (void)physical; }
bool native_dpu_retain_ubwc_companion(uint64_t anchor_pa, void **out_desc, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d);
bool native_dpu_retain_ubwc_companion(uint64_t anchor_pa, void **out_desc, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d) {
    (void)anchor_pa; (void)out_desc; (void)a; (void)b; (void)c; (void)d; return false;
}
bool native_dpu_query_ubwc_surface(uint64_t anchor_pa, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d);
bool native_dpu_query_ubwc_surface(uint64_t anchor_pa, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d) {
    (void)anchor_pa; (void)a; (void)b; (void)c; (void)d; return false;
}
bool native_dpu_ubwc_companion_matches(uint64_t anchor_pa, const void *desc, bool check_valid);
bool native_dpu_ubwc_companion_matches(uint64_t anchor_pa, const void *desc, bool check_valid) {
    (void)anchor_pa; (void)desc; (void)check_valid; return false;
}
struct PadUfsStoreRun { uint64_t rel; uint32_t blocks; void *dst; };
extern int native_ufs_store_read(uint64_t, uint32_t, void *) __attribute__((weak_import));
__attribute__((weak)) int native_ufs_store_readv(const struct PadUfsStoreRun *runs, uint32_t count);
__attribute__((weak)) int native_ufs_store_readv(const struct PadUfsStoreRun *runs, uint32_t count) {
    if (!&native_ufs_store_read) return 0;
    for (uint32_t i = 0; i < count; ++i)
        if (!native_ufs_store_read(runs[i].rel, runs[i].blocks, runs[i].dst)) return 0;
    return 1;
}
extern uint32_t qvanise_display_cadence[11] __attribute__((weak_import));
extern uint32_t qvanise_vblank_stats[6] __attribute__((weak_import));
extern uint64_t qvanise_present_us[2] __attribute__((weak_import));
/*
 * Stage-1 weak fallbacks for board services implemented by Stage-2 drivers
 * (display, touch/Pogo, USB, Wi-Fi, sensors, thermal, sleep, SMC, keys).
 * Those drivers are not compiled into the Stage-1 direct-UFS kernel, so these
 * weak definitions keep the link closed without claiming the peripherals work.
 * A later Stage-2 archive provides the strong definition and overrides these.
 */
#define QVANISE_STAGE1_WEAK __attribute__((weak))
QVANISE_STAGE1_WEAK unsigned qvanise_pogo_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK int qvanise_pogo_set_power(int32_t enable) { (void)enable; return ENODEV; }
QVANISE_STAGE1_WEAK int qvanise_pogo_get_power(int32_t *out) { if (out) *out = 0; return ENODEV; }
QVANISE_STAGE1_WEAK int qvanise_pogo_pad_inject(const uint8_t *buf, size_t len) { (void)buf; (void)len; return ENODEV; }
QVANISE_STAGE1_WEAK unsigned qvanise_power_button_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK uint64_t qvanise_present_us[2] = { 0, 0 };
QVANISE_STAGE1_WEAK int qvanise_read_monotonic_rtc(uint64_t sample[2]) { (void)sample; return ENODEV; }
QVANISE_STAGE1_WEAK void qvanise_sample_display_wait(task_t task, const char *name, int pid, bool primary) {
    (void)task; (void)name; (void)pid; (void)primary;
}
QVANISE_STAGE1_WEAK uint64_t qvanise_scanout_clean_bytes = 0;
QVANISE_STAGE1_WEAK int qvanise_sensors_get_hall_sleep(void) { return 0; }
QVANISE_STAGE1_WEAK unsigned qvanise_sensors_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK void qvanise_sensors_set_hall_sleep(int enable) { (void)enable; }
QVANISE_STAGE1_WEAK uint64_t qvanise_shared_va_size(void) { return 0; }
QVANISE_STAGE1_WEAK unsigned qvanise_sleep_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK int qvanise_sleep_trigger_timed(int seconds) { (void)seconds; return ENODEV; }
QVANISE_STAGE1_WEAK unsigned qvanise_smc_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK uint32_t qvanise_source_views[4] = { 0, 0, 0, 0 };
QVANISE_STAGE1_WEAK unsigned qvanise_thermal_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK int qvanise_timesync_interface_state = 0;
QVANISE_STAGE1_WEAK unsigned qvanise_touch_report(char *text, size_t size, bool includeHandoff) {
    (void)text; (void)size; (void)includeHandoff; return 0;
}
QVANISE_STAGE1_WEAK void qvanise_touch_start(void) {}
QVANISE_STAGE1_WEAK void qvanise_upl_range_summary(uint64_t output[6]) {
    if (output) for (int i = 0; i < 6; ++i) output[i] = 0;
}
QVANISE_STAGE1_WEAK int qvanise_usb_get_role(void) { return 0; }
QVANISE_STAGE1_WEAK int qvanise_usb_set_role(int mode) { (void)mode; return ENODEV; }
QVANISE_STAGE1_WEAK int qvanise_usb_otg_get_enable(void) { return 0; }
QVANISE_STAGE1_WEAK int qvanise_usb_otg_set_enable(int enable) { (void)enable; return ENODEV; }
QVANISE_STAGE1_WEAK unsigned qvanise_usb_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK uint32_t qvanise_vblank_stats[6] = { 0, 0, 0, 0, 0, 0 };
QVANISE_STAGE1_WEAK int qvanise_volume_key_pulse(int which) { (void)which; return ENODEV; }
QVANISE_STAGE1_WEAK int qvanise_wifi_is_up(void) { return 0; }
QVANISE_STAGE1_WEAK unsigned qvanise_wifi_sysctl_report(char *text, size_t size) { (void)text; (void)size; return 0; }
QVANISE_STAGE1_WEAK volatile int qvanise_dpu_mdp_override_khz = 0;
QVANISE_STAGE1_WEAK volatile int qvanise_dpu_qos_enable = 0;
QVANISE_STAGE1_WEAK unsigned qvanise_dpu_power_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK int qvanise_dpu_regs_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK uint32_t qvanise_dpu_read_mdp_khz(void) { return 0; }
QVANISE_STAGE1_WEAK bool qvanise_dpu_set_mdp_khz(uint32_t khz) { (void)khz; return false; }
QVANISE_STAGE1_WEAK int qvanise_dpu_set_dim_run(uint32_t argb) { (void)argb; return ENODEV; }
QVANISE_STAGE1_WEAK int qvanise_dpu_set_dither_run(unsigned mode) { (void)mode; return ENODEV; }
QVANISE_STAGE1_WEAK int qvanise_dpu_set_gamut_run(unsigned mode) { (void)mode; return ENODEV; }
QVANISE_STAGE1_WEAK int qvanise_dpu_set_hsic_run(uint32_t packed) { (void)packed; return ENODEV; }
QVANISE_STAGE1_WEAK int qvanise_dpu_set_igc_run(unsigned mode) { (void)mode; return ENODEV; }
QVANISE_STAGE1_WEAK volatile uint64_t qvanise_dpu_stuck_since_cnt = 0;
QVANISE_STAGE1_WEAK bool qvanise_dpu_ubwc_ready(void) { return false; }
QVANISE_STAGE1_WEAK volatile uint32_t qvanise_dpu_unrecovered_fail = 0;
QVANISE_STAGE1_WEAK int qvanise_fastchg_get_enable(void) { return 0; }
QVANISE_STAGE1_WEAK int qvanise_fastchg_set_enable(int enable) { (void)enable; return ENODEV; }
QVANISE_STAGE1_WEAK uint32_t qvanise_flip_stats[5] = { 0, 0, 0, 0, 0 };
QVANISE_STAGE1_WEAK unsigned qvanise_framebuffer_mode_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK bool qvanise_gop_asleep(void) { return true; }
QVANISE_STAGE1_WEAK int qvanise_gpu_fault_reset(int mode) { (void)mode; return ENODEV; }
QVANISE_STAGE1_WEAK int qvanise_haptics_pulse(int pct) { (void)pct; return ENODEV; }
QVANISE_STAGE1_WEAK unsigned qvanise_haptics_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK unsigned qvanise_iris33_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK int qvanise_keepawake_get(void) { return 0; }
QVANISE_STAGE1_WEAK void qvanise_keepawake_set(int enable) { (void)enable; }
QVANISE_STAGE1_WEAK uint32_t qvanise_pack_workers[2] = { 0, 0 };
QVANISE_STAGE1_WEAK uint32_t qvanise_panel_mode[4] = { 0, 60, 0, 0 };
QVANISE_STAGE1_WEAK int qvanise_panel_set_cabc(unsigned mode) { (void)mode; return ENODEV; }
QVANISE_STAGE1_WEAK int qvanise_panel_set_hz(int hz) { (void)hz; return ENODEV; }
QVANISE_STAGE1_WEAK size_t qvanise_pencil_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK unsigned qvanise_pmic_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK unsigned qvanise_audio_driver_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK unsigned qvanise_audio_dsp_get(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK int qvanise_audio_dsp_set(const char *cmd) { (void)cmd; return ENODEV; }
QVANISE_STAGE1_WEAK unsigned qvanise_audio_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK int qvanise_backlight_get_level(int32_t *outLevel) { if (outLevel) *outLevel = 0; return ENODEV; }
QVANISE_STAGE1_WEAK unsigned qvanise_backlight_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK unsigned qvanise_bluetooth_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK unsigned qvanise_board_clock_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK int qvanise_camera_capture_test(int sensorSel) { (void)sensorSel; return ENODEV; }
QVANISE_STAGE1_WEAK int qvanise_camera_get_focus(void) { return 0; }
QVANISE_STAGE1_WEAK int qvanise_camera_get_torch(void) { return 0; }
QVANISE_STAGE1_WEAK size_t qvanise_camera_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK int qvanise_camera_set_focus(int pos) { (void)pos; return ENODEV; }
QVANISE_STAGE1_WEAK int qvanise_camera_set_torch(int pct) { (void)pct; return ENODEV; }
QVANISE_STAGE1_WEAK const void *qvanise_camera_snapshot_buf(size_t *outLen) { if (outLen) *outLen = 0; return 0; }
QVANISE_STAGE1_WEAK int qvanise_capture_console_state(uint32_t *generation) { if (generation) *generation = 0; return ENODEV; }
QVANISE_STAGE1_WEAK bool qvanise_capture_scanout(uint16_t *pixels, size_t capacity, uint16_t width, uint16_t *height, uint32_t *frame) { (void)pixels; (void)capacity; (void)width; (void)height; (void)frame; return false; }
QVANISE_STAGE1_WEAK unsigned qvanise_charger_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK int qvanise_cover_wireless_cmd(const uint8_t *buf, size_t len) { (void)buf; (void)len; return ENODEV; }
QVANISE_STAGE1_WEAK unsigned qvanise_cpu_idle_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK unsigned qvanise_cpufreq_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK unsigned qvanise_display_power_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK void qvanise_display_sleep_request(bool sleep) { (void)sleep; }
QVANISE_STAGE1_WEAK int qvanise_dp_get_control(void) { return 0; }
QVANISE_STAGE1_WEAK unsigned qvanise_dp_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK int qvanise_dp_set_control(int cmd) { (void)cmd; return ENODEV; }
QVANISE_STAGE1_WEAK int qvanise_dpu_capture(unsigned tap, uint16_t *pixels, unsigned w, unsigned h) { (void)tap; (void)pixels; (void)w; (void)h; return ENODEV; }
QVANISE_STAGE1_WEAK int qvanise_dpu_cold_reset_run(void) { return ENODEV; }
QVANISE_STAGE1_WEAK unsigned qvanise_dpu_dump_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK unsigned qvanise_wifi_power_report(char *out, size_t size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK uint64_t qvanise_cache_ranges[4] = { 0, 0, 0, 0 };
QVANISE_STAGE1_WEAK uint64_t qvanise_committed_swaps[3] = { 0, 0, 0 };
QVANISE_STAGE1_WEAK uint64_t qvanise_cpu_id_regs[8][12] = {{ 0 }};
QVANISE_STAGE1_WEAK uint32_t qvanise_direct_latches = 0;
QVANISE_STAGE1_WEAK uint32_t qvanise_display_cadence[11] = { 0 };
QVANISE_STAGE1_WEAK uint32_t qvanise_display_queue_events[3] = { 0, 0, 0 };
QVANISE_STAGE1_WEAK volatile int qvanise_dpu_deep_sleep_enable = 0;
QVANISE_STAGE1_WEAK volatile int qvanise_dpu_dvfs_enable = 0;
QVANISE_STAGE1_WEAK uint32_t qvanise_dpu_interrupts[5] = { 0, 0, 0, 0, 0 };
QVANISE_STAGE1_WEAK uint64_t qvanise_fence_dispatch[3] = { 0, 0, 0 };
QVANISE_STAGE1_WEAK uint32_t qvanise_fence_gate[2] = { 0, 0 };
QVANISE_STAGE1_WEAK uint32_t qvanise_gpu_fence_snapshots = 0;
QVANISE_STAGE1_WEAK uint32_t qvanise_gpu_fence_wakeups[2] = { 0, 0 };
QVANISE_STAGE1_WEAK uint64_t qvanise_gpu_progress[2] = { 0, 0 };
QVANISE_STAGE1_WEAK uint64_t qvanise_read_worker[2] = { 0, 0 };
QVANISE_STAGE1_WEAK uint32_t qvanise_scanout_clean_frames[3] = { 0, 0, 0 };
QVANISE_STAGE1_WEAK uint64_t qvanise_stall_job[12] = { 0 };
QVANISE_STAGE1_WEAK uint64_t qvanise_swap_history_skipped = 0;
QVANISE_STAGE1_WEAK uint64_t qvanise_swap_queue[5] = { 0, 0, 0, 0, 0 };
QVANISE_STAGE1_WEAK volatile uint32_t armcpu_wdt_armed = 0;
QVANISE_STAGE1_WEAK volatile uint32_t armcpu_wdt_cpu0_check = 0;
QVANISE_STAGE1_WEAK volatile uint32_t armcpu_wdt_freq = 0;
QVANISE_STAGE1_WEAK volatile uint32_t armcpu_wdt_reset_started = 0;
QVANISE_STAGE1_WEAK volatile uint64_t armcpu_wdt_last_pet_cnt = 0;
QVANISE_STAGE1_WEAK volatile uint64_t armcpu_wdt_arm_deadline = 0;
QVANISE_STAGE1_WEAK volatile uint64_t armcpu_wdt_panic_cnt = 0;
QVANISE_STAGE1_WEAK volatile uint64_t armcpu_wdt_gpu_reset_cnt = 0;
QVANISE_STAGE1_WEAK volatile uint64_t armcpu_wdt_cpu0_cnt = 0;
QVANISE_STAGE1_WEAK volatile uint64_t armcpu_wdt_core_cnt[8] = { 0 };
QVANISE_STAGE1_WEAK int armcpu_spi_set_1ofn(uint32_t intid, uint64_t *router) { (void)intid; (void)router; return 0xE00002C7; }
QVANISE_STAGE1_WEAK int armcpu_spi_route_core(uint32_t intid, uint32_t core, uint8_t priority, uint64_t *router, uint32_t *state) { (void)intid; (void)core; (void)priority; (void)router; (void)state; return 0xE00002C7; }
QVANISE_STAGE1_WEAK void armcpu_wdt_ping_core(uint32_t core) { (void)core; }
QVANISE_STAGE1_WEAK volatile uint32_t native_legacy_stage = 0;
QVANISE_STAGE1_WEAK volatile uint32_t native_legacy_frame_count = 0;
QVANISE_STAGE1_WEAK volatile uint32_t native_legacy_retirement_calls = 0;
QVANISE_STAGE1_WEAK volatile uint64_t native_legacy_copy_n = 0;
QVANISE_STAGE1_WEAK volatile uint64_t native_legacy_copy_last = 0;
QVANISE_STAGE1_WEAK volatile uint32_t native_legacy_formats[10] = { 0 };
QVANISE_STAGE1_WEAK volatile int native_legacy_client_pid = 0;
QVANISE_STAGE1_WEAK volatile uint32_t native_legacy_swap_validation_calls = 0;
QVANISE_STAGE1_WEAK volatile uint32_t native_legacy_swap_validation_reason = 0;
QVANISE_STAGE1_WEAK volatile uint32_t native_legacy_prepare_calls = 0;
QVANISE_STAGE1_WEAK volatile uint32_t native_legacy_transfer_calls = 0;
QVANISE_STAGE1_WEAK volatile int native_legacy_transfer_status = 0;
QVANISE_STAGE1_WEAK volatile uint32_t native_legacy_ring_cap = 0;
QVANISE_STAGE1_WEAK volatile uint32_t native_legacy_direct[14] = { 0 };
QVANISE_STAGE1_WEAK volatile uint32_t native_legacy_panel_off = 0;
QVANISE_STAGE1_WEAK volatile uint32_t native_adreno_stall[24] = { 0 };
QVANISE_STAGE1_WEAK volatile uint32_t native_adreno_stall_ring[10] = { 0 };
QVANISE_STAGE1_WEAK volatile uint32_t native_adreno_stall_mem[59] = { 0 };
QVANISE_STAGE1_WEAK volatile uint32_t native_adreno_stall_find[14] = { 0 };
QVANISE_STAGE1_WEAK volatile uint32_t native_adreno_stall_capture_status = 0;
QVANISE_STAGE1_WEAK volatile int native_gpu_addon_stage = 0;
QVANISE_STAGE1_WEAK volatile int native_owner_root_accepted = 0;
QVANISE_STAGE1_WEAK volatile int native_owner_root_mount_device = -1;
QVANISE_STAGE1_WEAK void (*arm64_platform_sleep_hook)(boolean_t) = 0;
QVANISE_STAGE1_WEAK void (*arm64_platform_idle_resume_hook)(int, boolean_t) = 0;
QVANISE_STAGE1_WEAK void armcpu_emergency_reset(uint32_t eoi, bool hasEoi) { (void)eoi; (void)hasEoi; for (;;) { __asm__ volatile("wfe" ::: "memory"); } }
QVANISE_STAGE1_WEAK unsigned armcpu_pad_sgi_probe(char *out, unsigned size) { (void)out; (void)size; return 0; }
QVANISE_STAGE1_WEAK volatile uint32_t armcpu_pad_spi_ipi_config = 0;
QVANISE_STAGE1_WEAK uint32_t armcpu_sleep_get_wake_after(void) { return 0; }
QVANISE_STAGE1_WEAK void armcpu_sleep_set_wake_after(uint32_t seconds) { (void)seconds; }
QVANISE_STAGE1_WEAK bool qvanise_sleep_can_collapse(void) { return false; }
QVANISE_STAGE1_WEAK bool qvanise_sleep_can_wait(void) { return false; }
QVANISE_STAGE1_WEAK uint32_t qvanise_bcast_sleep_irq(void) { return 0; }
QVANISE_STAGE1_WEAK bool qvanise_bcast_sleep_arm(uint64_t delayTicks) { (void)delayTicks; return false; }
QVANISE_STAGE1_WEAK void qvanise_bcast_sleep_disarm(void) {}
#undef QVANISE_STAGE1_WEAK
extern uint32_t qvanise_direct_latches __attribute__((weak_import));

static int
pad_sched_status SYSCTL_HANDLER_ARGS
{
    char text[768];
    const uint64_t total = &qvanise_clutch_ageout_stats ? __atomic_load_n(&qvanise_clutch_ageout_stats[0], __ATOMIC_RELAXED) : 0;
    const uint64_t rescued = &qvanise_clutch_ageout_stats ? __atomic_load_n(&qvanise_clutch_ageout_stats[1], __ATOMIC_RELAXED) : 0;
    const uint64_t nonzero = &qvanise_clutch_ageout_stats ? __atomic_load_n(&qvanise_clutch_ageout_stats[2], __ATOMIC_RELAXED) : 0;
    const uint64_t conn_cnt = &qvanise_conn_tg_count ? __atomic_load_n(&qvanise_conn_tg_count, __ATOMIC_RELAXED) : 0;
    const char *names = (&qvanise_conn_tg_names && qvanise_conn_tg_names[0]) ? qvanise_conn_tg_names : "none";
    snprintf(text, sizeof(text),
        "clutch_ageout: total=%llu zero_blocked_rescued=%llu nonzero=%llu | conn_tg: count=%llu daemons=%s\n",
        (unsigned long long)total, (unsigned long long)rescued, (unsigned long long)nonzero,
        (unsigned long long)conn_cnt, names);
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_sched_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_sched_status, "A", "QVANISE sched_clutch ageout rescue and connectivity TG isolation stats");

static int
pad_aks_status SYSCTL_HANDLER_ARGS
{
    char text[256];
    snprintf(text, sizeof(text),
        "aks: total=%llu new_sel=%llu unsupported=%llu last_unsup=%llu notify_state=%llu cfg31=%llu\n",
        (unsigned long long)__atomic_load_n(&qvanise_aks_stats[0], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_aks_stats[1], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_aks_stats[2], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_aks_stats[3], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_aks_stats[4], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_aks_stats[5], __ATOMIC_RELAXED));
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_aks_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_aks_status, "A", "QVANISE AppleKeyStore selector completion telemetry");

static int
pad_display_pacing_status SYSCTL_HANDLER_ARGS
{
    char text[768];
    uint64_t meas_ns = 0, nom_ns = 0;
    const uint64_t meas_ticks = __atomic_load_n(&qvanise_display_pacing[8], __ATOMIC_RELAXED);
    const uint64_t nom_ticks = __atomic_load_n(&qvanise_display_pacing[9], __ATOMIC_RELAXED);
    if (meas_ticks) absolutetime_to_nanoseconds(meas_ticks, &meas_ns);
    if (nom_ticks) absolutetime_to_nanoseconds(nom_ticks, &nom_ns);
    const uint32_t latches = &qvanise_direct_latches ? __atomic_load_n(&qvanise_direct_latches, __ATOMIC_RELAXED) : 0;
    const uint64_t pres_us = &qvanise_present_us ? __atomic_load_n(&qvanise_present_us[1], __ATOMIC_RELAXED) : 0;
    const uint32_t c_streak = &qvanise_display_cadence ? __atomic_load_n(&qvanise_display_cadence[0], __ATOMIC_RELAXED) : 0;
    const uint32_t c_max = &qvanise_display_cadence ? __atomic_load_n(&qvanise_display_cadence[1], __ATOMIC_RELAXED) : 0;
    const uint32_t c_consec = &qvanise_display_cadence ? __atomic_load_n(&qvanise_display_cadence[2], __ATOMIC_RELAXED) : 0;
    const uint32_t c_miss_b = &qvanise_display_cadence ? __atomic_load_n(&qvanise_display_cadence[3], __ATOMIC_RELAXED) : 0;
    const uint32_t c_miss_a = &qvanise_display_cadence ? __atomic_load_n(&qvanise_display_cadence[4], __ATOMIC_RELAXED) : 0;
    const uint32_t c_miss_2 = &qvanise_display_cadence ? __atomic_load_n(&qvanise_display_cadence[5], __ATOMIC_RELAXED) : 0;
    const uint32_t vb_irq = &qvanise_vblank_stats ? __atomic_load_n(&qvanise_vblank_stats[1], __ATOMIC_RELAXED) : 0;
    const uint32_t vb_hw = &qvanise_vblank_stats ? __atomic_load_n(&qvanise_vblank_stats[3], __ATOMIC_RELAXED) : 0;
    const uint32_t vb_tm = &qvanise_vblank_stats ? __atomic_load_n(&qvanise_vblank_stats[5], __ATOMIC_RELAXED) : 0;
    snprintf(text, sizeof(text),
        "relbuf(en=%d): sent=%llu no_client=%llu err=%llu\n"
        "timed(en=%d): nonzero=%llu due=%llu early=%llu needs_phase=%llu unphased=%llu latchup_broken=%llu bypass=%llu period_us=%llu/%llu\n"
        "cadence: latches=%u avg_present_us=%llu streak=%u max=%u consec=%u miss(b=%u,a=%u,both=%u) vblank(irq=%u,hw=%u,tm=%u) panel_hz=%d(auto=%d,min=%d,sw=%u)\n"
        "promotion: up=%llu dn=%llu vid=%llu wake=%llu max_hold_us=%llu cfail=%llu res_ms(30=%llu,48=%llu,50=%llu,60=%llu,90=%llu,120=%llu,144=%llu)\n",
        __atomic_load_n(&qvanise_relbuf_notify_mode, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_display_pacing[0], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_display_pacing[1], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_display_pacing[2], __ATOMIC_RELAXED),
        __atomic_load_n(&qvanise_timed_present_mode, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_display_pacing[10], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_display_pacing[3], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_display_pacing[4], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_display_pacing[5], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_display_pacing[6], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_display_pacing[7], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_display_pacing[11], __ATOMIC_RELAXED),
        (unsigned long long)(meas_ns / 1000ULL), (unsigned long long)(nom_ns / 1000ULL),
        latches, latches ? (unsigned long long)(pres_us / latches) : 0ULL,
        c_streak, c_max, c_consec, c_miss_b, c_miss_a, c_miss_2, vb_irq, vb_hw, vb_tm,
        __atomic_load_n(&qvanise_panel_active_hz, __ATOMIC_RELAXED),
        __atomic_load_n(&qvanise_panel_auto_hz, __ATOMIC_RELAXED),
        __atomic_load_n(&qvanise_panel_auto_min_hz, __ATOMIC_RELAXED),
        __atomic_load_n(&qvanise_panel_hz_switches, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_panel_auto_stats[0], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_panel_auto_stats[1], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_panel_auto_stats[2], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_panel_auto_stats[5], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_panel_auto_stats[3], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_panel_auto_stats[4], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_panel_auto_stats[6], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_panel_auto_stats[7], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_panel_auto_stats[8], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_panel_auto_stats[9], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_panel_auto_stats[10], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_panel_auto_stats[11], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&qvanise_panel_auto_stats[12], __ATOMIC_RELAXED));
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_display_pacing, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_display_pacing_status, "A", "QVANISE display relbuf_info, timed present, and ProMotion cadence stats");

static int
pad_panel_auto_min_hz SYSCTL_HANDLER_ARGS
{
    int val = __atomic_load_n(&qvanise_panel_auto_min_hz, __ATOMIC_ACQUIRE);
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    if (val != 30 && val != 60) return EINVAL;
    __atomic_store_n(&qvanise_panel_auto_min_hz, val, __ATOMIC_RELEASE);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_panel_auto_min_hz, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_panel_auto_min_hz, "I", "QVANISE ProMotion auto-Hz minimum idle refresh rate (30 or 60)");

static int
pad_dpu_detach_status SYSCTL_HANDLER_ARGS
{
    char text[1024];
    uint32_t s[52];
    for (unsigned i = 0; i < 52; ++i)
        s[i] = __atomic_load_n(&qvanise_dpu_detach_stats[i], __ATOMIC_RELAXED);
    snprintf(text, sizeof(text),
        "accept(full=%u detach1=%u two_layer=%u) flips(detach1=%u two_layer=%u) reject(total=%u reason=%u upd=%#x dis=%#x bg=%#x opt=%#x/%#x/%#x layers=%#x)\n"
        "last_l0: surf=%ux%u fmt=%#x stride=%u src=(%u,%u,%u,%u) dst=(%u,%u,%u,%u)\n"
        "last_l1: surf=%ux%u src=(%u,%u,%u,%u) dst=(%u,%u,%u,%u)\n"
        "hw_snap: ctl_layer=(%#x,%#x,%#x,%#x) qseed_ver=%#x qseed_op=%#x vig1_out_xy=%#x lm0_b3_op=%#x\n"
        "diag: multi_calls=%u multi_fail=%u kick_ext_fail=%u kick_ext_info=%#x dslot_calls=%u dslot_fail=%u dslot_info=%#x cand_info=%#x\n",
        s[0], s[1], s[32], s[2], s[33], s[3], s[4], s[5], s[6], s[7], s[8], s[9], s[10], s[11],
        s[20], s[21], s[22], s[23], s[12], s[13], s[14], s[15], s[16], s[17], s[18], s[19],
        s[34], s[35], s[36], s[37], s[38], s[39], s[40], s[41], s[42], s[43],
        s[24], s[25], s[26], s[27], s[28], s[29], s[30], s[31],
        s[44], s[45], s[46], s[47], s[48], s[49], s[50], s[51]);
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_dpu_detach, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_detach_status, "A", "QVANISE DPU direct-scanout detached layer and QSEED4 telemetry");

extern int qvanise_dpu_regs_report(char *, size_t) __attribute__((weak_import));
extern unsigned qvanise_dpu_power_report(char *, size_t) __attribute__((weak_import));
extern unsigned qvanise_dpu_dump_report(char *, size_t) __attribute__((weak_import));
extern volatile int qvanise_dpu_qos_enable __attribute__((weak_import));
extern volatile int qvanise_dpu_dvfs_enable __attribute__((weak_import));
extern volatile int qvanise_dpu_deep_sleep_enable __attribute__((weak_import));
extern volatile int qvanise_dpu_mdp_override_khz __attribute__((weak_import));
extern uint32_t qvanise_dpu_read_mdp_khz(void) __attribute__((weak_import));
extern bool qvanise_dpu_set_mdp_khz(uint32_t) __attribute__((weak_import));
extern int qvanise_dpu_cold_reset_run(void) __attribute__((weak_import));
extern int qvanise_dpu_set_hsic_run(uint32_t) __attribute__((weak_import));
extern int qvanise_dpu_set_dither_run(unsigned) __attribute__((weak_import));
extern int qvanise_dpu_set_igc_run(unsigned) __attribute__((weak_import));
extern int qvanise_dpu_set_gamut_run(unsigned) __attribute__((weak_import));
extern int qvanise_dpu_set_dim_run(uint32_t) __attribute__((weak_import));
static uint32_t pad_dpu_cur_dim = 0;
volatile int qvanise_dpu_gc_override = 0;
volatile int qvanise_dpu_wide_scanout = 1;
static int pad_dpu_cur_hsic = 0;
static int pad_dpu_cur_dither = 4;
static int pad_dpu_cur_igc = 0;
static int pad_dpu_cur_gamut = 0;

static int
pad_dpu_regs_status SYSCTL_HANDLER_ARGS
{
    enum { capacity = 16384 };
    char *text = kalloc_data(capacity, Z_WAITOK | Z_ZERO);
    if (!text) return ENOMEM;
    if (!qvanise_dpu_regs_report || !qvanise_dpu_regs_report(text, capacity)) {
        strlcpy(text, "unavailable\n", capacity);
    }
    int error = SYSCTL_OUT(req, text, strlen(text) + 1);
    kfree_data(text, capacity);
    return error;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_dpu_regs, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_regs_status, "A", "QVANISE DPU boot vs live hardware register dump");

static int
pad_dpu_power_status SYSCTL_HANDLER_ARGS
{
    enum { capacity = 4096 };
    char *text = kalloc_data(capacity, Z_WAITOK | Z_ZERO);
    if (!text) return ENOMEM;
    if (!qvanise_dpu_power_report || !qvanise_dpu_power_report(text, capacity)) {
        strlcpy(text, "unavailable\n", capacity);
    }
    int error = SYSCTL_OUT(req, text, strlen(text) + 1);
    kfree_data(text, capacity);
    return error;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_dpu_power, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_power_status, "A", "QVANISE DPU power, clock, VBIF and QoS status");

static int
pad_dpu_dump_status SYSCTL_HANDLER_ARGS
{
    enum { capacity = 65536 };
    char *text = kalloc_data(capacity, Z_WAITOK | Z_ZERO);
    if (!text) return ENOMEM;
    if (!qvanise_dpu_dump_report || !qvanise_dpu_dump_report(text, capacity)) {
        strlcpy(text, "unavailable\n", capacity);
    }
    int error = SYSCTL_OUT(req, text, strlen(text) + 1);
    kfree_data(text, capacity);
    return error;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_dpu_dump, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_dump_status, "A", "QVANISE guarded DPU/DISPCC/DSI/PHY/VBIF/cmd-db register dump");

static int
pad_dpu_qos_sysctl SYSCTL_HANDLER_ARGS
{
    if (!&qvanise_dpu_qos_enable) return ENODEV;
    int val = __atomic_load_n(&qvanise_dpu_qos_enable, __ATOMIC_ACQUIRE);
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    __atomic_store_n(&qvanise_dpu_qos_enable, val ? 1 : 0, __ATOMIC_RELEASE);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_dpu_qos, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_qos_sysctl, "I", "QVANISE DPU stock-FDT VBIF/SSPP/WB QoS programming enable (0/1)");

static int
pad_dpu_dvfs_sysctl SYSCTL_HANDLER_ARGS
{
    if (!&qvanise_dpu_dvfs_enable) return ENODEV;
    int val = __atomic_load_n(&qvanise_dpu_dvfs_enable, __ATOMIC_ACQUIRE);
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    __atomic_store_n(&qvanise_dpu_dvfs_enable, val ? 1 : 0, __ATOMIC_RELEASE);
    if (!val && qvanise_dpu_set_mdp_khz) (void)qvanise_dpu_set_mdp_khz(514000u);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_dpu_dvfs, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_dvfs_sysctl, "I", "QVANISE DPU automatic MDP DVFS enable (0/1)");

static int
pad_dpu_mdp_khz_sysctl SYSCTL_HANDLER_ARGS
{
    if (!&qvanise_dpu_mdp_override_khz) return ENODEV;
    int val = qvanise_dpu_read_mdp_khz ? (int)qvanise_dpu_read_mdp_khz() : 0;
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    if (val < 0 || val > 600000) return EINVAL;
    __atomic_store_n(&qvanise_dpu_mdp_override_khz, val, __ATOMIC_RELEASE);
    if (val > 0 && qvanise_dpu_set_mdp_khz) {
        if (!qvanise_dpu_set_mdp_khz((uint32_t)val)) return EIO;
    }
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_dpu_mdp_khz, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_mdp_khz_sysctl, "I", "QVANISE DPU MDP core clock in kHz (read=live, write=override, 0=auto)");

static int
pad_dpu_deep_sleep_sysctl SYSCTL_HANDLER_ARGS
{
    if (!&qvanise_dpu_deep_sleep_enable) return ENODEV;
    int val = __atomic_load_n(&qvanise_dpu_deep_sleep_enable, __ATOMIC_ACQUIRE);
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    __atomic_store_n(&qvanise_dpu_deep_sleep_enable, val ? 1 : 0, __ATOMIC_RELEASE);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_dpu_deep_sleep, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_deep_sleep_sysctl, "I", "QVANISE DPU MDSS_CORE_GDSC + DSI PHY deep sleep collapse enable (0/1)");

static int
pad_dpu_cold_reset_sysctl SYSCTL_HANDLER_ARGS
{
    int val = 0;
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    if (val != 1) return EINVAL;
    if (!qvanise_dpu_cold_reset_run) return ENODEV;
    return qvanise_dpu_cold_reset_run() ? EIO : 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_dpu_cold_reset, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_cold_reset_sysctl, "I", "QVANISE DPU trigger full GDSC+PHY+panel cold reset cycle (write 1)");

static int
pad_dpu_gc_override_sysctl SYSCTL_HANDLER_ARGS
{
    int val = __atomic_load_n(&qvanise_dpu_gc_override, __ATOMIC_ACQUIRE);
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    __atomic_store_n(&qvanise_dpu_gc_override, val ? 1 : 0, __ATOMIC_RELEASE);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_dpu_gc_override, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_gc_override_sysctl, "I", "QVANISE DPU allow overriding active firmware DSPP GC LUT (0/1)");

static int
pad_dpu_wide_scanout_sysctl SYSCTL_HANDLER_ARGS
{
    int val = __atomic_load_n(&qvanise_dpu_wide_scanout, __ATOMIC_ACQUIRE);
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    __atomic_store_n(&qvanise_dpu_wide_scanout, val ? 1 : 0, __ATOMIC_RELEASE);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_dpu_wide_scanout, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_wide_scanout_sysctl, "I", "QVANISE DPU zero-copy 10-bit (l10r) and FP16 (RGhA) direct scanout (0/1)");

static int
pad_dpu_hsic_sysctl SYSCTL_HANDLER_ARGS
{
    int val = pad_dpu_cur_hsic;
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    if (!qvanise_dpu_set_hsic_run) return ENODEV;
    if (qvanise_dpu_set_hsic_run((uint32_t)val)) return EIO;
    pad_dpu_cur_hsic = val;
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_dpu_hsic, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_hsic_sysctl, "I", "QVANISE DSPP PA HSIC packed signed bytes (hue|sat<<8|val<<16|cont<<24)");

static int
pad_dpu_dither_sysctl SYSCTL_HANDLER_ARGS
{
    int val = pad_dpu_cur_dither;
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    if (val < 0 || val > 4) return EINVAL;
    if (!qvanise_dpu_set_dither_run) return ENODEV;
    if (qvanise_dpu_set_dither_run((unsigned)val)) return EIO;
    pad_dpu_cur_dither = val;
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_dpu_dither, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_dither_sysctl, "I", "QVANISE DSPP+PP dither mode (0=off, 1=spatial, 2=temporal, 3=luma, 4=auto)");

static int
pad_dpu_igc_sysctl SYSCTL_HANDLER_ARGS
{
    int val = pad_dpu_cur_igc;
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    if (val < 0 || val > 4) return EINVAL;
    if (!qvanise_dpu_set_igc_run) return ENODEV;
    if (qvanise_dpu_set_igc_run((unsigned)val)) return EIO;
    pad_dpu_cur_igc = val;
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_dpu_igc, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_igc_sysctl, "I", "QVANISE DSPP IGC v4.0 LUTDMA mode (0=off, 1=identity, 2=gamma2, 3=qdcm_std, 4=qdcm_hdr)");

static int
pad_dpu_gamut_sysctl SYSCTL_HANDLER_ARGS
{
    int val = pad_dpu_cur_gamut;
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    if (val < 0 || val > 4) return EINVAL;
    if (!qvanise_dpu_set_gamut_run) return ENODEV;
    if (qvanise_dpu_set_gamut_run((unsigned)val)) return EIO;
    pad_dpu_cur_gamut = val;
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_dpu_gamut, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_gamut_sysctl, "I", "QVANISE DSPP 3D Gamut v4.3 LUTDMA mode (0=off, 1=identity, 2=warm, 3=qdcm_std, 4=qdcm_hdr)");

static int
pad_dpu_dim_sysctl SYSCTL_HANDLER_ARGS
{
    uint32_t val = pad_dpu_cur_dim;
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    if (!qvanise_dpu_set_dim_run) return ENODEV;
    if (qvanise_dpu_set_dim_run(val)) return EIO;
    pad_dpu_cur_dim = val;
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_dpu_dim, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_dim_sysctl, "IU", "DPU LM dim overlay ARGB");

extern bool qvanise_dpu_ubwc_ready(void) __attribute__((weak_import));
static int
pad_dpu_ubwc_scanout_sysctl SYSCTL_HANDLER_ARGS
{
    int requested = 0, changed = 0;
    const bool ready = qvanise_dpu_ubwc_ready && qvanise_dpu_ubwc_ready();
    int active = ready ? __atomic_load_n(&qvanise_dpu_ubwc_scanout, __ATOMIC_RELAXED) : 0;
    const int error = sysctl_io_number(req, active, sizeof(active), &requested, &changed);
    if (error || !changed) return error;
    if (requested < 0 || requested > 2) return EINVAL;
    if (requested && !ready) return ENOTSUP;
    __atomic_store_n(&qvanise_dpu_ubwc_scanout, requested, __ATOMIC_RELAXED);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_dpu_ubwc_scanout, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_ubwc_scanout_sysctl, "I", "Enable QVANISE DPU UBWC 4.0 direct scanout (0=off, 1=apps, 2=all)");

static int
pad_timed_present_sysctl SYSCTL_HANDLER_ARGS
{
    int requested = 0, changed = 0;
    int active = __atomic_load_n(&qvanise_timed_present_mode, __ATOMIC_RELAXED);
    const int error = sysctl_io_number(req, active, sizeof(active), &requested, &changed);
    if (error || !changed) return error;
    if (requested != 0 && requested != 1) return EINVAL;
    __atomic_store_n(&qvanise_timed_present_mode, requested, __ATOMIC_RELAXED);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_timed_present, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_timed_present_sysctl, "I", "Enable QVANISE SwitchTimedPresent pacing");

static int
pad_relbuf_notify_sysctl SYSCTL_HANDLER_ARGS
{
    int requested = 0, changed = 0;
    int active = __atomic_load_n(&qvanise_relbuf_notify_mode, __ATOMIC_RELAXED);
    const int error = sysctl_io_number(req, active, sizeof(active), &requested, &changed);
    if (error || !changed) return error;
    if (requested != 0 && requested != 1) return EINVAL;
    __atomic_store_n(&qvanise_relbuf_notify_mode, requested, __ATOMIC_RELAXED);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_relbuf_notify, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_relbuf_notify_sysctl, "I", "Enable QVANISE IOMobileFramebufferRelbufInfo type-7 notifications");

#if (defined(XNU_PAD_DPU_COMMIT_ACTIVE) && XNU_PAD_DPU_COMMIT_ACTIVE) || defined(XNU_PAD_A750_GRAPHICS)
static int
pad_set_boolean(int *mode, struct sysctl_req *req)
{
    int requested = 0, changed = 0;
    int active = __atomic_load_n(mode, __ATOMIC_RELAXED);
    int error = sysctl_io_number(req, active, sizeof(active), &requested, &changed);
    if (error || !changed) {
        return error;
    }
    if (requested != 0 && requested != 1) {
        return EINVAL;
    }
    __atomic_store_n(mode, requested, __ATOMIC_RELAXED);
    return 0;
}
#endif

#if defined(XNU_PAD_DPU_COMMIT_ACTIVE) && XNU_PAD_DPU_COMMIT_ACTIVE
int qvanise_dpu_overlap_mode = 1;
int qvanise_dpu_shared_clean = 0;
int qvanise_dpu_skip_gpu_clean = 1;
int qvanise_dpu_reuse_layout = 1;
int qvanise_dpu_concurrent_wb = 1;

static int
pad_dpu_concurrent_wb SYSCTL_HANDLER_ARGS
{
    return pad_set_boolean(&qvanise_dpu_concurrent_wb,req);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_dpu_concurrent_wb, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_concurrent_wb, "I", "Allow scanout to advance during DCWB hardware waits");

static int
pad_dpu_reuse_layout SYSCTL_HANDLER_ARGS
{
    return pad_set_boolean(&qvanise_dpu_reuse_layout,req);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_dpu_reuse_layout, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_reuse_layout, "I", "Reuse a latched DPU layout on address-only flips");

static int
pad_dpu_skip_gpu_clean SYSCTL_HANDLER_ARGS
{
    return pad_set_boolean(&qvanise_dpu_skip_gpu_clean, req);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_dpu_skip_gpu_clean, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_skip_gpu_clean, "I", "Skip redundant CPU scanout clean when Adreno already cleaned and invalidated the surface");

static int
pad_dpu_shared_clean SYSCTL_HANDLER_ARGS
{
    return pad_set_boolean(&qvanise_dpu_shared_clean, req);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_dpu_shared_clean, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_shared_clean, "I", "Distribute remaining direct scanout cache ranges between the caller and its worker");

static int
pad_dpu_swap_overlap SYSCTL_HANDLER_ARGS
{
    return pad_set_boolean(&qvanise_dpu_overlap_mode, req);
}

SYSCTL_PROC(_hw, OID_AUTO, qvanise_dpu_swap_overlap, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_swap_overlap, "I", "Queue the next direct display swap while the programmed frame awaits vblank");
#endif

#if defined(XNU_PAD_A750_GRAPHICS)
int qvanise_gpu_display_wake = 1;
int qvanise_gpu_measured_bw = 1;
int qvanise_gpu_ifpc_pause = 0;
int qvanise_gpu_min_level = 0;
int qvanise_gpu_max_level = 0;
int qvanise_gpu_bcl = 0;
static int
pad_gpu_display_wake SYSCTL_HANDLER_ARGS
{
    return pad_set_boolean(&qvanise_gpu_display_wake, req);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_gpu_display_wake, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_gpu_display_wake, "I", "Wake the GPU governor on a pending 120 Hz display fence");
static int
pad_gpu_measured_bw SYSCTL_HANDLER_ARGS
{
    return pad_set_boolean(&qvanise_gpu_measured_bw, req);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_gpu_measured_bw, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_gpu_measured_bw, "I", "Use measured A750 bus traffic for GMU average bandwidth");
static int
pad_gpu_ifpc_pause SYSCTL_HANDLER_ARGS
{
    return pad_set_boolean(&qvanise_gpu_ifpc_pause, req);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_gpu_ifpc_pause, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_gpu_ifpc_pause, "I", "Hold GMU keepalive to pause A750 IFPC");
static int
pad_gpu_bcl SYSCTL_HANDLER_ARGS
{
    return pad_set_boolean(&qvanise_gpu_bcl, req);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_gpu_bcl, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_gpu_bcl, "I", "Enable GMU BCL feature control");
static int
pad_gpu_level_bound(int *slot, struct sysctl_req *req)
{
    int value = __atomic_load_n(slot, __ATOMIC_RELAXED);
    const int error = sysctl_handle_int(NULL, &value, 0, req);
    if (error || !req->newptr) return error;
    if (value < 0 || value > 12) return EINVAL;
    __atomic_store_n(slot, value, __ATOMIC_RELAXED);
    return 0;
}
static int
pad_gpu_min_level SYSCTL_HANDLER_ARGS
{
    return pad_gpu_level_bound(&qvanise_gpu_min_level, req);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_gpu_min_level, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_gpu_min_level, "I", "Optional minimum A750 DCVS OPP level (0=auto, 1..12)");
static int
pad_gpu_max_level SYSCTL_HANDLER_ARGS
{
    return pad_gpu_level_bound(&qvanise_gpu_max_level, req);
}
SYSCTL_PROC(_hw, OID_AUTO, qvanise_gpu_max_level, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_gpu_max_level, "I", "Optional maximum A750 DCVS OPP level (0=auto, 1..12)");
#endif

static int
pad_monotonic_clock SYSCTL_HANDLER_ARGS
{
    uint64_t sample[2] = { 0 };
    size_t size = req->oldlen > sizeof(sample[0]) ? sizeof(sample) : sizeof(sample[0]);
    if (req->oldptr) {
        int error = qvanise_read_monotonic_rtc(sample);
        if (error) {
            return error;
        }
    }
    return SYSCTL_OUT(req, sample, size);
}

static long long pad_rtc_resolution_us = 1000000;
SYSCTL_OID_MANUAL(_kern, OID_AUTO, monotonicclock_rate_usecs, CTLTYPE_QUAD | CTLFLAG_RD | CTLFLAG_KERN,
    &pad_rtc_resolution_us, 0, sysctl_handle_quad, "Q", "PMK8550 counter resolution in microseconds");
SYSCTL_OID_MANUAL(_kern, OID_AUTO, monotonicclock_usecs, CTLTYPE_QUAD | CTLFLAG_RD | CTLFLAG_KERN,
    NULL, 0, pad_monotonic_clock, "Q", "PMK8550 elapsed microseconds with optional Mach time sample");

void qvanise_publish_monotonic_clock(void);
void
qvanise_publish_monotonic_clock(void)
{
    static bool published;
    if (qvanise_read_monotonic_rtc && !__atomic_exchange_n(&published, true, __ATOMIC_ACQ_REL)) {
        sysctl_register_oid(&sysctl__kern_monotonicclock_rate_usecs);
        sysctl_register_oid(&sysctl__kern_monotonicclock_usecs);
    }
}

static int
pad_halt_restart(unsigned int type)
{
    switch (type) {
    case kPEHaltCPU:
        if (qvanise_pmic_wdt_disable) {
            qvanise_pmic_wdt_disable();
        }
        return (int32_t)pad_psci_system_off();
    case kPERestartCPU:
    case kPEPanicRestartCPU:
    case kPEPanicRestartCPUNoCallouts:
        if (qvanise_pmic_wdt_arm_emergency) {
            qvanise_pmic_wdt_arm_emergency(8);
        }
        if (qvanise_sdi_disable_atomic) {
            qvanise_sdi_disable_atomic();
        }
        {
            const int32_t rc = (int32_t)pad_psci_system_reset();
            if (qvanise_pmic_wdt_arm_emergency) {
                qvanise_pmic_wdt_arm_emergency(2);
            }
            if (qvanise_pmic_sw_hard_reset) {
                qvanise_pmic_sw_hard_reset();
            }
            return rc;
        }
    default:
        return -1;
    }
}

// Called during single-threaded startup. XNU invokes the platform hook
// after its normal shutdown notifications and filesystem shutdown.
__startup_func
static void
pad_register_restart(void)
{
    if (PE_halt_restart == NULL) {
        PE_halt_restart = pad_halt_restart;
    }
}
STARTUP(SYSCTL, STARTUP_RANK_LAST, pad_register_restart);
#endif

__startup_func
static void
pad_reset_after_page_check(void)
{
    uint64_t frequency, start, now;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r" (frequency));
    if (frequency == 0 || frequency > UINT32_MAX) {
        return;
    }

    // A dedicated first-entry image uses this delay as a signal when the
    // framebuffer is unavailable. The counter works with IRQs masked.
    __asm__ volatile("isb\n\tmrs %0, cntvct_el0" : "=r" (start));
    do {
        __asm__ volatile("isb\n\tmrs %0, cntvct_el0" : "=r" (now));
    } while (now - start < frequency * 8);

    const uint64_t status = pad_psci_system_reset();
    printf("QVANISE page checkpoint: PSCI returned 0x%llx\n", (unsigned long long)status);
}

// This runs on the boot CPU after VM and the console are initialized, before
// IOKit starts the board drivers. Log the live register, not TCR_EL1_BOOT.
__startup_func
static void
pad_report_page_granules(void)
{
    int enabled = 0;
    if (!PE_parse_boot_argn("qvanise-page-diag", &enabled, sizeof(enabled)) || enabled < 1 || enabled > 2) {
        return;
    }

    uint64_t tcr, sctlr;
    __asm__ volatile("mrs %0, tcr_el1" : "=r" (tcr));
    __asm__ volatile("mrs %0, sctlr_el1" : "=r" (sctlr));
    unsigned tg0 = (tcr >> TCR_TG0_GRANULE_SHIFT) & TCR_TG0_GRANULE_MASK;
    unsigned tg1 = (tcr >> TCR_TG1_GRANULE_SHIFT) & TCR_TG1_GRANULE_MASK;
    printf("QVANISE pages: TCR_EL1=0x%llx TG0=%u TG1=%u MMU=%u arm_shift=%u vm_shift=%d vm_bytes=%llu\n",
        (unsigned long long)tcr, tg0, tg1, (unsigned)(sctlr & 1),
        (unsigned)ARM_PGSHIFT, page_shift, (unsigned long long)page_size);

    if (enabled == 2 && tg0 == 2 && tg1 == 1 && (sctlr & 1) && ARM_PGSHIFT == 14 &&
        page_shift == 14 && page_size == 16384) {
        pad_reset_after_page_check();
    }
}
STARTUP(SYSCTL, STARTUP_RANK_LAST, pad_report_page_granules);

void native_exit_trace(int pid, const char *name, int status);
void native_exit_trace(int pid, const char *name, int status) {
    int enabled = 0;
    if (PE_parse_boot_argn("exec-log", &enabled, sizeof(enabled)) && enabled)
        printf("QVANISE exit: pid=%d name=%s status=%d\n", pid, name ? name : "?", status);
}

#if defined(XNU_PAD_DIRECT_UFS) && XNU_PAD_DIRECT_UFS
extern void qvanise_sample_display_wait(task_t, const char *, int, bool);
static unsigned pad_display_wait_lock;
static char pad_windowserver_wait[448];
static char pad_loginwindow_wait[448];
static char pad_kernelmanagerd_wait[448];
static char pad_user_account_updater_wait[448];
static char pad_desktop_session[128];
static char pad_windowserver_exit[160];
static char pad_loginwindow_exit[160];
static char pad_authd_exit[160];
static char pad_securityagent_exit[160];
static char pad_user_account_updater_exit[160];
static bool pad_desktop_processes_ready;

bool qvanise_desktop_processes_running(void);
bool
qvanise_desktop_processes_running(void)
{
    return __atomic_load_n(&pad_desktop_processes_ready, __ATOMIC_ACQUIRE);
}

void qvanise_note_desktop_exit(const char *, int, int, unsigned, uint64_t);
void
qvanise_note_desktop_exit(const char *name, int pid, int status, unsigned reason_namespace, uint64_t reason)
{
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("qvanise-boot-trace", &enabled, sizeof(enabled)) || enabled != 1)
        return;
    if (!strcmp(name, "WindowServer") || !strcmp(name, "loginwindow"))
        __atomic_store_n(&pad_desktop_processes_ready, false, __ATOMIC_RELEASE);
    if (__atomic_exchange_n(&pad_display_wait_lock, 1, __ATOMIC_ACQUIRE))
        return;
    char *line = pad_loginwindow_exit;
    if (!strcmp(name, "WindowServer"))
        line = pad_windowserver_exit;
    else if (!strcmp(name, "authd"))
        line = pad_authd_exit;
    else if (!strcmp(name, "SecurityAgent"))
        line = pad_securityagent_exit;
    else if (!strcmp(name, "UserAccountUpdat"))
        line = pad_user_account_updater_exit;
    snprintf(line, sizeof(pad_windowserver_exit),
        "QVANISE desktop exit: %s pid=%d status=%#x reason=%u:%llu",
        name, pid, (unsigned)status, reason_namespace, (unsigned long long)reason);
    __atomic_store_n(&pad_display_wait_lock, 0, __ATOMIC_RELEASE);
}

void qvanise_note_display_primary_sample(const char *name, const char *line);
void
qvanise_note_display_primary_sample(const char *name, const char *line)
{
    if (__atomic_exchange_n(&pad_display_wait_lock, 1, __ATOMIC_ACQUIRE))
        return;
    if (!strcmp(name, "WindowServer"))
        strlcpy(pad_windowserver_wait, line, sizeof(pad_windowserver_wait));
    if (!strcmp(name, "loginwindow"))
        strlcpy(pad_loginwindow_wait, line, sizeof(pad_loginwindow_wait));
    if (!strcmp(name, "kernelmanagerd"))
        strlcpy(pad_kernelmanagerd_wait, line, sizeof(pad_kernelmanagerd_wait));
    if (!strcmp(name, "UserAccountUpdater"))
        strlcpy(pad_user_account_updater_wait, line, sizeof(pad_user_account_updater_wait));
    __atomic_store_n(&pad_display_wait_lock, 0, __ATOMIC_RELEASE);
}

unsigned qvanise_copy_display_wait_samples(char *text, size_t capacity);
static char pad_authd_peer_lookups[4][104];

void qvanise_note_authd_peer_lookup(unsigned, int, int, unsigned, unsigned, int);
void
qvanise_note_authd_peer_lookup(unsigned kind, int caller, int target, unsigned operation,
    unsigned detail, int result)
{
    unsigned enabled = 0;
    if (kind >= sizeof(pad_authd_peer_lookups) / sizeof(pad_authd_peer_lookups[0]) ||
        !PE_parse_boot_argn("qvanise-boot-trace", &enabled, sizeof(enabled)) || enabled != 1 ||
        __atomic_exchange_n(&pad_display_wait_lock, 1, __ATOMIC_ACQUIRE))
        return;
    char *line = pad_authd_peer_lookups[kind];
    snprintf(line, sizeof(pad_authd_peer_lookups[0]),
        "QVANISE authd peer: kind=%u caller=%d target=%d op=%u detail=%u result=%d",
        kind, caller, target, operation, detail, result);
    __atomic_store_n(&pad_display_wait_lock, 0, __ATOMIC_RELEASE);
}

unsigned
qvanise_copy_display_wait_samples(char *text, size_t capacity)
{
    if (__atomic_exchange_n(&pad_display_wait_lock, 1, __ATOMIC_ACQUIRE))
        return 0;
    const char *const lines[] = {pad_desktop_session, pad_user_account_updater_wait, pad_user_account_updater_exit,
        pad_windowserver_exit, pad_loginwindow_exit, pad_authd_exit, pad_securityagent_exit,
        pad_authd_peer_lookups[0], pad_authd_peer_lookups[1], pad_authd_peer_lookups[2], pad_authd_peer_lookups[3],
        pad_windowserver_wait, pad_loginwindow_wait, pad_kernelmanagerd_wait};
    size_t written = 0;
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); ++i) {
        const size_t length = strlen(lines[i]);
        if (length && length < capacity - written) {
            memcpy(text + written, lines[i], length);
            written += length;
            text[written++] = '\n';
        }
    }
    __atomic_store_n(&pad_display_wait_lock, 0, __ATOMIC_RELEASE);
    return (unsigned)written;
}

struct pad_display_wait_snapshot {
    bool primary;
    int windowserver, loginwindow, finder, dock, setup, user_account_updater;
};

static int
padSampleDisplayProcess(proc_t proc, void *arg)
{
    struct pad_display_wait_snapshot *snapshot = arg;
    const char *name = proc_best_name(proc);
    const int pid = proc_pid(proc);
    if (!strcmp(name, "WindowServer")) {
        snapshot->windowserver = pid;
        qvanise_sample_display_wait(proc_task(proc), name, pid, snapshot->primary);
    } else if (!strcmp(name, "loginwindow")) {
        snapshot->loginwindow = pid;
        qvanise_sample_display_wait(proc_task(proc), name, pid, true);
    } else if (!strcmp(name, "kernelmanagerd")) {
        qvanise_sample_display_wait(proc_task(proc), name, pid, true);
    } else if (!strcmp(name, "Finder")) {
        snapshot->finder = pid;
    } else if (!strcmp(name, "Dock")) {
        snapshot->dock = pid;
    } else if (!strcmp(name, "Setup Assistant")) {
        snapshot->setup = pid;
    } else if (!strcmp(name, "UserAccountUpdater") || !strcmp(name, "UserAccountUpdat")) {
        snapshot->user_account_updater = pid;
        qvanise_sample_display_wait(proc_task(proc), "UserAccountUpdater", pid, true);
    } else if (!snapshot->primary && !strcmp(name, "clocksyncd")) {
        qvanise_sample_display_wait(proc_task(proc), name, pid, false);
    }
    return PROC_RETURNED;
}

void qvanise_display_wait_snapshot(bool primary);
void
qvanise_display_wait_snapshot(bool primary)
{
    struct pad_display_wait_snapshot snapshot = {.primary = primary};
    proc_iterate(PROC_ALLPROCLIST | PROC_NOWAITTRANS, padSampleDisplayProcess, &snapshot, NULL, NULL);
    __atomic_store_n(&pad_desktop_processes_ready,
        snapshot.windowserver && snapshot.loginwindow && snapshot.finder && snapshot.dock,
        __ATOMIC_RELEASE);
    if (__atomic_exchange_n(&pad_display_wait_lock, 1, __ATOMIC_ACQUIRE))
        return;
    snprintf(pad_desktop_session, sizeof(pad_desktop_session),
        "QVANISE session: WindowServer=%d loginwindow=%d Finder=%d Dock=%d SetupAssistant=%d UserAccountUpdater=%d",
        snapshot.windowserver, snapshot.loginwindow, snapshot.finder, snapshot.dock, snapshot.setup,
        snapshot.user_account_updater);
    __atomic_store_n(&pad_display_wait_lock, 0, __ATOMIC_RELEASE);
}

// Keep the last delivered exception for PID 1 while the Boot trace is enabled.
// The exit path formats it into the existing panic record.
static unsigned init_fault_enabled;
static unsigned init_fault_lock;
static uint64_t init_image_base;
static uint64_t watchdog_image_base;
static int watchdog_image_pid;
static uint64_t windowserver_image_base;
static int windowserver_image_pid;
static struct {
    unsigned valid;
    int exception;
    uint64_t code, subcode, pc, lr, sp, esr, far, slide, tcr;
    uint64_t x0, x1, x16, x17;
} init_fault;

__startup_func
static void
pad_init_fault_trace(void)
{
    PE_parse_boot_argn("qvanise-boot-trace", &init_fault_enabled, sizeof(init_fault_enabled));
}
STARTUP(SYSCTL, STARTUP_RANK_LAST, pad_init_fault_trace);

void qvanise_note_init_exec(uint64_t image_base);
void
qvanise_note_init_exec(uint64_t image_base)
{
    if (init_fault_enabled && proc_selfpid() == 1)
        __atomic_store_n(&init_image_base, image_base, __ATOMIC_RELAXED);
}

void qvanise_note_watchdog_exec(int pid, uint64_t image_base);
void
qvanise_note_watchdog_exec(int pid, uint64_t image_base)
{
    if (!init_fault_enabled)
        return;
    __atomic_store_n(&watchdog_image_base, image_base, __ATOMIC_RELAXED);
    __atomic_store_n(&watchdog_image_pid, pid, __ATOMIC_RELEASE);
}

void qvanise_note_windowserver_exec(int pid, uint64_t image_base);
void
qvanise_note_windowserver_exec(int pid, uint64_t image_base)
{
    if (!init_fault_enabled)
        return;
    __atomic_store_n(&windowserver_image_base, image_base, __ATOMIC_RELAXED);
    __atomic_store_n(&windowserver_image_pid, pid, __ATOMIC_RELEASE);
}

void qvanise_capture_init_fault(int exception, const int64_t *codes, unsigned count,
                              void *saved_state, uint32_t slide);
void
qvanise_capture_init_fault(int exception, const int64_t *codes, unsigned count,
                          void *saved_state, uint32_t slide)
{
    if (!init_fault_enabled || proc_selfpid() != 1)
        return;
    const int type = exception & ~EXC_PTRAUTH_BIT;
    if (type != EXC_BAD_ACCESS && type != EXC_BAD_INSTRUCTION &&
        type != EXC_ARITHMETIC && type != EXC_BREAKPOINT)
        return;
    arm_saved_state_t *state = saved_state;
    if (!state || !is_saved_state64(state) ||
        __atomic_exchange_n(&init_fault_lock, 1, __ATOMIC_ACQUIRE))
        return;

    init_fault.exception = exception;
    init_fault.code = count ? (uint64_t)codes[0] : 0;
    init_fault.subcode = count > 1 ? (uint64_t)codes[1] : 0;
    init_fault.pc = get_saved_state_pc(state);
    init_fault.lr = get_saved_state_lr(state);
    init_fault.sp = get_saved_state_sp(state);
    init_fault.esr = get_saved_state_esr(state);
    init_fault.far = get_saved_state_far(state);
    init_fault.slide = slide;
    __asm__ volatile("mrs %0, tcr_el1" : "=r"(init_fault.tcr));
    init_fault.x0 = get_saved_state_reg(state, 0);
    init_fault.x1 = get_saved_state_reg(state, 1);
    init_fault.x16 = get_saved_state_reg(state, 16);
    init_fault.x17 = get_saved_state_reg(state, 17);
    init_fault.valid = 1;
    __atomic_store_n(&init_fault_lock, 0, __ATOMIC_RELEASE);
}

static void
padAppendUserStack(char *out, size_t capacity, size_t used, uint64_t image_base)
{
    uintptr_t frames[16];
    struct backtrace_user_info info = BTUINFO_INIT;
    const unsigned count = backtrace_user(frames, sizeof(frames) / sizeof(frames[0]), NULL, &info);
    int written = snprintf(out + used, capacity - used,
        "image_base=%#llx unwind_error=%d frames=",
        image_base, info.btui_error);
    if (written < 0 || (size_t)written >= capacity - used)
        return;
    used += (size_t)written;
    for (unsigned i = 0; i < count; ++i) {
        written = snprintf(out + used, capacity - used, " %#llx", (unsigned long long)frames[i]);
        if (written < 0 || (size_t)written >= capacity - used)
            return;
        used += (size_t)written;
    }
}

void qvanise_trace_windowserver_abort(int pid);
void
qvanise_trace_windowserver_abort(int pid)
{
    if (!init_fault_enabled || pid != proc_selfpid())
        return;
    const uint64_t base = __atomic_load_n(&windowserver_image_pid, __ATOMIC_ACQUIRE) == pid
        ? __atomic_load_n(&windowserver_image_base, __ATOMIC_RELAXED) : 0;
    char report[512];
    const int prefix = snprintf(report, sizeof(report), "QVANISE WindowServer SIGABRT pid=%d ", pid);
    padAppendUserStack(report, sizeof(report), (size_t)prefix, base);
    printf("%s\n", report);
}

void qvanise_trace_windowserver_metal_error(user_addr_t payload, uint32_t length);
void
qvanise_trace_windowserver_metal_error(user_addr_t payload, uint32_t length)
{
    if (!init_fault_enabled || !payload || !length)
        return;

    char message[897];
    const size_t bytes = length < sizeof(message) ? length : sizeof(message) - 1;
    const int error = copyin(payload, message, bytes);
    if (error) {
        printf("QVANISE WindowServer Metal library pid=%d payload_bytes=%u copy_error=%d\n",
            proc_selfpid(), length, error);
        return;
    }
    message[bytes] = '\0';
    for (size_t i = 0; i < bytes && message[i]; ++i) {
        if ((unsigned char)message[i] < 32 || (unsigned char)message[i] > 126)
            message[i] = ' ';
    }
    printf("QVANISE WindowServer Metal library pid=%d payload_bytes=%u: %s\n",
        proc_selfpid(), length, message);
}

void qvanise_append_watchdog_fault(int pid, int signal, char *out, size_t capacity);
void
qvanise_append_watchdog_fault(int pid, int signal, char *out, size_t capacity)
{
    if (!init_fault_enabled || signal != SIGTRAP || pid != proc_selfpid())
        return;
    const size_t used = strnlen(out, capacity);
    if (used == capacity)
        return;

    arm_saved_state_t *state = find_user_regs(current_thread());
    if (!state || !is_saved_state64(state))
        return;
    const uint64_t pc = get_saved_state_pc(state);
    const uint64_t x0 = get_saved_state_reg(state, 0);
    uint32_t instruction = 0;
    const int instruction_error = copyin(pc, &instruction, sizeof(instruction));
    char message[161] = { 0 };
    size_t copied = 0;
    if (copyinstr(x0, message, sizeof(message), &copied))
        message[0] = '\0';
    for (size_t i = 0; message[i]; ++i) {
        if ((unsigned char)message[i] < 32 || (unsigned char)message[i] > 126)
            message[i] = '?';
    }
    const int written = snprintf(out + used, capacity - used,
        "\nwatchdogd SIGTRAP PC=%#llx ESR=%#llx insn=%#x insn_error=%d x0=%#llx message=%.160s\n",
        pc, get_saved_state_esr(state), instruction, instruction_error, x0, message);
    if (written < 0 || (size_t)written >= capacity - used)
        return;
    const uint64_t base = __atomic_load_n(&watchdog_image_pid, __ATOMIC_ACQUIRE) == pid
        ? __atomic_load_n(&watchdog_image_base, __ATOMIC_RELAXED) : 0;
    padAppendUserStack(out, capacity, used + (size_t)written, base);
}

void qvanise_format_init_fault(const char *prefix, int signal, int sender,
                             char *out, size_t capacity);
void
qvanise_format_init_fault(const char *prefix, int signal, int sender,
                         char *out, size_t capacity)
{
    int length = snprintf(out, capacity, "%s", prefix);
    if (!init_fault_enabled || length < 0 || (size_t)length >= capacity)
        return;

    if (signal == SIGABRT && proc_selfpid() == 1) {
        const uint64_t image_base = __atomic_load_n(&init_image_base, __ATOMIC_RELAXED);
        const int written = snprintf(out + length, capacity - (size_t)length,
            "\nPID 1 SIGABRT si_pid=%d ", sender);
        if (written >= 0 && (size_t)written < capacity - (size_t)length)
            padAppendUserStack(out, capacity, (size_t)length + (size_t)written, image_base);
        return;
    }

    if (__atomic_exchange_n(&init_fault_lock, 1, __ATOMIC_ACQUIRE))
        return;
    // The aborted thread can have run another exception handler before exit.
    __typeof__(init_fault) fault = init_fault;
    __atomic_store_n(&init_fault_lock, 0, __ATOMIC_RELEASE);
    if (!fault.valid)
        return;
    snprintf(out + length, capacity - (size_t)length,
        "\nPID 1 last EL0 exception=%d code=%#llx subcode=%#llx"
        "\nPC=%#llx LR=%#llx SP=%#llx ESR=%#llx FAR=%#llx cache_slide=%#llx TCR=%#llx"
        "\nx0=%#llx x1=%#llx x16=%#llx x17=%#llx",
        fault.exception, fault.code, fault.subcode, fault.pc, fault.lr, fault.sp,
        fault.esr, fault.far, fault.slide, fault.tcr, fault.x0, fault.x1, fault.x16, fault.x17);
}
#endif
