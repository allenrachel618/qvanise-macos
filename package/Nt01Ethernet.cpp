// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure-software, zero-MMIO en0 IOEthernetController for NT01 macOS 27.3 (26C5035r).
//
// IOTimeSyncFamily derives the TimeSync clock identifier from the MAC address of an
// IOEthernetInterface or IO80211Interface; without en0, clocksyncd never publishes a
// clock and WindowServer waits indefinitely before presenting.
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/OSKextLib.h>
#include <kern/thread.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <string.h>
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-anon-enum-enum-conversion"
#define __PRIVATE_SPI__
#include <IOKit/network/IOEthernetController.h>
#include <IOKit/network/IOEthernetInterface.h>
#include <IOKit/network/IONetworkMedium.h>
#pragma clang diagnostic pop

static_assert(sizeof(IOEthernetController) == NT01_ETHERNET_CONTROLLER_SIZE,
              "IOEthernetController size mismatch");

extern kmod_info_t g_kernel_kmod_info;
extern "C" void nt01_ethernet_static_init(void) __asm__("__GLOBAL__sub_I_Nt01Ethernet.cpp");

extern "C" volatile int nt01_ethernet_state = 0;

namespace {

void deriveMacAddress(uint8_t out[6]) {
    IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
    OSData *id = chosen ? OSDynamicCast(OSData, chosen->getProperty("unique-chip-id")) : nullptr;
    uint64_t seed = 0;
    if (id && id->getLength() >= sizeof(seed)) {
        memcpy(&seed, id->getBytesNoCopy(), sizeof(seed));
    }
    OSSafeReleaseNULL(chosen);
    if (!seed) {
        // Deterministic locally-administered unicast fallback when unique-chip-id is absent.
        const uint8_t fallback[6] = {0x02u, 0x4eu, 0x54u, 0x01u, 0x00u, 0x01u};
        memcpy(out, fallback, sizeof(fallback));
        return;
    }
    uint64_t h = 0xcbf29ce484222325ull;
    for (unsigned i = 0; i < 8u; ++i) {
        h = (h ^ ((seed >> (8u * i)) & 0xffu)) * 0x100000001b3ull;
    }
    for (unsigned i = 0; i < 6u; ++i) {
        out[i] = static_cast<uint8_t>(h >> (8u * i));
    }
    out[0] = static_cast<uint8_t>((out[0] & 0xfeu) | 0x02u);
}

}  // namespace

class Nt01Ethernet : public IOEthernetController {
    OSDeclareDefaultStructors(Nt01Ethernet)
    IOEthernetInterface *interface = nullptr;
    const IONetworkMedium *medium = nullptr;
    uint8_t address[6] = {};
    bool enabled = false;

public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    // Prevent IOResources/IOBSD deadlock while attached directly to IOResources.
    UInt32 getFeatures() const override { return kIONetworkFeatureNoBSDWait; }
    IOReturn getHardwareAddress(IOEthernetAddress *out) override {
        if (!out) return kIOReturnBadArgument;
        memcpy(out->bytes, address, sizeof(address));
        return kIOReturnSuccess;
    }
    IOReturn enable(IONetworkInterface *) override {
        enabled = true;
        setLinkStatus(kIONetworkLinkValid | kIONetworkLinkActive, medium, 1000ULL * 1000 * 1000);
        return kIOReturnSuccess;
    }
    IOReturn disable(IONetworkInterface *) override {
        enabled = false;
        setLinkStatus(kIONetworkLinkValid, nullptr);
        return kIOReturnSuccess;
    }
    UInt32 outputPacket(mbuf_t packet, void *) override {
        freePacket(packet);
        return ENOBUFS;
    }
    IOReturn setPromiscuousMode(bool) override { return kIOReturnSuccess; }
    IOReturn setMulticastMode(bool) override { return kIOReturnSuccess; }
    IOReturn setMulticastList(IOEthernetAddress *, UInt32) override { return kIOReturnSuccess; }
};

OSDefineMetaClassAndStructors(Nt01Ethernet, IOEthernetController)

bool Nt01Ethernet::start(IOService *provider) {
    deriveMacAddress(address);
    if (!IOEthernetController::start(provider)) return false;
    OSDictionary *media = OSDictionary::withCapacity(1);
    IONetworkMedium *auto1g = IONetworkMedium::medium(
        static_cast<IOMediumType>(kIOMediumIEEE80211Auto), 1000ULL * 1000 * 1000);
    const bool ok = media && auto1g && IONetworkMedium::addMedium(media, auto1g) &&
                    publishMediumDictionary(media);
    medium = ok ? IONetworkMedium::getMediumWithType(getMediumDictionary(), auto1g->getType()) : nullptr;
    OSSafeReleaseNULL(auto1g);
    OSSafeReleaseNULL(media);
    if (!ok || !medium || !setSelectedMedium(medium)) return false;
    setProperty("IOBuiltin", true);
    if (!attachInterface(reinterpret_cast<IONetworkInterface **>(&interface), false)) return false;
    interface->registerService();
    return true;
}

void Nt01Ethernet::stop(IOService *provider) {
    if (interface) {
        detachInterface(interface);
        OSSafeReleaseNULL(interface);
    }
    IOEthernetController::stop(provider);
}

namespace {

void worker(void *, wait_result_t) {
    const OSReturn loaded = OSKextLoadKextWithIdentifier("com.apple.iokit.IONetworkingFamily");
    if (loaded != kOSReturnSuccess && loaded != kOSKextReturnStartStopError) {
        nt01_ethernet_state = -1;
        IOLog("NT01 Ethernet: not started (-1, kext=%x)\n", loaded);
        thread_terminate(current_thread());
    }
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) {
        nt01_ethernet_state = -2;
        IOLog("NT01 Ethernet: not started (-2)\n");
        thread_terminate(current_thread());
    }
    nt01_ethernet_static_init();
    if (OSMetaClass::postModLoad(handle)) {
        nt01_ethernet_state = -3;
        IOLog("NT01 Ethernet: not started (-3)\n");
        thread_terminate(current_thread());
    }
    Nt01Ethernet *controller = OSTypeAlloc(Nt01Ethernet);
    IOService *parent = IOService::getResourceService();
    bool attached = false;
    if (!controller || !controller->init(nullptr) || !parent) {
        nt01_ethernet_state = -4;
    } else if (!(attached = controller->attach(parent))) {
        nt01_ethernet_state = -5;
    } else if (!controller->start(parent)) {
        nt01_ethernet_state = -6;
    } else {
        controller->registerService();
        nt01_ethernet_state = 1;
        IOLog("NT01 Ethernet: en0 IOEthernetController registered\n");
    }
    if (nt01_ethernet_state != 1) {
        if (attached) controller->detach(parent);
        IOLog("NT01 Ethernet: not started (%d)\n", nt01_ethernet_state);
    }
    OSSafeReleaseNULL(controller);
    thread_terminate(current_thread());
}

}  // namespace

extern "C" void nt01_ethernet_probe(void) {
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("ethernet", &enabled, sizeof(enabled)) || enabled != 1u) return;
    thread_t thread = nullptr;
    if (kernel_thread_start(worker, nullptr, &thread) == KERN_SUCCESS) thread_deallocate(thread);
    else nt01_ethernet_state = -7;
}
