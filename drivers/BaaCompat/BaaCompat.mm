// SPDX-License-Identifier: BSD-2-Clause-Patent
// Owner runtime compatibility dylib for signed Apple AuthKit / APNs / Store
// daemons on OPD2404 macOS boards without Apple SEP or T2 hardware.
//
// Scope is strictly limited to BAA graceful degradation and error-header cleanup:
//   - Native adid Anisette already succeeds on OPD2404 and MUST NOT be
//     redirected, proxied, or replaced (no loopback relay).
//   - X-Apple-I-MD* / X-Apple-I-SDID Anisette headers are preserved intact.
//   - No __mod_init_func / __init_offsets: initialized via ObjC +load and
//     constant-initialized __DATA,__interpose table only.

#import <CoreFoundation/CoreFoundation.h>
#import <Foundation/Foundation.h>
#import <dispatch/dispatch.h>
#import <mach-o/dyld.h>
#import <objc/runtime.h>
#import <os/lock.h>
#import <os/log.h>

#include <atomic>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern "C" {
Boolean DeviceIdentityIsSupported(void) __attribute__((weak_import));
Boolean DeviceIdentityUCRTAttestationSupported(void) __attribute__((weak_import));
}

namespace {

constexpr char kDisableFlagPath[] = "/private/var/db/unixnu-auth/disable_auth_compat";

using BoolNoArgFn = BOOL (*)(id, SEL);
using ExcludeBaaFn = void (*)(id, SEL, id, id, void (^)(BOOL, NSError *));
using RefreshBaaFn = void (*)(id, SEL, void (^)(BOOL, NSError *));
using SetHeaderFn = void (*)(id, SEL, NSString *, NSString *);
using SetAllHeadersFn = void (*)(id, SEL, NSDictionary<NSString *, NSString *> *);

std::atomic<bool> g_initialized{false};
std::atomic<bool> g_disabled{false};
std::atomic<int> g_fastEnabled{-1};  // -1 unknown, 0 disabled/non-target, 1 enabled
std::atomic<bool> g_imageCallbackRegistered{false};
std::atomic<uint32_t> g_strippedHeaders{0};
std::atomic<uint32_t> g_hookFlags{0};
static os_unfair_lock g_swizzleLock = OS_UNFAIR_LOCK_INIT;

enum HookBit : uint32_t {
    kHookAkDeviceStrongIdInst = 1u << 0,
    kHookAkDeviceStrongIdCls = 1u << 1,
    kHookAkNativeVmExemptInst = 1u << 2,
    kHookAkNativeVmExemptCls = 1u << 3,
    kHookAkSignerExcludeInst = 1u << 4,
    kHookAkSignerExcludeCls = 1u << 5,
    kHookAkServiceRefreshInst = 1u << 6,
    kHookAkServiceRefreshCls = 1u << 7,
    kHookApsBaaEnabledInst = 1u << 8,
    kHookApsBaaEnabledCls = 1u << 9,
    kHookApsUseMultiInst = 1u << 10,
    kHookApsUseMultiCls = 1u << 11,
    kHookApsDevIdSupportedInst = 1u << 12,
    kHookApsDevIdSupportedCls = 1u << 13,
    kHookApsAlbertSupportedInst = 1u << 14,
    kHookApsAlbertSupportedCls = 1u << 15,
    kHookUrlReqSetValue = 1u << 16,
    kHookUrlReqAddValue = 1u << 17,
    kHookUrlReqSetAll = 1u << 18,
};

// Independent original IMP slots for instance (-) and class (+) methods.
std::atomic<BoolNoArgFn> g_origAkDeviceStrongIdInst{nullptr};
std::atomic<BoolNoArgFn> g_origAkDeviceStrongIdCls{nullptr};
std::atomic<BoolNoArgFn> g_origAkNativeVmExemptInst{nullptr};
std::atomic<BoolNoArgFn> g_origAkNativeVmExemptCls{nullptr};
std::atomic<ExcludeBaaFn> g_origAkSignerExcludeInst{nullptr};
std::atomic<ExcludeBaaFn> g_origAkSignerExcludeCls{nullptr};
std::atomic<RefreshBaaFn> g_origAkServiceRefreshInst{nullptr};
std::atomic<RefreshBaaFn> g_origAkServiceRefreshCls{nullptr};
std::atomic<BoolNoArgFn> g_origApsBaaEnabledInst{nullptr};
std::atomic<BoolNoArgFn> g_origApsBaaEnabledCls{nullptr};
std::atomic<BoolNoArgFn> g_origApsUseMultiInst{nullptr};
std::atomic<BoolNoArgFn> g_origApsUseMultiCls{nullptr};
std::atomic<BoolNoArgFn> g_origApsDevIdSupportedInst{nullptr};
std::atomic<BoolNoArgFn> g_origApsDevIdSupportedCls{nullptr};
std::atomic<BoolNoArgFn> g_origApsAlbertSupportedInst{nullptr};
std::atomic<BoolNoArgFn> g_origApsAlbertSupportedCls{nullptr};
std::atomic<SetHeaderFn> g_origUrlReqSetValue{nullptr};
std::atomic<SetHeaderFn> g_origUrlReqAddValue{nullptr};
std::atomic<SetAllHeadersFn> g_origUrlReqSetAll{nullptr};

const char *execBasename(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

bool isAllowlistedProcess(const char *base) {
    if (!base || base[0] == '\0') {
        return false;
    }
    static const char *const kAllowed[] = {
        "akd",
        "FeatureAccessAgent",
        "apsd",
        "amsaccountsd",
        "appstored",
        "accountsd",
        "appleaccountd",
    };
    for (const char *name : kAllowed) {
        if (strcmp(base, name) == 0) {
            return true;
        }
    }
    return false;
}

// Lock-free lazy gate safe to call from dyld __interpose before ObjC +load.
bool isBaaCompatEnabledFast(void) {
    int state = g_fastEnabled.load(std::memory_order_acquire);
    if (state >= 0) {
        return state == 1;
    }
    const char *disableEnv = getenv("UNIXNU_BAA_COMPAT_DISABLE");
    if ((disableEnv && strcmp(disableEnv, "1") == 0) || access(kDisableFlagPath, F_OK) == 0) {
        g_fastEnabled.store(0, std::memory_order_release);
        return false;
    }
    bool allowed = false;
    const char *force = getenv("UNIXNU_BAA_COMPAT_FORCE");
    if (force && strcmp(force, "1") == 0) {
        allowed = true;
    } else {
        char pathBuf[1024];
        uint32_t size = sizeof(pathBuf);
        if (_NSGetExecutablePath(pathBuf, &size) == 0) {
            allowed = isAllowlistedProcess(execBasename(pathBuf));
        }
    }
    g_fastEnabled.store(allowed ? 1 : 0, std::memory_order_release);
    return allowed;
}

Boolean hook_DeviceIdentityIsSupported(void) {
    if (isBaaCompatEnabledFast()) {
        return 0;
    }
    return &DeviceIdentityIsSupported ? DeviceIdentityIsSupported() : 0;
}

Boolean hook_DeviceIdentityUCRTAttestationSupported(void) {
    if (isBaaCompatEnabledFast()) {
        return 0;
    }
    return &DeviceIdentityUCRTAttestationSupported ? DeviceIdentityUCRTAttestationSupported() : 0;
}

struct BoolVoidInterpose {
    Boolean (*replacement)(void);
    Boolean (*replacee)(void);
};

// Constant-initialized function pointers only: zero __mod_init_func / __init_offsets.
__attribute__((used, section("__DATA,__interpose")))
static const BoolVoidInterpose kInterposeDeviceIdentityIsSupported = {
    &hook_DeviceIdentityIsSupported,
    &DeviceIdentityIsSupported,
};

__attribute__((used, section("__DATA,__interpose")))
static const BoolVoidInterpose kInterposeDeviceIdentityUCRT = {
    &hook_DeviceIdentityUCRTAttestationSupported,
    &DeviceIdentityUCRTAttestationSupported,
};

os_log_t baaCompatLog(void) {
    static os_log_t log = nullptr;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        log = os_log_create("org.unixnu.baa-compat", "auth");
    });
    return log;
}

bool isBaaHeaderKey(id key) {
    if (!key || ![key isKindOfClass:[NSString class]]) {
        return false;
    }
    NSString *lower = [static_cast<NSString *>(key) lowercaseString];
    return [lower hasPrefix:@"x-apple-baa-"] || [lower hasPrefix:@"x-apple-host-baa-"];
}

NSDictionary *stripBaaHeaders(NSDictionary *headers) {
    if (!headers || ![headers isKindOfClass:[NSDictionary class]] || headers.count == 0) {
        return headers;
    }
    bool found = false;
    for (id key in headers) {
        if (isBaaHeaderKey(key)) {
            found = true;
            break;
        }
    }
    if (!found) {
        return headers;
    }
    NSMutableDictionary *filtered = [NSMutableDictionary dictionaryWithCapacity:headers.count];
    uint32_t stripped = 0;
    for (id key in headers) {
        if (isBaaHeaderKey(key)) {
            ++stripped;
            continue;
        }
        filtered[key] = headers[key];
    }
    if (stripped > 0) {
        g_strippedHeaders.fetch_add(stripped, std::memory_order_relaxed);
    }
    return [filtered copy];
}

// Prevent accidentally mutating methods owned directly by NSObject root class/metaclass.
Method findNonRootMethod(Class cls, SEL sel, bool isClassMethod) {
    if (!cls) {
        return nullptr;
    }
    Class target = isClassMethod ? object_getClass(cls) : cls;
    Class root = isClassMethod ? object_getClass([NSObject class]) : [NSObject class];
    if (!target || target == root) {
        return nullptr;
    }
    for (Class cur = target; cur && cur != root; cur = class_getSuperclass(cur)) {
        unsigned int count = 0;
        Method *methods = class_copyMethodList(cur, &count);
        if (!methods) {
            continue;
        }
        Method found = nullptr;
        for (unsigned int i = 0; i < count; ++i) {
            if (method_getName(methods[i]) == sel) {
                found = methods[i];
                break;
            }
        }
        free(methods);
        if (found) {
            return found;
        }
    }
    return nullptr;
}

template <typename Fn>
bool swizzleMethodSlot(Class cls,
                       SEL sel,
                       bool isClassMethod,
                       Fn replacement,
                       std::atomic<Fn> *outOrig,
                       uint32_t bit) {
    if ((g_hookFlags.load(std::memory_order_acquire) & bit) != 0) {
        return true;
    }
    Method m = findNonRootMethod(cls, sel, isClassMethod);
    if (!m || !outOrig || !replacement) {
        return false;
    }
    os_unfair_lock_lock(&g_swizzleLock);
    IMP cur = method_getImplementation(m);
    if (!cur) {
        os_unfair_lock_unlock(&g_swizzleLock);
        return false;
    }
    if (cur == reinterpret_cast<IMP>(replacement)) {
        g_hookFlags.fetch_or(bit, std::memory_order_release);
        os_unfair_lock_unlock(&g_swizzleLock);
        return true;
    }
    // A caller can enter the replacement as soon as the runtime installs it.
    outOrig->store(reinterpret_cast<Fn>(cur), std::memory_order_release);
    method_setImplementation(m, reinterpret_cast<IMP>(replacement));
    g_hookFlags.fetch_or(bit, std::memory_order_release);
    os_unfair_lock_unlock(&g_swizzleLock);
    return true;
}

template <typename Fn>
void swizzleInstanceAndClass(const char *clsName,
                             SEL sel,
                             Fn instRepl,
                             std::atomic<Fn> *outInstOrig,
                             uint32_t instBit,
                             Fn clsRepl,
                             std::atomic<Fn> *outClsOrig,
                             uint32_t clsBit) {
    Class cls = objc_getClass(clsName);
    if (!cls) {
        return;
    }
    (void)swizzleMethodSlot(cls, sel, false, instRepl, outInstOrig, instBit);
    (void)swizzleMethodSlot(cls, sel, true, clsRepl, outClsOrig, clsBit);
}

BOOL callOrigBool(std::atomic<BoolNoArgFn> *slot, id self, SEL _cmd) {
    BoolNoArgFn fn = slot->load(std::memory_order_acquire);
    return fn ? fn(self, _cmd) : NO;
}

void completeYesAsync(void (^completion)(BOOL, NSError *)) {
    if (!completion) {
        return;
    }
    void (^cb)(BOOL, NSError *) = [completion copy];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        cb(YES, nil);
    });
}

BOOL hook_akDeviceStrongIdInst(id self, SEL _cmd) {
    return g_disabled.load(std::memory_order_relaxed) ? callOrigBool(&g_origAkDeviceStrongIdInst, self, _cmd) : NO;
}
BOOL hook_akDeviceStrongIdCls(id self, SEL _cmd) {
    return g_disabled.load(std::memory_order_relaxed) ? callOrigBool(&g_origAkDeviceStrongIdCls, self, _cmd) : NO;
}

BOOL hook_akNativeVmExemptInst(id self, SEL _cmd) {
    return g_disabled.load(std::memory_order_relaxed) ? callOrigBool(&g_origAkNativeVmExemptInst, self, _cmd) : YES;
}
BOOL hook_akNativeVmExemptCls(id self, SEL _cmd) {
    return g_disabled.load(std::memory_order_relaxed) ? callOrigBool(&g_origAkNativeVmExemptCls, self, _cmd) : YES;
}

void hook_akSignerExcludeInst(id self, SEL _cmd, id procName, id hostName, void (^completion)(BOOL, NSError *)) {
    if (!g_disabled.load(std::memory_order_relaxed)) {
        completeYesAsync(completion);
        return;
    }
    ExcludeBaaFn fn = g_origAkSignerExcludeInst.load(std::memory_order_acquire);
    if (fn) {
        fn(self, _cmd, procName, hostName, completion);
    }
}
void hook_akSignerExcludeCls(id self, SEL _cmd, id procName, id hostName, void (^completion)(BOOL, NSError *)) {
    if (!g_disabled.load(std::memory_order_relaxed)) {
        completeYesAsync(completion);
        return;
    }
    ExcludeBaaFn fn = g_origAkSignerExcludeCls.load(std::memory_order_acquire);
    if (fn) {
        fn(self, _cmd, procName, hostName, completion);
    }
}

void hook_akServiceRefreshInst(id self, SEL _cmd, void (^completion)(BOOL, NSError *)) {
    if (!g_disabled.load(std::memory_order_relaxed)) {
        completeYesAsync(completion);
        return;
    }
    RefreshBaaFn fn = g_origAkServiceRefreshInst.load(std::memory_order_acquire);
    if (fn) {
        fn(self, _cmd, completion);
    }
}
void hook_akServiceRefreshCls(id self, SEL _cmd, void (^completion)(BOOL, NSError *)) {
    if (!g_disabled.load(std::memory_order_relaxed)) {
        completeYesAsync(completion);
        return;
    }
    RefreshBaaFn fn = g_origAkServiceRefreshCls.load(std::memory_order_acquire);
    if (fn) {
        fn(self, _cmd, completion);
    }
}

// Enabled for all allowlisted processes (not restricted to apsd).
BOOL hook_apsBaaEnabledInst(id self, SEL _cmd) {
    return g_disabled.load(std::memory_order_relaxed) ? callOrigBool(&g_origApsBaaEnabledInst, self, _cmd) : NO;
}
BOOL hook_apsBaaEnabledCls(id self, SEL _cmd) {
    return g_disabled.load(std::memory_order_relaxed) ? callOrigBool(&g_origApsBaaEnabledCls, self, _cmd) : NO;
}

BOOL hook_apsUseMultiInst(id self, SEL _cmd) {
    return g_disabled.load(std::memory_order_relaxed) ? callOrigBool(&g_origApsUseMultiInst, self, _cmd) : NO;
}
BOOL hook_apsUseMultiCls(id self, SEL _cmd) {
    return g_disabled.load(std::memory_order_relaxed) ? callOrigBool(&g_origApsUseMultiCls, self, _cmd) : NO;
}

BOOL hook_apsDevIdSupportedInst(id self, SEL _cmd) {
    return g_disabled.load(std::memory_order_relaxed) ? callOrigBool(&g_origApsDevIdSupportedInst, self, _cmd) : NO;
}
BOOL hook_apsDevIdSupportedCls(id self, SEL _cmd) {
    return g_disabled.load(std::memory_order_relaxed) ? callOrigBool(&g_origApsDevIdSupportedCls, self, _cmd) : NO;
}

BOOL hook_apsAlbertSupportedInst(id self, SEL _cmd) {
    return g_disabled.load(std::memory_order_relaxed) ? callOrigBool(&g_origApsAlbertSupportedInst, self, _cmd) : YES;
}
BOOL hook_apsAlbertSupportedCls(id self, SEL _cmd) {
    return g_disabled.load(std::memory_order_relaxed) ? callOrigBool(&g_origApsAlbertSupportedCls, self, _cmd) : YES;
}

void hook_urlReqSetValue(id self, SEL _cmd, NSString *value, NSString *field) {
    if (!g_disabled.load(std::memory_order_relaxed) && isBaaHeaderKey(field)) {
        g_strippedHeaders.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    SetHeaderFn fn = g_origUrlReqSetValue.load(std::memory_order_acquire);
    if (fn) {
        fn(self, _cmd, value, field);
    }
}

void hook_urlReqAddValue(id self, SEL _cmd, NSString *value, NSString *field) {
    if (!g_disabled.load(std::memory_order_relaxed) && isBaaHeaderKey(field)) {
        g_strippedHeaders.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    SetHeaderFn fn = g_origUrlReqAddValue.load(std::memory_order_acquire);
    if (fn) {
        fn(self, _cmd, value, field);
    }
}

void hook_urlReqSetAllHeaders(id self, SEL _cmd, NSDictionary<NSString *, NSString *> *headers) {
    NSDictionary *filtered = g_disabled.load(std::memory_order_relaxed) ? headers : stripBaaHeaders(headers);
    SetAllHeadersFn fn = g_origUrlReqSetAll.load(std::memory_order_acquire);
    if (fn) {
        fn(self, _cmd, filtered);
    }
}

void installBaaHooks(void) {
    uint32_t before = g_hookFlags.load(std::memory_order_acquire);

    swizzleInstanceAndClass("AKDevice",
                            @selector(isStrongDeviceIdentitySupported),
                            hook_akDeviceStrongIdInst, &g_origAkDeviceStrongIdInst, kHookAkDeviceStrongIdInst,
                            hook_akDeviceStrongIdCls, &g_origAkDeviceStrongIdCls, kHookAkDeviceStrongIdCls);
    swizzleInstanceAndClass("AKNativeAnisetteService",
                            @selector(_isProcessExemptedFromVMBAA),
                            hook_akNativeVmExemptInst, &g_origAkNativeVmExemptInst, kHookAkNativeVmExemptInst,
                            hook_akNativeVmExemptCls, &g_origAkNativeVmExemptCls, kHookAkNativeVmExemptCls);
    swizzleInstanceAndClass("AKStrongDeviceIdentitySigner",
                            @selector(_shouldExcludeBAAForProcessName:requestHostName:completion:),
                            hook_akSignerExcludeInst, &g_origAkSignerExcludeInst, kHookAkSignerExcludeInst,
                            hook_akSignerExcludeCls, &g_origAkSignerExcludeCls, kHookAkSignerExcludeCls);
    swizzleInstanceAndClass("AKAnisetteProvisioningService",
                            @selector(refreshBAADeviceTokenWithCompletion:),
                            hook_akServiceRefreshInst, &g_origAkServiceRefreshInst, kHookAkServiceRefreshInst,
                            hook_akServiceRefreshCls, &g_origAkServiceRefreshCls, kHookAkServiceRefreshCls);

    swizzleInstanceAndClass("APSIdentityUtilities",
                            @selector(baaPushIdentityEnabled),
                            hook_apsBaaEnabledInst, &g_origApsBaaEnabledInst, kHookApsBaaEnabledInst,
                            hook_apsBaaEnabledCls, &g_origApsBaaEnabledCls, kHookApsBaaEnabledCls);
    swizzleInstanceAndClass("APSIdentityUtilities",
                            @selector(useMultiIdentityProvider),
                            hook_apsUseMultiInst, &g_origApsUseMultiInst, kHookApsUseMultiInst,
                            hook_apsUseMultiCls, &g_origApsUseMultiCls, kHookApsUseMultiCls);
    swizzleInstanceAndClass("APSIdentityUtilities",
                            @selector(deviceIdentitySupported),
                            hook_apsDevIdSupportedInst, &g_origApsDevIdSupportedInst, kHookApsDevIdSupportedInst,
                            hook_apsDevIdSupportedCls, &g_origApsDevIdSupportedCls, kHookApsDevIdSupportedCls);
    swizzleInstanceAndClass("APSIdentityUtilities",
                            @selector(albertIdentitySupported),
                            hook_apsAlbertSupportedInst, &g_origApsAlbertSupportedInst, kHookApsAlbertSupportedInst,
                            hook_apsAlbertSupportedCls, &g_origApsAlbertSupportedCls, kHookApsAlbertSupportedCls);

    if (Class urlReqCls = objc_getClass("NSMutableURLRequest")) {
        (void)swizzleMethodSlot(urlReqCls, @selector(setValue:forHTTPHeaderField:), false,
                                hook_urlReqSetValue, &g_origUrlReqSetValue, kHookUrlReqSetValue);
        (void)swizzleMethodSlot(urlReqCls, @selector(addValue:forHTTPHeaderField:), false,
                                hook_urlReqAddValue, &g_origUrlReqAddValue, kHookUrlReqAddValue);
        (void)swizzleMethodSlot(urlReqCls, @selector(setAllHTTPHeaderFields:), false,
                                hook_urlReqSetAllHeaders, &g_origUrlReqSetAll, kHookUrlReqSetAll);
    }

    uint32_t after = g_hookFlags.load(std::memory_order_acquire);
    if (after != before) {
        os_log_info(baaCompatLog(), "installed BAA fallback hooks mask=0x%x", after);
    }
}

void onImageAdded(const struct mach_header *, intptr_t) {
    if (!g_initialized.load(std::memory_order_acquire) || g_disabled.load(std::memory_order_relaxed)) {
        return;
    }
    installBaaHooks();
}

void baaCompatEntry(void) {
    const char *keepEnv = getenv("UNIXNU_BAA_COMPAT_KEEP_ENV");
    if (!keepEnv || strcmp(keepEnv, "1") != 0) {
        unsetenv("DYLD_INSERT_LIBRARIES");
    }
    if (!isBaaCompatEnabledFast()) {
        g_disabled.store(true, std::memory_order_release);
        return;
    }
    g_initialized.store(true, std::memory_order_release);
    installBaaHooks();

    bool expected = false;
    if (g_imageCallbackRegistered.compare_exchange_strong(
            expected, true, std::memory_order_acq_rel, std::memory_order_relaxed)) {
        _dyld_register_func_for_add_image(onImageAdded);
    }
}

}  // namespace

extern "C" __attribute__((visibility("default"))) NSDictionary *unixnu_baa_compat_strip_headers_for_testing(
    NSDictionary *headers) {
    return g_disabled.load(std::memory_order_relaxed) ? headers : stripBaaHeaders(headers);
}

extern "C" __attribute__((visibility("default"))) uint32_t unixnu_baa_compat_stripped_count_for_testing(void) {
    return g_strippedHeaders.load(std::memory_order_relaxed);
}

extern "C" __attribute__((visibility("default"))) uint32_t unixnu_baa_compat_hook_mask_for_testing(void) {
    return g_hookFlags.load(std::memory_order_acquire);
}

@interface UniXNUBaaCompatBootstrap : NSObject
@end

@implementation UniXNUBaaCompatBootstrap
+ (void)load {
    baaCompatEntry();
}
@end
