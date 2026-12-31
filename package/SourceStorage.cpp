// SPDX-License-Identifier: BSD-2-Clause-Patent
// Start the NT01 source-built SM8650 UFS 4.0 + RAM disk storage runtime after
// Apple's original IOStorageFamily and APFS kexts load. Zero weak symbols are
// emitted so arm64e -fixup_chains leaves imports_count == 0 for XnuPrelink.
#include <IOKit/IOService.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/storage/IOBlockStorageDevice.h>
#include <libkern/OSKextLib.h>
#include <IOKit/IOLib.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>

extern kmod_info_t g_kernel_kmod_info;
extern "C" void source_storage_base_init(void) __asm__("__GLOBAL__sub_I_IOBlockStorageDevice.cpp");
extern "C" void source_storage_ufs_init(void) __asm__("__GLOBAL__sub_I_NativeUfs.cpp");
extern "C" void source_storage_ram_init(void) __asm__("__GLOBAL__sub_I_NativeRamBlock.cpp");
extern "C" IOService *native_ufs_source_create(void);
extern "C" bool native_source_root_policies_load(void);
extern "C" volatile uint32_t native_ufs_root_step;
extern "C" const char *volatile native_ufs_root_failure;
extern "C" void nt01_boot_reset_install_platform(void);

static const OSMetaClass *gStorageParent;
static IOService *gStorageDriver;
static bool gAttempted;

extern "C" const OSMetaClass *native_source_storage_parent(void)
{
    if (!gStorageParent) {
        panic("NT01 SourceStorage: metaclass initialized before IOStorageFamily");
    }
    return gStorageParent;
}

static void start_data_disk(IOService *provider)
{
    IORegistryEntry *map = IORegistryEntry::fromPath("/chosen/memory-map", gIODTPlane);
    const bool seed = map && (map->getProperty("PackedRAMDisk") || map->getProperty("RAMDisk"));
    OSSafeReleaseNULL(map);
    if (!seed) return;
    IOService *disk = OSDynamicCast(IOService, OSMetaClass::allocClassWithName("NativeRamBlock"));
    if (!disk) {
        panic("NT01 SourceStorage: cannot allocate NativeRamBlock");
    }
    const char *step = !disk->init() ? "init" : !disk->attach(provider) ? "attach" :
                       !disk->start(provider) ? "start" : nullptr;
    if (step) {
        panic("NT01 SourceStorage: Data disk %s failed", step);
    }
    IOLog("NT01 SourceStorage: Data disk started\n");
}

extern "C" void native_source_storage_start(void)
{
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("native-source-storage", &enabled, sizeof(enabled)) ||
        enabled != 1u || gAttempted) {
        return;
    }
    gAttempted = true;
    nt01_boot_reset_install_platform();

    OSReturn status = OSKextLoadKextWithIdentifier("com.apple.iokit.IOStorageFamily");
    if (status != kOSReturnSuccess) {
        panic("NT01 SourceStorage: IOStorageFamily load failed %x", status);
    }
    const OSSymbol *name = OSSymbol::withCString("IOBlockStorageDevice");
    gStorageParent = name ? OSMetaClass::getMetaClassWithName(name) : nullptr;
    if (name) name->release();
    if (!gStorageParent || gStorageParent->getClassSize() != sizeof(IOBlockStorageDevice)) {
        panic("NT01 SourceStorage: IOBlockStorageDevice layout %u differs from source %lu",
              gStorageParent ? gStorageParent->getClassSize() : 0u,
              sizeof(IOBlockStorageDevice));
    }

    if (!native_source_root_policies_load()) {
        panic("NT01 SourceStorage: root policy handoff or authentication failed");
    }
    status = OSKextLoadKextWithIdentifier("com.apple.filesystems.apfs");
    if (status != kOSReturnSuccess) {
        panic("NT01 SourceStorage: APFS load failed %x", status);
    }

    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) {
        panic("NT01 SourceStorage: cannot begin class registration");
    }
    source_storage_base_init();
    source_storage_ufs_init();
    source_storage_ram_init();
    status = OSMetaClass::postModLoad(handle);
    if (status != kOSReturnSuccess) {
        panic("NT01 SourceStorage: class registration failed %x", status);
    }

    OSDictionary *matching = IOService::serviceMatching("IOPlatformExpertDevice");
    IOService *provider = matching ? IOService::waitForMatchingService(matching, 5000000000ULL) : nullptr;
    OSSafeReleaseNULL(matching);
    if (!provider) {
        panic("NT01 SourceStorage: platform root unavailable");
    }

    gStorageDriver = native_ufs_source_create();
    if (!gStorageDriver) {
        panic("NT01 SourceStorage: cannot allocate NativeUfs");
    }
    const char *step = !gStorageDriver->init() ? "init" : !gStorageDriver->attach(provider) ? "attach" :
                       !gStorageDriver->start(provider) ? "start" : nullptr;
    if (step) {
        panic("NT01 SourceStorage: UFS %s failed (root step %u: %s)",
              step, native_ufs_root_step,
              native_ufs_root_failure ? native_ufs_root_failure : "no reason recorded");
    }
    IOLog("NT01 SourceStorage: SM8650 UFS started via IOStorageFamily\n");
    start_data_disk(provider);
}
