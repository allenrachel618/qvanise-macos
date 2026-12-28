// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stddef.h>
#include <stdint.h>

// CPU backing and pmap indices use native pages. NativeAdreno's SMMU range
// and user ABI continue to enumerate 4 KiB GPU pages.
static constexpr unsigned kPadGpuCpuPageShift = 14;
static constexpr size_t kPadGpuCpuPageBytes = size_t{1} << kPadGpuCpuPageShift;
static constexpr size_t kPadGpuCpuPageMask = kPadGpuCpuPageBytes - 1;
class NativeAdrenoMemory;
class IOMemoryDescriptor;
bool padGpuSnoopsReadImport(const NativeAdrenoMemory *, unsigned permissions);
bool padGpuSnoopsRwHostImport(const NativeAdrenoMemory *, unsigned permissions, unsigned writeback, unsigned shareability);
bool padCleanInvalidatePrivatePoolBo(const NativeAdrenoMemory *);
extern "C" uint64_t qvanise_snooped_imports[3];
extern "C" uint64_t qvanise_read_clean_bytes[2];
extern "C" uint64_t qvanise_private_noncoh[2];
extern "C" void qvanise_note_gpu_cleaned_import(uint64_t physical, size_t bytes);
extern "C" bool qvanise_consume_gpu_cleaned_import(uint64_t physical, size_t bytes);
extern "C" bool qvanise_note_ubwc_surface(uint64_t physical, uint32_t totalBytes,
    uint32_t pixelOffset, uint32_t pixelPitch, uint32_t flagPitch);
extern "C" bool qvanise_note_ubwc_companion(uint64_t iosPhysical, IOMemoryDescriptor *compDesc,
    uint32_t totalBytes, uint32_t pixelOffset, uint32_t pixelPitch, uint32_t flagPitch);
extern "C" void qvanise_clear_ubwc_surface(uint64_t physical);
extern "C" void qvanise_clear_ubwc_by_companion(IOMemoryDescriptor *compDesc);
extern "C" bool qvanise_query_ubwc_surface(uint64_t physical, uint32_t *outTotalBytes,
    uint32_t *outPixelOffset, uint32_t *outPixelPitch, uint32_t *outFlagPitch);
extern "C" bool qvanise_retain_ubwc_companion(uint64_t iosPhysical, IOMemoryDescriptor **outCompDesc,
    uint32_t *outTotalBytes, uint32_t *outPixelOffset, uint32_t *outPixelPitch, uint32_t *outFlagPitch);
extern "C" bool qvanise_ubwc_companion_matches(uint64_t iosPhysical, const IOMemoryDescriptor *compDesc, bool curActive);
extern "C" void qvanise_set_dpu_scanout_slot(unsigned slot, uint64_t physical);
extern "C" bool qvanise_is_dpu_scanout_surface(uint64_t physical);

static constexpr size_t padGpuBackingBytes(size_t bytes)
{
    return bytes > SIZE_MAX - kPadGpuCpuPageMask ? 0 : (bytes + kPadGpuCpuPageMask) & ~kPadGpuCpuPageMask;
}
