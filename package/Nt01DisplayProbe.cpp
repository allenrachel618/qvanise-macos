// SPDX-License-Identifier: BSD-2-Clause-Patent
// NT01 macOS 27.3 (26C5035r) NativeLegacyDisplay lifecycle probe and board dispatcher.
// Mirrors the proven IOMobileFramebufferLegacy registration contract and dispatches
// every self-contained NT01 hardware probe after IOSurface/IOKit boot readiness.
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSSerialize.h>
#include <libkern/c++/OSString.h>
#include <sys/sysctl.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include <mach/kmod.h>
#include <mach/mach_time.h>
#include <string.h>
#include "Nt01Hardware.h"
#include "Nt01Thermal.h"

extern "C" kmod_info_t g_kernel_kmod_info;
extern "C" void native_legacy_display_static_init(void) __asm__("__GLOBAL__sub_I_NativeLegacyDisplay.cpp");
extern "C" IOService *native_legacy_display_allocate(void);
extern "C" void native_gop_presenter_static_init(void) __asm__("__GLOBAL__sub_I_NativeGOPPresenter.cpp");
extern "C" IOService *native_gop_presenter_create(void);
extern "C" bool native_gop_gpu_offer(IOService *, void *display, IOMemoryDescriptor *, uint64_t stride,
                                     uint32_t width, uint32_t height, uint32_t format);
extern "C" void native_gop_presenter_set_source(IOService *presenter, IOService *nub);
extern "C" kern_return_t OSKextLoadKextWithIdentifier(const char *);

// NT01 hardware probe entry points (strong symbols linked in libNativeLegacyDisplay.late.a).
extern "C" const char *nt01_builtin_boot_args_anchor(void);
extern "C" void nt01_boot_reset_install_platform(void);
extern "C" void nt01_boot_watchdog_start(void);
extern "C" void nt01_thermal_probe(void);
extern "C" void nt01_software_aes_probe(void);
extern "C" void nt01_keystore_probe(void);
extern "C" void nt01_ethernet_probe(void);
extern "C" void nt01_cpufreq_probe(void);
extern "C" void nt01_gpu_power_probe(void);
extern "C" void nt01_touch_probe(void);
extern "C" void nt01_wifi_probe(void);
extern "C" void nt01_usb_probe(void);
extern "C" void nt01_adsp_prepare(void);
extern "C" void nt01_adsp_probe(void);
extern "C" void nt01_battery_probe(void);
extern "C" void nt01_audio_probe(void);
extern "C" void nt01_buttons_probe(void);
extern "C" void nt01_backlight_probe(void);
extern "C" {
extern volatile uint32_t native_legacy_panel_off;
extern volatile uint32_t nt01_diag_overlay_enabled;
extern volatile uint32_t nt01_diag_overlay_swap_gen;
bool nt01_backlight_is_blanked(void);
IOReturn nt01_legacy_display_set_sleep(IOService *display, bool sleep);
void nt01_diag_overlay_render(volatile void *fb, uint64_t fbBytes, uint64_t fbStride,
                              uint32_t physW, uint32_t physH, unsigned rot);
volatile uint32_t nt01_display_sleep_state;
volatile uint32_t nt01_display_sleep_reqs;
extern volatile uint32_t native_legacy_transfer_calls;
extern volatile uint32_t nt01_gop_par_attr;
extern volatile uint64_t nt01_flush_last_ticks;
extern volatile uint64_t native_legacy_copy_last;
extern volatile uint64_t native_legacy_copy_max;
extern volatile uint64_t native_legacy_copy_n;
extern volatile uint32_t nt01_copy_kb_last;
extern volatile uint32_t nt01_copy_fmt_last;
extern volatile uint32_t nt01_cpufreq_voted_mhz[NT01_EPSS_DOMAIN_COUNT];
extern volatile uint32_t nt01_gpu_cur_level;
extern volatile uint32_t nt01_gpu_cur_mhz;
extern volatile uint32_t nt01_gpu_dcvs_changes;
extern volatile uint32_t nt01_usb_stats[6];
extern volatile uint32_t nt01_wifi_stats[16];
extern volatile int32_t nt01_adsp_stats[16];
extern volatile int32_t nt01_battery_stats[16];
extern volatile int32_t native_buttons_stats[10];
extern int32_t nt01_thermal_cpu_max_deci_c(void);
extern int32_t nt01_thermal_gpu_deci_c(void);
void nt01_hid_pulse_wake(void);
bool nt01_display_is_asleep(void);
void nt01_display_sleep_request(bool sleep);
}

namespace {
IOLock *gDisplaySleepLock;
IOLock *gGccVoteLock;
struct sysctl_oid gPerfDiagOid;
int gPerfDiagSysctlRegistered;
struct Nt01SwapSnap {
    volatile uint32_t seq, acc, rej, reason, dimsW, dimsH;
    volatile uint32_t sx, sy, sw, sh, dx, dy, dw, dh, rot;
};
Nt01SwapSnap gNt01SwapSnap = {};

unsigned ticksToUs(uint64_t ticks) {
    if (!ticks) return 0u;
    uint64_t ns = 0ull;
    absolutetime_to_nanoseconds(ticks, &ns);
    return static_cast<unsigned>((ns + 500ull) / 1000ull);
}

int perfDiagSysctl(struct sysctl_oid *, void *, int, struct sysctl_req *req) {
    char buf[768];
    const unsigned ma = __atomic_load_n(&nt01_gop_par_attr, __ATOMIC_RELAXED) & 0xffu;
    const unsigned flUs = ticksToUs(__atomic_load_n(&nt01_flush_last_ticks, __ATOMIC_RELAXED));
    const unsigned cpUs = ticksToUs(__atomic_load_n(&native_legacy_copy_last, __ATOMIC_RELAXED));
    const unsigned maxUs = ticksToUs(__atomic_load_n(&native_legacy_copy_max, __ATOMIC_RELAXED));
    const unsigned kb = __atomic_load_n(&nt01_copy_kb_last, __ATOMIC_RELAXED);
    const unsigned fmt = __atomic_load_n(&nt01_copy_fmt_last, __ATOMIC_RELAXED);
    const unsigned xfer = __atomic_load_n(&native_legacy_transfer_calls, __ATOMIC_RELAXED);
    const unsigned long long copyN = static_cast<unsigned long long>(__atomic_load_n(&native_legacy_copy_n, __ATOMIC_RELAXED));
    const int32_t cpuDc = nt01_thermal_cpu_max_deci_c();
    const int32_t gpuDc = nt01_thermal_gpu_deci_c();
    const int cpuC = (cpuDc == NT01_TEMP_NONE_DC) ? -1 : static_cast<int>(cpuDc / 10);
    const int gpuC = (gpuDc == NT01_TEMP_NONE_DC) ? -1 : static_cast<int>(gpuDc / 10);
    snprintf(buf, sizeof(buf),
             "MA=%02X FL=%uus CP=%uus MAX=%uus KB=%u FMT=%u XFER=%u COPYN=%llu "
             "GPU=%uMHz(L%u,D%u) CPU=%u/%u/%u/%u T=%d/%d "
             "USB=%u/%08X/%08X/%08X/%08X PWR=%d SLP=%u "
             "AD=%d BT=%d%%/%dmA/U%d WF=%u/%08X/E%X",
             ma, flUs, cpUs, maxUs, kb, fmt, xfer, copyN,
             static_cast<unsigned>(__atomic_load_n(&nt01_gpu_cur_mhz, __ATOMIC_RELAXED)),
             static_cast<unsigned>(__atomic_load_n(&nt01_gpu_cur_level, __ATOMIC_RELAXED)),
             static_cast<unsigned>(__atomic_load_n(&nt01_gpu_dcvs_changes, __ATOMIC_RELAXED)),
             static_cast<unsigned>(__atomic_load_n(&nt01_cpufreq_voted_mhz[0], __ATOMIC_RELAXED)),
             static_cast<unsigned>(__atomic_load_n(&nt01_cpufreq_voted_mhz[1], __ATOMIC_RELAXED)),
             static_cast<unsigned>(__atomic_load_n(&nt01_cpufreq_voted_mhz[2], __ATOMIC_RELAXED)),
             static_cast<unsigned>(__atomic_load_n(&nt01_cpufreq_voted_mhz[3], __ATOMIC_RELAXED)),
             cpuC, gpuC,
             static_cast<unsigned>(__atomic_load_n(&nt01_usb_stats[0], __ATOMIC_RELAXED)),
             static_cast<unsigned>(__atomic_load_n(&nt01_usb_stats[1], __ATOMIC_RELAXED)),
             static_cast<unsigned>(__atomic_load_n(&nt01_usb_stats[2], __ATOMIC_RELAXED)),
             static_cast<unsigned>(__atomic_load_n(&nt01_usb_stats[3], __ATOMIC_RELAXED)),
             static_cast<unsigned>(__atomic_load_n(&nt01_usb_stats[4], __ATOMIC_RELAXED)),
             static_cast<int>(__atomic_load_n(&native_buttons_stats[6], __ATOMIC_RELAXED)),
             static_cast<unsigned>(__atomic_load_n(&nt01_display_sleep_state, __ATOMIC_RELAXED)),
             static_cast<int>(__atomic_load_n(&nt01_adsp_stats[0], __ATOMIC_RELAXED)),
             static_cast<int>(__atomic_load_n(&nt01_battery_stats[0], __ATOMIC_RELAXED)),
             static_cast<int>(__atomic_load_n(&nt01_battery_stats[2], __ATOMIC_RELAXED)),
             static_cast<int>(__atomic_load_n(&nt01_battery_stats[4], __ATOMIC_RELAXED)),
             static_cast<unsigned>(__atomic_load_n(&nt01_wifi_stats[0], __ATOMIC_RELAXED)),
             static_cast<unsigned>(__atomic_load_n(&nt01_wifi_stats[4], __ATOMIC_RELAXED)),
             static_cast<unsigned>(__atomic_load_n(&nt01_wifi_stats[14], __ATOMIC_RELAXED)));
    {
        const uint32_t sq = __atomic_load_n(&gNt01SwapSnap.seq, __ATOMIC_ACQUIRE);
        const size_t used = strlen(buf);
        if (used + 200u < sizeof(buf)) {
            snprintf(buf + used, sizeof(buf) - used,
                     " SW=%u/%u/%u D=%ux%u S=%u,%u,%u,%u G=%u,%u,%u,%u R=%u sq=%u",
                     static_cast<unsigned>(gNt01SwapSnap.acc), static_cast<unsigned>(gNt01SwapSnap.rej),
                     static_cast<unsigned>(gNt01SwapSnap.reason),
                     static_cast<unsigned>(gNt01SwapSnap.dimsW), static_cast<unsigned>(gNt01SwapSnap.dimsH),
                     static_cast<unsigned>(gNt01SwapSnap.sx), static_cast<unsigned>(gNt01SwapSnap.sy),
                     static_cast<unsigned>(gNt01SwapSnap.sw), static_cast<unsigned>(gNt01SwapSnap.sh),
                     static_cast<unsigned>(gNt01SwapSnap.dx), static_cast<unsigned>(gNt01SwapSnap.dy),
                     static_cast<unsigned>(gNt01SwapSnap.dw), static_cast<unsigned>(gNt01SwapSnap.dh),
                     static_cast<unsigned>(gNt01SwapSnap.rot), sq);
        }
    }
    return SYSCTL_OUT(req, buf, strlen(buf) + 1u);
}

void registerPerfDiagSysctl(void) {
    if (gPerfDiagSysctlRegistered) return;
    gPerfDiagSysctlRegistered = 1;
    gPerfDiagOid.oid_parent = &sysctl__kern_children;
    gPerfDiagOid.oid_number = OID_AUTO;
    gPerfDiagOid.oid_kind = int(CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_OID2);
    gPerfDiagOid.oid_name = "nt01_perf_diag";
    gPerfDiagOid.oid_handler = perfDiagSysctl;
    gPerfDiagOid.oid_fmt = "A";
    gPerfDiagOid.oid_descr = "NT01 display/CPU/GPU/USB performance telemetry";
    gPerfDiagOid.oid_version = SYSCTL_OID_VERSION;
    sysctl_register_oid(&gPerfDiagOid);
}
IOService *pendingLegacyDisplay;
IOService *activeGOPPresenter;
IOService *activeGOPNub;
IOService *gpuHandoffPresenter;
IOService *activeLegacyDisplay;
IORegistryEntry *unitScaleChosen;
bool unitScaleAdded;
bool unitRotationAdded;
volatile uint32_t gBootWakeStarted = 0u;
volatile uint32_t gUserSleepRequested = 0u;

bool bootWakeTryOnce(const char *tag, bool onlyIfStalled) {
    if (!gDisplaySleepLock) return false;
    IOLockLock(gDisplaySleepLock);
    if (__atomic_load_n(&gUserSleepRequested, __ATOMIC_ACQUIRE) != 0u) {
        IOLockUnlock(gDisplaySleepLock);
        return false;
    }
    const bool asleep = nt01_display_is_asleep();
    const bool stalled = (__atomic_load_n(&native_legacy_transfer_calls, __ATOMIC_ACQUIRE) == 0u) || asleep;
    if (onlyIfStalled && !stalled) {
        IOLockUnlock(gDisplaySleepLock);
        return true;
    }
    IOService *display = activeLegacyDisplay;
    if (asleep && display) {
        const IOReturn rc = nt01_legacy_display_set_sleep(display, false);
        if (rc == kIOReturnSuccess) {
            __atomic_store_n(&nt01_display_sleep_state, 0u, __ATOMIC_RELEASE);
            nt01_display_sleep_reqs = nt01_display_sleep_reqs + 1u;
        }
    }
    IOLockUnlock(gDisplaySleepLock);
    if (IOPMrootDomain *root = IOService::getPMRootDomain()) {
        root->requestUserActive(display ? display : IOService::getPlatform(), tag);
    }
    nt01_hid_pulse_wake();
    return true;
}

void bootWakeWorker(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "nt01-boot-wake");
    IOSleep(1500);
    if (!bootWakeTryOnce("nt01-boot-wake-1", false)) {
        thread_terminate(current_thread());
        return;
    }
    IOSleep(3500);
    if (!bootWakeTryOnce("nt01-boot-wake-2", true)) {
        thread_terminate(current_thread());
        return;
    }
    IOSleep(5000);
    (void)bootWakeTryOnce("nt01-boot-wake-3", true);
    thread_terminate(current_thread());
}

uint64_t probeNowUs() {
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000ULL;
}

void finishUnitScalePolicy(bool keep) {
    if (unitScaleChosen && !keep) {
        if (unitScaleAdded) unitScaleChosen->removeProperty("display-scale");
        if (unitRotationAdded) unitScaleChosen->removeProperty("display-rotation");
    }
    OSSafeReleaseNULL(unitScaleChosen);
    unitScaleAdded = false;
    unitRotationAdded = false;
}

bool publishOrMatchWord(IORegistryEntry *entry, const char *key, uint32_t value, bool &added) {
    OSObject *previous = entry->getProperty(key);
    if (previous) {
        OSData *data = OSDynamicCast(OSData, previous);
        uint32_t word = 0;
        if (!data || data->getLength() != sizeof(word)) return false;
        memcpy(&word, data->getBytesNoCopy(), sizeof(word));
        return word == value;
    }
    OSData *data = OSData::withBytes(&value, sizeof(value));
    const bool result = data && entry->setProperty(key, data);
    OSSafeReleaseNULL(data);
    added = result;
    return result;
}
}  // namespace

extern "C" {
volatile uint32_t native_legacy_stage;
volatile int native_legacy_meta_status = -1;
volatile uint32_t native_legacy_init_result;
volatile uint32_t native_legacy_start_result;
volatile uint32_t native_legacy_probe_match;
volatile uint32_t native_legacy_parent_match;
volatile uint32_t native_legacy_object_size;
volatile uint32_t native_legacy_released;
volatile uint64_t native_legacy_object;
volatile uint64_t native_legacy_nub;
volatile uint64_t native_legacy_workloop;
volatile uint32_t native_legacy_guard_slot;
volatile uint64_t native_legacy_guard_object;
volatile uint64_t native_legacy_guard_caller;
volatile int native_legacy_surface_status = -1;
volatile uint32_t native_legacy_surface_found;
volatile uint64_t native_legacy_video_base;
volatile uint64_t native_legacy_video_bytes;
volatile uint64_t native_legacy_gop_map;
volatile uint64_t native_legacy_gop_virtual;
volatile uint64_t native_legacy_gop_physical;
volatile uint64_t native_legacy_gop_bytes;
volatile uint32_t native_legacy_gop_width;
volatile uint32_t native_legacy_gop_height;
volatile uint32_t native_legacy_registration_calls;
volatile uint32_t native_legacy_properties_length;
volatile uint32_t native_legacy_dt_attached;
volatile int native_legacy_unit_scale_status = -1;
volatile uint32_t native_legacy_unit_scale_calls;
volatile uint32_t native_legacy_chosen_scale;
volatile uint32_t native_legacy_chosen_rotation;
volatile uint32_t native_legacy_pm_stage;
volatile uint32_t native_legacy_pm_calls;
volatile uint32_t native_legacy_pm_callbacks;
volatile uint32_t native_legacy_pm_ordinal;
volatile int native_legacy_pm_status = -1;
volatile uint32_t native_legacy_swap_validation_calls;
volatile uint32_t native_legacy_swap_validation_result;
volatile uint32_t native_legacy_swap_validation_reason;
volatile uint64_t native_legacy_swap_request;
volatile uint64_t native_legacy_swap_surface;
volatile uint32_t native_legacy_swap_accepted_count;
volatile uint32_t native_legacy_swap_rejected_count;
volatile uint32_t native_legacy_transfer_calls;
volatile int native_legacy_transfer_status = -1;
volatile uint64_t native_legacy_transfer_bytes;
volatile uint64_t native_legacy_transfer_request;
volatile uint32_t native_legacy_retirement_calls;
volatile uint32_t native_legacy_retired_generation;
volatile uint32_t native_legacy_presented_generation;
volatile uint32_t native_legacy_retired_frames;
volatile uint64_t native_legacy_retired_current;
volatile uint64_t native_legacy_retired_pending;
volatile uint32_t native_legacy_gpu_fallbacks;
volatile uint32_t native_legacy_gpu_last_status;
volatile uint32_t native_legacy_prepare_calls;
volatile uint32_t native_legacy_prepare_reason;
volatile uint32_t native_legacy_prepare_attempts;
volatile uint32_t native_legacy_client_calls;
volatile uint32_t native_legacy_client_type;
volatile int native_legacy_client_pid;
volatile int native_legacy_client_status = -1;
volatile uint64_t native_legacy_client_task;
volatile uint64_t native_legacy_client_object;
char native_legacy_client_class[64];
char native_legacy_properties[4096];
volatile uint64_t native_legacy_copy_n;
volatile uint64_t native_legacy_copy_last;
volatile uint64_t native_legacy_copy_max;
volatile uint64_t native_legacy_copy_sum;
volatile uint64_t native_legacy_copy_bytes_last;
volatile uint64_t native_legacy_copy_bytes_sum;
volatile uint32_t native_legacy_frame_count;
volatile uint64_t native_legacy_vsync_count;
uint64_t *native_legacy_vsync_ring;

// Strong stubs for optional boot-progress hooks (no weak-import chained fixups).
char boot_progress_ext[8][48];
int boot_progress_prepare_scanout(void) { return 1; }
void boot_progress_cancel_scanout(void) {}
void boot_progress_stage(const char *) {}
int boot_progress_pulse_anchor(uintptr_t, uint64_t, unsigned, unsigned, unsigned) { return 0; }

bool native_legacy_prepare_scanout(void) {
    native_legacy_prepare_calls = native_legacy_prepare_calls + 1u;
    native_legacy_prepare_reason = 0u;
    native_legacy_prepare_attempts = 1u;
    return true;
}

__attribute__((noinline)) void native_legacy_display_checkpoint(void) {
    __asm__ volatile("" ::: "memory");
    if (native_legacy_stage == 10u) return;
    IOLog("NT01 Display: stage=%u meta=%d init=%u surf=%d/%u probe=%u start=%u dt=%u scale=%d\n",
          native_legacy_stage, native_legacy_meta_status, native_legacy_init_result,
          native_legacy_surface_status, native_legacy_surface_found, native_legacy_probe_match,
          native_legacy_start_result, native_legacy_dt_attached, native_legacy_unit_scale_status);
}

__attribute__((noinline)) void native_legacy_gop_mapping_checkpoint(void) {
    __asm__ volatile("" ::: "memory");
}

__attribute__((noinline)) void native_legacy_client_checkpoint(void) {
    __asm__ volatile("" ::: "memory");
}

void native_legacy_pm_observed(unsigned stage, IOReturn status, unsigned long ordinal) {
    native_legacy_pm_stage = stage;
    native_legacy_pm_status = status;
    native_legacy_pm_ordinal = static_cast<uint32_t>(ordinal);
    native_legacy_pm_calls = native_legacy_pm_calls + 1u;
    if (stage == 3u) native_legacy_pm_callbacks = native_legacy_pm_callbacks + 1u;
}

void native_legacy_surface_rejected(uint64_t, uint64_t, uint32_t, uint32_t, uint64_t, uint64_t, uint64_t) {}

void native_legacy_frame_observed(unsigned, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t) {
    native_legacy_frame_count = native_legacy_frame_count + 1u;
}

void native_legacy_frame_colors_observed(const uint32_t *, const uint64_t *, uint64_t) {}
void native_legacy_swap_stage(unsigned) { (void)probeNowUs(); }
unsigned native_legacy_swap_timeline(char *out, unsigned cap) {
    if (out && cap) out[0] = 0;
    return 0;
}

void native_legacy_vsync_observed(unsigned event, unsigned) {
    if (uint64_t *ring = native_legacy_vsync_ring) {
        const uint32_t n = static_cast<uint32_t>(__atomic_fetch_add(&native_legacy_vsync_count, 1ULL, __ATOMIC_RELAXED));
        ring[n & 65535u] = (mach_absolute_time() << 3u) | (event & 7u);
    }
}

unsigned native_legacy_prepare_report(char *out, unsigned cap) {
    if (!out || !cap) return 0;
    return static_cast<unsigned>(snprintf(out, cap, "nt01 prepare calls=%u", native_legacy_prepare_calls));
}

extern "C" const unsigned native_legacy_request_layout[6];
void native_legacy_swap_validation_observed(bool accepted, unsigned reason, const void *request, const void *surface) {
    if (accepted) native_legacy_swap_accepted_count = native_legacy_swap_accepted_count + 1u;
    else native_legacy_swap_rejected_count = native_legacy_swap_rejected_count + 1u;
    native_legacy_swap_validation_calls = native_legacy_swap_validation_calls + 1u;
    native_legacy_swap_validation_result = accepted ? 1u : 0u;
    native_legacy_swap_validation_reason = reason;
    native_legacy_swap_request = reinterpret_cast<uintptr_t>(request);
    native_legacy_swap_surface = reinterpret_cast<uintptr_t>(surface);
    if (request) {
        const unsigned char *b = static_cast<const unsigned char *>(request);
        uint32_t d[2] = {0u, 0u}, sr[4] = {0u, 0u, 0u, 0u}, dr[4] = {0u, 0u, 0u, 0u}, rot = 0u;
        memcpy(d, b + native_legacy_request_layout[4], sizeof(d));
        memcpy(sr, b + native_legacy_request_layout[0], sizeof(sr));
        memcpy(dr, b + native_legacy_request_layout[1], sizeof(dr));
        memcpy(&rot, b + 0x268u, sizeof(rot));
        gNt01SwapSnap.dimsW = d[0]; gNt01SwapSnap.dimsH = d[1];
        gNt01SwapSnap.sx = sr[0]; gNt01SwapSnap.sy = sr[1]; gNt01SwapSnap.sw = sr[2]; gNt01SwapSnap.sh = sr[3];
        gNt01SwapSnap.dx = dr[0]; gNt01SwapSnap.dy = dr[1]; gNt01SwapSnap.dw = dr[2]; gNt01SwapSnap.dh = dr[3];
        gNt01SwapSnap.rot = rot;
        gNt01SwapSnap.acc = native_legacy_swap_accepted_count;
        gNt01SwapSnap.rej = native_legacy_swap_rejected_count;
        gNt01SwapSnap.reason = reason;
        __atomic_add_fetch(&gNt01SwapSnap.seq, 1u, __ATOMIC_RELEASE);
    }
}

void native_legacy_copy_timing_observed(uint64_t ticks, uint64_t bytes) {
    native_legacy_copy_bytes_last = bytes;
    native_legacy_copy_bytes_sum = native_legacy_copy_bytes_sum + bytes;
    native_legacy_copy_n = native_legacy_copy_n + 1ULL;
    native_legacy_copy_last = ticks;
    native_legacy_copy_sum = native_legacy_copy_sum + ticks;
    if (ticks > native_legacy_copy_max) native_legacy_copy_max = ticks;
}

void native_legacy_transfer_observed(IOReturn status, const void *request, uint64_t bytes) {
    native_legacy_transfer_calls = native_legacy_transfer_calls + 1u;
    native_legacy_transfer_status = status;
    native_legacy_transfer_request = reinterpret_cast<uintptr_t>(request);
    native_legacy_transfer_bytes = bytes;
}

bool native_legacy_gpu_offer(void *display, IOMemoryDescriptor *memory, uint64_t stride,
                             uint32_t width, uint32_t height, uint32_t format) {
    return gpuHandoffPresenter && native_gop_gpu_offer(gpuHandoffPresenter, display, memory, stride, width, height, format);
}

void native_legacy_gpu_fallback_observed(int status) {
    native_legacy_gpu_last_status = static_cast<uint32_t>(status);
    native_legacy_gpu_fallbacks = native_legacy_gpu_fallbacks + 1u;
}

void native_legacy_retirement_observed(IOService *) {
    native_legacy_retirement_calls = native_legacy_retirement_calls + 1u;
}

unsigned native_legacy_properties_now(char *out, unsigned cap) {
    if (!out || !cap) return 0;
    out[0] = 0;
    IOService *display = reinterpret_cast<IOService *>(static_cast<uintptr_t>(native_legacy_object));
    if (!display) return 0;
    OSSerialize *xml = OSSerialize::withCapacity(8192);
    unsigned size = 0;
    if (xml && display->serializeProperties(xml)) {
        size = xml->getLength();
        if (size >= cap) size = cap - 1u;
        memcpy(out, xml->text(), size);
        out[size] = 0;
    }
    OSSafeReleaseNULL(xml);
    return size;
}

void native_legacy_registration_observed(IOService *display) {
    native_legacy_registration_calls = native_legacy_registration_calls + 1u;
    OSSerialize *xml = OSSerialize::withCapacity(2048);
    if (xml && display->serializeProperties(xml)) {
        unsigned size = xml->getLength();
        if (size >= sizeof(native_legacy_properties)) size = sizeof(native_legacy_properties) - 1u;
        memcpy(native_legacy_properties, xml->text(), size);
        native_legacy_properties[size] = 0;
        native_legacy_properties_length = size;
    }
    OSSafeReleaseNULL(xml);
}

void native_legacy_client_enter(task_t task, uint32_t type) {
    native_legacy_client_calls = native_legacy_client_calls + 1u;
    native_legacy_client_task = reinterpret_cast<uintptr_t>(task);
    native_legacy_client_type = type;
    native_legacy_client_pid = 0;
}

void native_legacy_client_observed(IOReturn status, IOUserClient *client) {
    native_legacy_client_status = status;
    native_legacy_client_object = reinterpret_cast<uintptr_t>(client);
    if (client) strlcpy(native_legacy_client_class, client->getMetaClass()->getClassName(), sizeof(native_legacy_client_class));
    native_legacy_client_checkpoint();
    if (status == kIOReturnSuccess && client != nullptr &&
        __atomic_exchange_n(&gBootWakeStarted, 1u, __ATOMIC_ACQ_REL) == 0u) {
        thread_t thread = nullptr;
        if (kernel_thread_start(bootWakeWorker, nullptr, &thread) == KERN_SUCCESS) {
            thread_deallocate(thread);
        }
    }
}

bool native_legacy_gop_mapping_observed(IOService *object, IOMemoryMap *mapping, uint32_t width, uint32_t height) {
    if (reinterpret_cast<uintptr_t>(object) != native_legacy_object) {
        panic("NT01 NativeLegacyDisplay: wrong mapping owner");
    }
    native_legacy_gop_map = reinterpret_cast<uintptr_t>(mapping);
    native_legacy_gop_virtual = mapping->getVirtualAddress();
    native_legacy_gop_physical = mapping->getPhysicalAddress();
    native_legacy_gop_bytes = mapping->getLength();
    native_legacy_gop_width = width;
    native_legacy_gop_height = height;
    native_legacy_gop_mapping_checkpoint();
    unsigned enabled = 0;
    PE_parse_boot_argn("offline-legacy-unit-scale", &enabled, sizeof(enabled));
    if (!enabled) return true;
    native_legacy_unit_scale_calls = native_legacy_unit_scale_calls + 1u;
    native_legacy_unit_scale_status = 1;
    unsigned phase = 0;
    PE_parse_boot_argn("offline-legacy-phase", &phase, sizeof(phase));
    PE_Video video = {};
    unsigned rot = 0u;
    PE_parse_boot_argn("fb-rotate", &rot, sizeof(rot));
    const bool rotSwapped = (rot == 1u || rot == 3u);
    if (enabled < 1u || enabled > 3u || phase != 4u || unitScaleChosen || PE_current_console(&video) ||
        (rotSwapped ? video.v_height : video.v_width) != width ||
        (rotSwapped ? video.v_width : video.v_height) != height || video.v_rotate ||
        mapping->getPhysicalAddress() != video.v_baseAddr) {
        return false;
    }
    unitScaleChosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
    if (!unitScaleChosen || !publishOrMatchWord(unitScaleChosen, "display-scale", enabled, unitScaleAdded) ||
        !publishOrMatchWord(unitScaleChosen, "display-rotation", video.v_rotate, unitRotationAdded)) {
        finishUnitScalePolicy(false);
        return false;
    }
    native_legacy_chosen_scale = enabled;
    native_legacy_chosen_rotation = video.v_rotate;
    native_legacy_unit_scale_status = 0;
    return true;
}

__attribute__((noreturn, noinline)) void native_legacy_backend_guard(unsigned slot, void *object, void *caller) {
    native_legacy_guard_slot = slot;
    native_legacy_guard_object = reinterpret_cast<uintptr_t>(object);
    native_legacy_guard_caller = reinterpret_cast<uintptr_t>(caller);
    panic("NT01 NativeLegacyDisplay: leaf=%u caller=%llx stage=%u",
          slot, static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(caller)), native_legacy_stage);
}

void native_legacy_display_probe(void) {
    if (native_legacy_stage) return;
    native_legacy_stage = 1u;
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) { native_legacy_display_checkpoint(); return; }
    native_legacy_display_static_init();
    native_gop_presenter_static_init();
    native_legacy_meta_status = OSMetaClass::postModLoad(handle);
    if (native_legacy_meta_status) { native_legacy_display_checkpoint(); return; }
    PE_Video video = {};
    native_legacy_stage = 2u;
    if (PE_current_console(&video) || !video.v_baseAddr || !video.v_width || !video.v_height ||
        video.v_depth != 32u || video.v_rotate || video.v_width > 16384u || video.v_height > 16384u ||
        video.v_rowBytes < video.v_width * 4u || video.v_rowBytes > UINT64_MAX / video.v_height) {
        native_legacy_display_checkpoint();
        return;
    }
    IOService *display = native_legacy_display_allocate();
    native_legacy_object = reinterpret_cast<uintptr_t>(display);
    if (!display) { native_legacy_display_checkpoint(); return; }
    native_legacy_object_size = display->getMetaClass()->getClassSize();
    native_legacy_parent_match = (display->metaCast("IOMobileFramebufferLegacy") &&
                                  display->metaCast("IOMobileFramebuffer") &&
                                  display->metaCast("IOService")) ? 1u : 0u;
    native_legacy_stage = 3u;
    native_legacy_init_result = display->init() ? 1u : 0u;
    unsigned phase = 1u;
    PE_parse_boot_argn("offline-legacy-phase", &phase, sizeof(phase));
    if (native_legacy_init_result && (phase == 2u || phase == 3u || phase == 4u)) {
        pendingLegacyDisplay = display;
        return;
    }
    native_legacy_stage = 7u;
    display->release();
    native_legacy_released = 1u;
    native_legacy_stage = 8u;
    native_legacy_display_checkpoint();
}

void native_legacy_display_late_probe(void) {
    if (!gDisplaySleepLock) gDisplaySleepLock = IOLockAlloc();
    if (!gGccVoteLock) gGccVoteLock = IOLockAlloc();
    registerPerfDiagSysctl();
    // Anchor built-in boot args object so the archive linker overrides XNU's weak empty default.
    (void)nt01_builtin_boot_args_anchor();
    // Install clean PSCI shutdown/restart + SDAM fastboot sysctl and keep Gunyah watchdog alive.
    nt01_boot_reset_install_platform();
    nt01_boot_watchdog_start();
    // First: satisfy AppleImage4's IOAESAccelerator wait before other matching proceeds.
    nt01_software_aes_probe();
    nt01_keystore_probe();
    nt01_ethernet_probe();
    nt01_thermal_probe();
    nt01_cpufreq_probe();
    nt01_gpu_power_probe();
    nt01_touch_probe();
    nt01_wifi_probe();
    // nt01_bluetooth_probe() now runs in wifiWorker once the WCN RPMh rails are voted (Nt01WifiProbe.cpp).
    nt01_usb_probe();
    nt01_adsp_prepare();
    nt01_battery_probe();
    nt01_adsp_probe();
    nt01_audio_probe();
    nt01_buttons_probe();
    nt01_backlight_probe();

    IOService *display = pendingLegacyDisplay;
    if (!display) { native_legacy_display_checkpoint(); return; }
    pendingLegacyDisplay = nullptr;

    native_legacy_surface_status = OSKextLoadKextWithIdentifier("com.apple.iokit.IOSurface");
    OSDictionary *matching = OSDictionary::withCapacity(1);
    {
        const OSObject *names[2] = {OSString::withCString("IOCoreSurfaceRoot"), OSString::withCString("IOSurfaceRoot")};
        OSArray *list = (names[0] && names[1]) ? OSArray::withObjects(names, 2) : nullptr;
        if (!matching || !list || !matching->setObject(gIONameMatchKey, list)) OSSafeReleaseNULL(matching);
        OSSafeReleaseNULL(list);
        for (const OSObject *name : names) if (name) name->release();
    }
    IOService *surface = matching ? IOService::waitForMatchingService(matching, 5000000000ULL) : nullptr;
    native_legacy_surface_found = surface != nullptr ? 1u : 0u;
    OSSafeReleaseNULL(surface);
    OSSafeReleaseNULL(matching);

    PE_Video video = {};
    if (!native_legacy_surface_status && native_legacy_surface_found && !PE_current_console(&video) &&
        video.v_baseAddr && video.v_width && video.v_height && video.v_depth == 32u && !video.v_rotate &&
        video.v_width <= 16384u && video.v_height <= 16384u &&
        video.v_rowBytes >= video.v_width * 4u && video.v_rowBytes <= UINT64_MAX / video.v_height) {
        native_legacy_video_base = video.v_baseAddr;
        native_legacy_video_bytes = video.v_rowBytes * video.v_height;
        native_legacy_stage = 4u;
        IOService *nub = new IOService;
        native_legacy_nub = reinterpret_cast<uintptr_t>(nub);
        bool nubAttached = false, nubStarted = false, attached = false, started = false, dtAttached = false;
        IORegistryEntry *displayTreeParent = nullptr;
        IOService *parent = IOService::getResourceService();
        IODeviceMemory *memory = IODeviceMemory::withRange(video.v_baseAddr, video.v_rowBytes * video.v_height);
        OSArray *ranges = OSArray::withCapacity(1);
        if (nub && memory && ranges && parent && nub->init()) {
            ranges->setObject(memory);
            nub->setDeviceMemory(ranges);
            nub->setName("NativeGOPFramebuffer");
            const uint32_t dotsPerInch = NT01_PANEL_DPI;
            if (OSData *pitch = OSData::withBytes(&dotsPerInch, sizeof(dotsPerInch))) {
                nub->setProperty("dot-pitch", pitch);
                pitch->release();
            }
            nubAttached = nub->attach(parent);
            if (nubAttached) nubStarted = nub->start(parent);
            if (nubStarted) {
                unsigned phase = 0;
                PE_parse_boot_argn("offline-legacy-phase", &phase, sizeof(phase));
                if (phase == 4u) {
                    displayTreeParent = IORegistryEntry::fromPath("/arm-io", gIODTPlane);
                    const char type[] = "display-subsystem";
                    OSData *data = OSData::withBytes(type, sizeof(type));
                    if (displayTreeParent && data && nub->setProperty("device_type", data)) {
                        nub->setName("gop-display", gIODTPlane);
                        dtAttached = nub->attachToParent(displayTreeParent, gIODTPlane);
                    }
                    OSSafeReleaseNULL(data);
                    native_legacy_dt_attached = dtAttached ? 1u : 0u;
                }
                if (phase == 3u) {
                    IOService *presenter = native_gop_presenter_create();
                    bool presenterAttached = false;
                    if (presenter && presenter->init() && (presenterAttached = presenter->attach(nub)) && presenter->start(nub)) {
                        activeGOPPresenter = presenter;
                        activeGOPNub = nub;
                        nub = nullptr;
                        nubAttached = false;
                        nubStarted = false;
                    } else {
                        if (presenterAttached) presenter->detach(nub);
                        OSSafeReleaseNULL(presenter);
                    }
                } else {
                    SInt32 score = 0;
                    native_legacy_probe_match = ((phase != 4u || dtAttached) && display->probe(nub, &score) == display) ? 1u : 0u;
                    if (native_legacy_probe_match) attached = display->attach(nub);
                    if (attached) {
                        native_legacy_stage = 5u;
                        started = display->start(nub);
                        native_legacy_start_result = started ? 1u : 0u;
                    }
                    if (started && phase == 4u) {
                        activeLegacyDisplay = display;
                        activeGOPNub = nub;
                        native_legacy_stage = 10u;
                        unsigned gpu = 0;
                        PE_parse_boot_argn("fb-gpu", &gpu, sizeof(gpu));
                        if (gpu == 1u) {
                            IOService *handoff = native_gop_presenter_create();
                            IOService *home = IOService::getResourceService();
                            bool handoffAttached = false;
                            if (handoff && home) native_gop_presenter_set_source(handoff, nub);
                            if (handoff && home && handoff->init() && (handoffAttached = handoff->attach(home)) && handoff->start(home)) {
                                gpuHandoffPresenter = handoff;
                            } else {
                                if (handoffAttached) handoff->detach(home);
                                OSSafeReleaseNULL(handoff);
                            }
                        }
                        finishUnitScalePolicy(true);
                        OSSafeReleaseNULL(displayTreeParent);
                        native_legacy_display_checkpoint();
                        return;
                    }
                }
            }
        }
        native_legacy_stage = 6u;
        finishUnitScalePolicy(false);
        if (started) display->stop(nub);
        if (attached) display->detach(nub);
        if (dtAttached) nub->detachFromParent(displayTreeParent, gIODTPlane);
        if (nubStarted) nub->stop(parent);
        if (nubAttached) nub->detach(parent);
        OSSafeReleaseNULL(ranges);
        OSSafeReleaseNULL(memory);
        OSSafeReleaseNULL(nub);
        OSSafeReleaseNULL(displayTreeParent);
    }
    native_legacy_stage = 7u;
    display->release();
    native_legacy_released = 1u;
    native_legacy_stage = 8u;
    native_legacy_display_checkpoint();
}

void nt01_gcc_vote_lock(void) {
    if (gGccVoteLock) IOLockLock(gGccVoteLock);
}

void nt01_gcc_vote_unlock(void) {
    if (gGccVoteLock) IOLockUnlock(gGccVoteLock);
}

bool nt01_display_is_asleep(void) {
    return (__atomic_load_n(&native_legacy_panel_off, __ATOMIC_ACQUIRE) != 0u) ||
           nt01_backlight_is_blanked() ||
           (__atomic_load_n(&nt01_display_sleep_state, __ATOMIC_ACQUIRE) != 0u);
}

void nt01_display_sleep_request(bool sleep) {
    if (!gDisplaySleepLock) return;
    IOLockLock(gDisplaySleepLock);
    if (sleep) {
        __atomic_store_n(&gUserSleepRequested, 1u, __ATOMIC_RELEASE);
    }
    IOService *display = activeLegacyDisplay;
    if (display) {
        const IOReturn rc = nt01_legacy_display_set_sleep(display, sleep);
        if (rc == kIOReturnSuccess) {
            __atomic_store_n(&nt01_display_sleep_state, sleep ? 1u : 0u, __ATOMIC_RELEASE);
            nt01_display_sleep_reqs = nt01_display_sleep_reqs + 1u;
        }
    }
    IOLockUnlock(gDisplaySleepLock);
    if (!sleep) {
        if (IOPMrootDomain *root = IOService::getPMRootDomain()) {
            root->requestUserActive(display ? display : IOService::getPlatform(), "nt01-power-wake");
        }
        nt01_hid_pulse_wake();
    }
}

void nt01_diag_overlay_refresh_static(void) {
    if (!__atomic_load_n(&nt01_diag_overlay_enabled, __ATOMIC_ACQUIRE) ||
        !native_legacy_gop_virtual || !native_legacy_gop_bytes ||
        nt01_display_is_asleep()) {
        return;
    }
    static uint32_t lastSwapGen = 0u;
    const uint32_t curGen = __atomic_load_n(&nt01_diag_overlay_swap_gen, __ATOMIC_ACQUIRE);
    if (curGen != lastSwapGen) {
        lastSwapGen = curGen;
        return;
    }
    PE_Video video = {};
    if (PE_current_console(&video) || !video.v_width || !video.v_height || !video.v_rowBytes) return;
    unsigned rot = 0u;
    PE_parse_boot_argn("fb-rotate", &rot, sizeof(rot));
    if (rot != 1u && rot != 3u) rot = 0u;
    nt01_diag_overlay_render(reinterpret_cast<volatile void *>(native_legacy_gop_virtual),
                             native_legacy_gop_bytes, video.v_rowBytes,
                             static_cast<uint32_t>(video.v_width),
                             static_cast<uint32_t>(video.v_height), rot);
    __asm__ volatile("dsb sy" ::: "memory");
}

void sheng_wait_display_ready(uint32_t timeout_ms) {
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("offline-legacy-register", &enabled, sizeof(enabled)) || enabled != 1u) return;
    if (!timeout_ms) timeout_ms = 3000u;
    for (uint32_t elapsed = 0; elapsed < timeout_ms; elapsed += 10u) {
        if (__atomic_load_n(&native_legacy_stage, __ATOMIC_ACQUIRE) >= 8u) return;
        IOSleep(10);
    }
}
}
