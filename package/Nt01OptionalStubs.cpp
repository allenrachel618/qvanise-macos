// SPDX-License-Identifier: BSD-2-Clause-Patent
// Strong default stubs for optional Stage-3 XNU/ArmCpu/NativeLegacyDisplay hooks.
// On arm64e with -fixup_chains, bare __attribute__((weak)) definitions emit N_WEAK_DEF
// chained fixup imports that XnuPrelink rejects (imports_count must be 0). Remove the
// matching stub here when linking each real Stage-3 driver (Adreno/DPU/UFS/DiagExport).
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <mach/boolean.h>
#include <mach/vm_types.h>
#include <stdint.h>
#include <string.h>
#include <sys/types.h>

extern "C" {

void nt01_gpu_dump_diag(const char *tag);

// XNU core optional hooks (kern_exit.o, mac_vfs.o, vfs_syscalls.o)
// Note: native_owner_root_accepted and native_owner_root_mount_device are now
// defined by XNU bsd/kern/bsd_init.c under CONFIG_XNU_OWNER_ROOT_AUDIT=y, and
// native_gpu_addon_stage is defined by XNU bsd/kern/kern_exec.c (zzy-native-gpu-addon-mount.patch).
void native_exit_trace(int pid, const char *name, int status) {
    if (!name) return;
    if (strcmp(name, "WindowServer") == 0 || strcmp(name, "loginwindow") == 0) {
        IOLog("NT01 EXIT: pid=%d %s status=0x%x\n", pid, name, static_cast<unsigned>(status));
        nt01_gpu_dump_diag("exit");
    }
}

// ArmCpu idle/sleep/render telemetry hooks
volatile uint32_t native_external_display_active = 0u;
volatile uint32_t sheng_system_sleeping = 0u;
bool sheng_sched_has_active_gpu_render(void) {
    return false;
}

// Optional scheduler hook called by Adreno740 NativeAdrenoPublish.cpp.
void sheng_sched_note_gpu_client_thread(void) {}

// NativeLegacyDisplay optional DPU/UBWC/standby hooks
// (native_adreno_surface_fence, native_gpu_trace_enabled, and native_gpu_trace_record
// are strongly defined by Adreno740 NativeAdrenoPublish.cpp / NativeGpuTrace.inc.)
// Note: native_ufs_dpu_state and native_ufs_dpu_map are strongly defined by
// ShengUfs/NativeUfs.cpp inside libNt01SourceStorage.a.

bool native_dpu_ubwc_ready(void) {
    return false;
}

void native_dpu_set_scanout_slot(unsigned slot, uint64_t physical) {
    (void)slot;
    (void)physical;
}

bool native_dpu_query_ubwc_surface(uint64_t anchor_pa,
                                                         uint32_t *out_total_bytes,
                                                         uint32_t *out_pixel_offset,
                                                         uint32_t *out_pixel_pitch,
                                                         uint32_t *out_flag_pitch) {
    (void)anchor_pa;
    if (out_total_bytes) *out_total_bytes = 0u;
    if (out_pixel_offset) *out_pixel_offset = 0u;
    if (out_pixel_pitch) *out_pixel_pitch = 0u;
    if (out_flag_pitch) *out_flag_pitch = 0u;
    return false;
}

bool native_dpu_retain_ubwc_companion(uint64_t anchor_pa,
                                                            IOMemoryDescriptor **out_comp,
                                                            uint32_t *out_total_bytes,
                                                            uint32_t *out_pixel_offset,
                                                            uint32_t *out_pixel_pitch,
                                                            uint32_t *out_flag_pitch) {
    (void)anchor_pa;
    if (out_comp) *out_comp = nullptr;
    if (out_total_bytes) *out_total_bytes = 0u;
    if (out_pixel_offset) *out_pixel_offset = 0u;
    if (out_pixel_pitch) *out_pixel_pitch = 0u;
    if (out_flag_pitch) *out_flag_pitch = 0u;
    return false;
}

bool native_dpu_ubwc_companion_matches(uint64_t anchor_pa,
                                                             const IOMemoryDescriptor *comp_desc,
                                                             bool cur_active) {
    (void)anchor_pa;
    (void)comp_desc;
    return !cur_active;
}

int sheng_dpu_vblank_register(void (*cb)(void *), void *ctx) {
    (void)cb;
    (void)ctx;
    return -1;
}

void sheng_dpu_vblank_arm(bool enable) {
    (void)enable;
}

uint64_t sheng_dpu_vblank_last_abs(void) {
    return 0ULL;
}

void sheng_gpu_note_display_wait(void) {}

// ArmCpu platform sleep hook (normally defined in osfmk/arm64/cpu.c board patch)
void (*arm64_platform_sleep_hook)(boolean_t boot_cpu) = nullptr;

// Strong stubs for Adreno740 weak_import / bare-weak hooks (keeps arm64e imports_count == 0;
// note native_adreno_scanout_busy is already strongly defined by NativeLegacyDisplay.cpp,
// and native_adreno_arm/disarm_display_watch / native_adreno_register_display_wake /
// native_adreno_both_rings_fences / native_adreno_fences / native_adreno_fences_detail /
// native_adreno_ring_done_lockfree / native_adreno_scanout_released live in Adreno740).
int boot_log_export_put(uint32_t generation, uint32_t total, uint32_t offset,
                        const void *data, uint32_t size) {
    (void)generation;
    (void)total;
    (void)offset;
    (void)data;
    (void)size;
    return -1;
}

volatile uint32_t native_gpu_dcvs[15];

unsigned int native_pmap_user_mappings(ppnum_t ppnum, void **first_pmap,
                                       uint64_t *first_va, char *first_name) {
    (void)ppnum;
    if (first_pmap) *first_pmap = nullptr;
    if (first_va) *first_va = 0ULL;
    if (first_name) first_name[0] = '\0';
    return 0u;
}

struct NativeAdrenoScanoutSurface;

unsigned native_adreno_scanout_keys(struct NativeAdrenoScanoutSurface *out, unsigned cap) {
    (void)out;
    (void)cap;
    return 0u;
}

const uint64_t *native_adreno_scanout_leaves(uint32_t iova) {
    (void)iova;
    return nullptr;
}

bool native_adreno_dpu_ubwc_ready(void) {
    return false;
}

bool native_adreno_is_dpu_scanout_surface(uint64_t first_pa) {
    (void)first_pa;
    return false;
}

bool native_adreno_note_ubwc_surface(uint64_t first_pa, uint32_t bytes,
                                     uint32_t m0, uint32_t m1, uint32_t m2) {
    (void)first_pa;
    (void)bytes;
    (void)m0;
    (void)m1;
    (void)m2;
    return false;
}

bool native_adreno_note_ubwc_companion(uint64_t anchor_pa, void *companion_desc,
                                       uint32_t bytes, uint32_t m0, uint32_t m1, uint32_t m2) {
    (void)anchor_pa;
    (void)companion_desc;
    (void)bytes;
    (void)m0;
    (void)m1;
    (void)m2;
    return false;
}

void native_adreno_clear_ubwc_surface(uint64_t first_pa) {
    (void)first_pa;
}

void native_adreno_clear_ubwc_by_companion(void *companion_desc) {
    (void)companion_desc;
}

}  // extern "C"
