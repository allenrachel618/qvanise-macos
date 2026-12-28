// SPDX-License-Identifier: BSD-2-Clause-Patent
// QVANISE IOKit audio service (QvaniseAudio ABI compatible) for macOS CoreAudio HAL plug-in.
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include "PadAudioAbi.h"

extern "C" IOBufferMemoryDescriptor *qvanise_audio_memory(uint32_t type);
extern "C" int qvanise_audio_request(uint32_t selector);
extern "C" vm_offset_t phystokv(uint64_t pa);
extern "C" uint64_t pmap_find_pa(void *pmap, uint64_t va);

extern "C" {
volatile int32_t qvanise_audio_service_stats[8];
volatile uint64_t qvanise_audio_clock_stats[4];
}

// Updates CoreAudio's cached 24 MHz host clock constant in the shared cache backing page
// to match SM8650's 19.2 MHz ARM generic timer frequency (prevents 26.7 ms vs 21.3 ms drift).
static IOReturn setHostClock(task_t task, uint64_t address)
{
    constexpr uint64_t kApple24Mhz = 0x4176e36000000000ULL; // 24000000.0
    qvanise_audio_clock_stats[1] = address;
    qvanise_audio_clock_stats[2] = 0;
    qvanise_audio_clock_stats[3] = 0;
    qvanise_audio_clock_stats[0] = 1;
    if ((address & 7) || address < 0x180000000ULL || address >= 0x400000000ULL)
        return kIOReturnBadArgument;
    IOMemoryDescriptor *memory = IOMemoryDescriptor::withAddressRange(address, 8, kIODirectionOut, task);
    if (!memory) return kIOReturnNoMemory;
    qvanise_audio_clock_stats[0] = 2;
    IOReturn r = memory->prepare();
    if (r != kIOReturnSuccess) {
        memory->release();
        return r;
    }
    uint64_t seen = 0;
    qvanise_audio_clock_stats[0] = 3;
    r = copyin(address, &seen, 8) ? kIOReturnNotReadable : kIOReturnNoResources;
    qvanise_audio_clock_stats[3] = seen;
    const uint64_t pa = (r == kIOReturnNoResources) ? pmap_find_pa(get_task_pmap(task), address) : 0;
    qvanise_audio_clock_stats[2] = pa;
    if (pa) {
        qvanise_audio_clock_stats[0] = 4;
        volatile uint64_t *value = reinterpret_cast<volatile uint64_t *>(phystokv(pa));
        mach_timebase_info_data_t tb{};
        clock_timebase_info(&tb);
        const uint64_t hz = 1000000000ULL * tb.denom / tb.numer;
        const unsigned top = 63 - static_cast<unsigned>(__builtin_clzll(hz));
        const uint64_t bits = (static_cast<uint64_t>(1023 + top) << 52) |
                              ((hz << (52 - top)) & ((1ULL << 52) - 1));
        r = kIOReturnUnsupported;
        if (*value == seen && (seen == kApple24Mhz || seen == bits)) {
            qvanise_audio_clock_stats[0] = 5;
            *value = bits;
            __asm__ volatile("dsb sy" ::: "memory");
            qvanise_audio_clock_stats[0] = 0;
            r = kIOReturnSuccess;
        }
    }
    memory->complete();
    memory->release();
    return r;
}

class QvaniseAudio : public IOService {
    OSDeclareDefaultStructors(QvaniseAudio)
public:
    bool startAudio() {
        setProperty("NativeSandboxGrantProcess",
                    "coreaudiod,com.apple.audio.DriverHelper,com.apple.audio.Core-Audio-Driver-Service.helper");
        setProperty("IOUserClientClass", "QvaniseAudioUserClient");
        registerService();
        return true;
    }
};
OSDefineMetaClassAndStructors(QvaniseAudio, IOService)

class QvaniseAudioUserClient : public IOUserClient {
    OSDeclareDefaultStructors(QvaniseAudioUserClient)
    task_t owner = nullptr;
public:
    bool initWithTask(task_t task, void *security, UInt32 type, OSDictionary *properties) override {
        if (!IOUserClient::initWithTask(task, security, type, properties)) return false;
        owner = task;
        return true;
    }
    bool start(IOService *provider) override {
        if (!OSDynamicCast(QvaniseAudio, provider) || !IOUserClient::start(provider)) return false;
        qvanise_audio_service_stats[1] = qvanise_audio_service_stats[1] + 1;
        return true;
    }
    IOReturn clientClose() override {
        qvanise_audio_request(QvaniseAudioStopOutput);
        qvanise_audio_request(QvaniseAudioStopInput);
        qvanise_audio_request(PadAudioStopDpOutput);
        qvanise_audio_request(PadAudioStopHphOutput);
        qvanise_audio_service_stats[2] = qvanise_audio_service_stats[2] + 1;
        terminate();
        return kIOReturnSuccess;
    }
    IOReturn clientMemoryForType(UInt32 type, IOOptionBits *options, IOMemoryDescriptor **memory) override {
        IOBufferMemoryDescriptor *m = qvanise_audio_memory(type);
        if (!m) return kIOReturnBadArgument;
        *options = 0;
        *memory = m;
        qvanise_audio_service_stats[5] = qvanise_audio_service_stats[5] + 1;
        return kIOReturnSuccess;
    }
    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args,
                            IOExternalMethodDispatch *, OSObject *, void *) override {
        if (selector == QvaniseAudioSetHostClock && args->scalarInputCount == 1 && !args->structureInputSize)
            return setHostClock(owner, args->scalarInput[0]);
        if (selector > PadAudioStopHphOutput || args->scalarInputCount || args->structureInputSize)
            return kIOReturnBadArgument;
        qvanise_audio_service_stats[3] = qvanise_audio_service_stats[3] + 1;
        if (qvanise_audio_request(selector)) {
            qvanise_audio_service_stats[4] = qvanise_audio_service_stats[4] + 1;
            return kIOReturnNotReady;
        }
        return kIOReturnSuccess;
    }
};
OSDefineMetaClassAndStructors(QvaniseAudioUserClient, IOUserClient)

extern "C" void qvanise_audio_service_start(void)
{
    QvaniseAudio *audio = OSTypeAlloc(QvaniseAudio);
    if (!audio || !audio->init() || !audio->attach(IOService::getPlatform())) {
        if (audio) audio->release();
        qvanise_audio_service_stats[0] = -1;
        return;
    }
    if (!audio->start(IOService::getPlatform()) || !audio->startAudio()) {
        qvanise_audio_service_stats[0] = -2;
        audio->detach(IOService::getPlatform());
        audio->release();
        return;
    }
    qvanise_audio_service_stats[0] = 1;
    audio->release();
}
