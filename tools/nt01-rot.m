// nt01-rot: display rotation / mode status helper for NT01 macOS 27.3
// build: clang -arch arm64 -O2 -fobjc-arc -framework Cocoa -framework CoreGraphics -o nt01-rot nt01-rot.m
#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>
#import <dlfcn.h>
#import <objc/message.h>
#import <objc/runtime.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef CGError (*SLSSetDisplayRotationFn)(CGDirectDisplayID display, uint32_t rotation);

static id mpDisplay(CGDirectDisplayID d) {
    static void *h = NULL;
    if (!h) h = dlopen("/System/Library/PrivateFrameworks/MonitorPanel.framework/MonitorPanel", RTLD_NOW);
    if (!h) return nil;
    Class cls = objc_getClass("MPDisplayMgr");
    if (!cls) return nil;
    id mgr = ((id (*)(Class, SEL))objc_msgSend)(cls, sel_registerName("sharedMgr"));
    if (!mgr) return nil;
    SEL sel = sel_registerName("displayWithID:");
    if (![mgr respondsToSelector:sel]) return nil;
    return ((id (*)(id, SEL, int))objc_msgSend)(mgr, sel, (int)d);
}

static void status(CGDirectDisplayID d) {
    CGDisplayModeRef cur = CGDisplayCopyDisplayMode(d);
    size_t w = 0, h = 0, pw = 0, ph = 0;
    double hz = 0;
    if (cur) {
        w = CGDisplayModeGetWidth(cur); h = CGDisplayModeGetHeight(cur);
        pw = CGDisplayModeGetPixelWidth(cur); ph = CGDisplayModeGetPixelHeight(cur);
        hz = CGDisplayModeGetRefreshRate(cur);
        CGDisplayModeRelease(cur);
    }
    CGRect b = CGDisplayBounds(d);
    double rot = CGDisplayRotation(d);
    printf("[status] id=0x%x builtin=%d rot=%.0f bounds=%.0fx%.0f mode=%zux%zu pt (%zux%zu px @ %.1f Hz)\n",
           d, CGDisplayIsBuiltin(d) ? 1 : 0, rot, b.size.width, b.size.height, w, h, pw, ph, hz);
    id mp = mpDisplay(d);
    if (mp) {
        BOOL can = ((BOOL (*)(id, SEL))objc_msgSend)(mp, sel_registerName("canChangeOrientation"));
        int ori = ((int (*)(id, SEL))objc_msgSend)(mp, sel_registerName("orientation"));
        BOOL sens = ((BOOL (*)(id, SEL))objc_msgSend)(mp, sel_registerName("hasRotationSensor"));
        printf("[mp] canChange=%d orientation=%d hasRotationSensor=%d\n", can ? 1 : 0, ori, sens ? 1 : 0);
    } else {
        printf("[mp] no MPDisplay\n");
    }
    NSScreen *s = [NSScreen mainScreen];
    if (s) {
        NSRect f = s.frame;
        printf("[ns] mainScreen=%.0fx%.0f backing=%.2f\n", f.size.width, f.size.height, s.backingScaleFactor);
    }
    fflush(stdout);
}

static CGDirectDisplayID builtin(void) {
    CGDirectDisplayID ids[16] = {0};
    uint32_t n = 0;
    if (CGGetOnlineDisplayList(16, ids, &n) == kCGErrorSuccess) {
        for (uint32_t i = 0; i < n; i++) if (CGDisplayIsBuiltin(ids[i])) return ids[i];
    }
    return CGMainDisplayID();
}

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        CGDirectDisplayID d = builtin();
        if (argc < 2 || strcmp(argv[1], "status") == 0) {
            status(d);
            return 0;
        }
        if (strcmp(argv[1], "modes") == 0) {
            NSDictionary *opts = @{(__bridge NSString *)kCGDisplayShowDuplicateLowResolutionModes: @YES};
            CFArrayRef arr = CGDisplayCopyAllDisplayModes(d, (__bridge CFDictionaryRef)opts);
            if (arr) {
                for (CFIndex i = 0; i < CFArrayGetCount(arr); i++) {
                    CGDisplayModeRef m = (CGDisplayModeRef)CFArrayGetValueAtIndex(arr, i);
                    printf("mode[%ld] %zux%zu pt %zux%zu px @ %.1f Hz\n", (long)i,
                           CGDisplayModeGetWidth(m), CGDisplayModeGetHeight(m),
                           CGDisplayModeGetPixelWidth(m), CGDisplayModeGetPixelHeight(m),
                           CGDisplayModeGetRefreshRate(m));
                }
                CFRelease(arr);
            }
            return 0;
        }
        if (strcmp(argv[1], "setmode") == 0 && argc >= 6) {
            size_t tw = (size_t)atoi(argv[2]), th = (size_t)atoi(argv[3]);
            size_t tpw = (size_t)atoi(argv[4]), tph = (size_t)atoi(argv[5]);
            int perm = (argc >= 7 && strcmp(argv[6], "permanent") == 0);
            NSDictionary *opts = @{(__bridge NSString *)kCGDisplayShowDuplicateLowResolutionModes: @YES};
            CFArrayRef arr = CGDisplayCopyAllDisplayModes(d, (__bridge CFDictionaryRef)opts);
            CGDisplayModeRef best = NULL;
            if (arr) {
                for (CFIndex i = 0; i < CFArrayGetCount(arr); i++) {
                    CGDisplayModeRef m = (CGDisplayModeRef)CFArrayGetValueAtIndex(arr, i);
                    if (CGDisplayModeGetWidth(m) == tw && CGDisplayModeGetHeight(m) == th &&
                        CGDisplayModeGetPixelWidth(m) == tpw && CGDisplayModeGetPixelHeight(m) == tph) {
                        double hz = CGDisplayModeGetRefreshRate(m);
                        if (!best || hz > CGDisplayModeGetRefreshRate(best)) best = m;
                    }
                }
            }
            if (!best) { fprintf(stderr, "mode %zux%zu pt %zux%zu px not found\n", tw, th, tpw, tph); return 4; }
            CGDisplayConfigRef cfg = NULL;
            if (CGBeginDisplayConfiguration(&cfg) != kCGErrorSuccess) { fprintf(stderr, "begin cfg failed\n"); return 5; }
            CGError ce = CGConfigureDisplayWithDisplayMode(cfg, d, best, NULL);
            CGError re = CGCompleteDisplayConfiguration(cfg, perm ? kCGConfigurePermanently : kCGConfigureForSession);
            printf("[setmode] configure=%d complete=%d (%zux%zu pt %zux%zu px @ %.1f Hz) perm=%d\n",
                   (int)ce, (int)re, tw, th, tpw, tph, CGDisplayModeGetRefreshRate(best), perm);
            if (arr) CFRelease(arr);
            usleep(400000);
            status(d);
            return 0;
        }
        if (strcmp(argv[1], "rotate") == 0 && argc >= 3) {
            int deg = atoi(argv[2]);
            const char *api = (argc >= 4) ? argv[3] : "mp";
            if (strcmp(api, "sls") == 0) {
                void *h = dlopen("/System/Library/PrivateFrameworks/SkyLight.framework/SkyLight", RTLD_NOW);
                SLSSetDisplayRotationFn fn = h ? (SLSSetDisplayRotationFn)dlsym(h, "SLSSetDisplayRotation") : NULL;
                if (!fn) { fprintf(stderr, "SLSSetDisplayRotation missing\n"); return 3; }
                CGError e = fn(d, (uint32_t)deg);
                printf("[sls] SLSSetDisplayRotation(0x%x,%d)=%d\n", d, deg, (int)e);
            } else {
                id mp = mpDisplay(d);
                if (!mp) { fprintf(stderr, "no MPDisplay\n"); return 3; }
                BOOL can = ((BOOL (*)(id, SEL))objc_msgSend)(mp, sel_registerName("canChangeOrientation"));
                printf("[mp] canChange=%d setOrientation(%d)\n", can ? 1 : 0, deg);
                ((void (*)(id, SEL, int))objc_msgSend)(mp, sel_registerName("setOrientation:"), deg);
            }
            usleep(400000);
            status(d);
            return 0;
        }
        fprintf(stderr, "usage: nt01-rot status|modes|rotate <deg> [mp|sls]\n");
        return 2;
    }
}
