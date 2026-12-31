// SPDX-License-Identifier: BSD-2-Clause-Patent
// AppleKeyStoreState / NativeKeyStoreEvents probe for NT01 macOS 27.3.
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSKext.h>
#include <libkern/c++/OSSymbol.h>
#include <pexpert/pexpert.h>
#include <mach/kmod.h>
#include <string.h>
#include "Nt01AksDiag.h"

extern kmod_info_t g_kernel_kmod_info;
extern "C" int proc_selfpid(void) __attribute__((weak_import));
extern "C" void native_keyevents_static_init(void) __asm__("__GLOBAL__sub_I_NativeKeyStoreEvents.cpp");
extern "C" IOService *native_keyevents_allocate(void);

extern "C" {
volatile uint32_t native_keyevents_stage;
volatile uint32_t native_keyevents_refused_opens;
volatile int native_keyevents_status = -1;
volatile uint64_t native_keyevents_service;

volatile uint32_t native_aks_opens;
volatile uint32_t native_aks_calls;
volatile uint32_t native_aks_user_calls;
volatile uint32_t native_aks_overflow_calls;
volatile uint32_t native_aks_last_overflow_sel;
volatile uint32_t native_aks_sel_count[NT01_AKS_DIAG_SELECTORS];
volatile int32_t native_aks_sel_rc[NT01_AKS_DIAG_SELECTORS];
volatile uint32_t native_aks_user_sel_count[NT01_AKS_DIAG_SELECTORS];
volatile int32_t native_aks_user_sel_rc[NT01_AKS_DIAG_SELECTORS];
volatile uint32_t native_aks_ring_seq;
struct nt01_aks_ring_entry native_aks_ring[NT01_AKS_DIAG_RING];

void native_keyevents_open_refused(void) {
    __atomic_add_fetch(&native_keyevents_refused_opens, 1u, __ATOMIC_RELAXED);
}

bool native_aks_state_enabled(void) {
    static int cached = -1;
    if (cached < 0) {
        unsigned value = 0;
        cached = (PE_parse_boot_argn("aks", &value, sizeof(value)) && value == 1u) ? 1 : 0;
    }
    return cached == 1;
}

uint32_t native_aks_lock_state(void) {
    static int cached = -1;
    if (cached < 0) {
        unsigned value = 0;
        if (!PE_parse_boot_argn("aks-sls", &value, sizeof(value)) || value > 7u) value = 0u;
        cached = (int)value;
    }
    return (uint32_t)cached;
}

int native_aks_per_user_not_found(void) {
    static int cached = -2;
    if (cached == -2) {
        int mode = 1;
        unsigned value = 0;
        if (PE_parse_boot_argn("aks-user-notfound", &value, sizeof(value))) mode = value ? 1 : 0;
        cached = mode;
    }
    return cached;
}

int native_aks_soft_screen_lock(void) {
    static int cached = -2;
    if (cached == -2) {
        int mode = 1;
        unsigned value = 0;
        if (PE_parse_boot_argn("aks-screen-lock", &value, sizeof(value))) mode = value ? 1 : 0;
        cached = mode;
    }
    return cached;
}

int native_aks_ref_key_enabled(void) {
    static int cached = -2;
    if (cached == -2) {
        int mode = 0;
        unsigned value = 0;
        if (PE_parse_boot_argn("aks-refkey", &value, sizeof(value))) mode = value ? 1 : 0;
        cached = mode;
    }
    return cached;
}

int native_aks_keybag_enabled(void) {
    return 0;
}

int native_aks_passcode_reset(void) {
    return 0;
}

void native_aks_keybag_lock(void) {}
void native_aks_keybag_unlock(void) {}
int native_aks_keybag_copyin(uint64_t, void *, size_t) { return 14; }
uint64_t native_aks_keybag_now_seconds(void) { return 0; }
void *native_aks_keybag_alloc_scratch(size_t) { return nullptr; }
void native_aks_keybag_free_scratch(void *, size_t) {}
bool native_aks_keybag_write_slot(uint32_t, const uint8_t[4096]) { return false; }

size_t native_aks_device_id(uint8_t *out, size_t capacity) {
    if (!out || capacity < 8u) return 0;
    IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
    OSData *id = chosen ? OSDynamicCast(OSData, chosen->getProperty("unique-chip-id")) : nullptr;
    size_t n = 0;
    if (id && id->getLength() >= 8u && id->getLength() <= capacity) {
        const uint8_t *bytes = static_cast<const uint8_t *>(id->getBytesNoCopy());
        bool nonzero = false;
        for (unsigned i = 0; i < id->getLength(); ++i) {
            out[i] = bytes[i];
            nonzero |= (bytes[i] != 0u);
        }
        if (nonzero) n = id->getLength();
    }
    OSSafeReleaseNULL(chosen);
    return n;
}

void native_aks_opened(void) {
    __atomic_add_fetch(&native_aks_opens, 1u, __ATOMIC_RELAXED);
}

void native_aks_call(uint32_t selector, int32_t result) {
    __atomic_add_fetch(&native_aks_calls, 1u, __ATOMIC_RELAXED);
    if (selector < NT01_AKS_DIAG_SELECTORS) {
        __atomic_add_fetch(&native_aks_sel_count[selector], 1u, __ATOMIC_RELAXED);
        __atomic_store_n(&native_aks_sel_rc[selector], result, __ATOMIC_RELAXED);
    } else {
        __atomic_add_fetch(&native_aks_overflow_calls, 1u, __ATOMIC_RELAXED);
        __atomic_store_n(&native_aks_last_overflow_sel, selector, __ATOMIC_RELAXED);
    }
}

void native_aks_call_detail(uint32_t selector, uint32_t scalar_in_count, uint64_t scalar_in0, int32_t result) {
    int32_t bag = 0;
    if (scalar_in_count >= 1u) {
        const uint32_t low = static_cast<uint32_t>(scalar_in0);
        memcpy(&bag, &low, sizeof(bag));
        if (bag < -3 && bag != -6) {
            __atomic_add_fetch(&native_aks_user_calls, 1u, __ATOMIC_RELAXED);
            if (selector < NT01_AKS_DIAG_SELECTORS) {
                __atomic_add_fetch(&native_aks_user_sel_count[selector], 1u, __ATOMIC_RELAXED);
                __atomic_store_n(&native_aks_user_sel_rc[selector], result, __ATOMIC_RELAXED);
            }
        }
    }
    if (selector != 10u && selector != 11u) {
        const uint32_t seq = __atomic_add_fetch(&native_aks_ring_seq, 1u, __ATOMIC_RELAXED);
        struct nt01_aks_ring_entry *slot = &native_aks_ring[(seq - 1u) & (NT01_AKS_DIAG_RING - 1u)];
        __atomic_store_n(&slot->seq, 0u, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_ACQ_REL);
        const int32_t pid = (&proc_selfpid != nullptr) ? proc_selfpid() : 0;
        __atomic_store_n(&slot->pid, pid, __ATOMIC_RELAXED);
        __atomic_store_n(&slot->selector, selector, __ATOMIC_RELAXED);
        __atomic_store_n(&slot->in_count, scalar_in_count, __ATOMIC_RELAXED);
        __atomic_store_n(&slot->in0_i32, scalar_in_count ? bag : 0, __ATOMIC_RELAXED);
        __atomic_store_n(&slot->rc, result, __ATOMIC_RELAXED);
        __atomic_store_n(&slot->seq, seq, __ATOMIC_RELEASE);
    }
}

void nt01_keystore_probe(void) {
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("offline-key-events", &enabled, sizeof(enabled)) || enabled != 1u ||
        native_keyevents_stage) {
        return;
    }
    native_keyevents_stage = 1u;
    native_keyevents_status = kIOReturnNotPermitted;
    if (!native_aks_state_enabled()) return;
    const OSSymbol *name = OSSymbol::withCString("AppleKeyStore");
    const bool absent = name && !OSMetaClass::getMetaClassWithName(name);
    OSSafeReleaseNULL(name);
    if (!absent) return;
    IOService *provider = IOService::getResourceService();
    if (!provider) return;
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) return;
    native_keyevents_static_init();
    native_keyevents_status = OSMetaClass::postModLoad(handle);
    if (native_keyevents_status) return;
    native_keyevents_stage = 2u;
    IOService *service = native_keyevents_allocate();
    const bool initialized = service && service->init();
    const bool attached = initialized && service->attach(provider);
    const bool started = attached && service->start(provider);
    if (!started) {
        if (attached) service->detach(provider);
        OSSafeReleaseNULL(service);
        native_keyevents_status = kIOReturnError;
        return;
    }
    native_keyevents_service = reinterpret_cast<uintptr_t>(service);
    native_keyevents_status = kIOReturnSuccess;
    native_keyevents_stage = 3u;
    IOLog("NT01 KeyStore: AppleKeyStoreState registered (lock_state=%u)\n", native_aks_lock_state());
}
}
