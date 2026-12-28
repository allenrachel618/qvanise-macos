#!/usr/bin/env python3
"""Compose QVANISE SM8650 DPU 10.0 + board providers + Touch HID + Keystore for iPadOS 27 (24A446)."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

TREE = Path(__file__).resolve().parents[1]
DEVICE = Path(os.environ["UNIXNU_DEVICE"]).resolve()
PAD = DEVICE.parent
UPSTREAM_QVANISE = PAD / ".cache/upstream-qvanise"


def main():
    sys.path.insert(0, str(TREE / "scripts"))
    sys.path.insert(0, str(PAD / "tools/xnuprelink"))
    from kc_image import Image

    build = os.environ.get("UNIXNU_IPSW_BUILD", "24A446")
    display_abi_path = UPSTREAM_QVANISE / f"scripts/legacy-display-{build}.json"
    abi = json.loads(display_abi_path.read_text())
    cache = (DEVICE / f".cache/ipsw/{build}/kernelcache.decompressed").read_bytes()
    if hashlib.sha256(cache).hexdigest() != abi["kernelcache_sha256"]:
        raise SystemExit("Original iPadOS 27 display ABI belongs to a different kernelcache")
    root = Image(cache)
    pointers = root.fixups()

    reference = UPSTREAM_QVANISE / "scripts/build-gop-legacy-display-27.py"
    reference_source = reference.read_text()
    source = reference_source[:reference_source.index("# The keystore state service (AppleKeyStoreState)")]

    # Patch PadLegacyDisplay.cpp copy for iPadOS 27: decode linear RGBA16F (8 B/px)
    # surfaces cleanly in qvanise_capture_scanout() so PADBTFB2 screenshots are crisp RGB565.
    legacy_out = TREE / "build/qvanise-legacy-probe"
    legacy_out.mkdir(parents=True, exist_ok=True)
    legacy_src = (PAD / "package/PadLegacyDisplay.cpp").read_text()
    old_cap_loop = """        for (uint64_t y = 0; y < rows; ++y) {
            const unsigned row = y * video.v_height / rows;
            const auto *source = reinterpret_cast<const volatile uint8_t *>(packedScanout ?
                packedScanout[row / 256] + (row % 256) * stride : linear + row * stride);
            auto *dest = capture.pixels + y * capture.width;
            for (uint64_t x = 0; x < capture.width; ++x) {
                const auto *pixel = source + (x * video.v_width / capture.width) * (packedScanout ? 3 : 4);
                const uint32_t bgrx = pixel[0] | (uint32_t(pixel[1]) << 8) | (uint32_t(pixel[2]) << 16);
                dest[x] = static_cast<uint16_t>(((bgrx >> 8) & 0xf800) |
                    ((bgrx >> 5) & 0x07e0) | ((bgrx >> 3) & 0x001f));
            }
        }"""
    new_cap_loop = """        auto fp16ToSrgb8 = [](uint16_t h) -> uint32_t {
            if (h & 0x8000u) return 0u;
            const uint32_t exp = (h >> 10) & 0x1fu;
            if (exp == 0u) return 0u;
            if (exp >= 15u) return 255u;
            const uint32_t mant = h & 0x3ffu;
            const uint32_t shift = 15u - exp;
            const uint32_t lin16 = (((1024u | mant) << 6) + (1u << (shift - 1u))) >> shift;
            uint32_t v = lin16 * 65535u;
            uint32_t r = lin16 ? 32768u : 0u;
            if (r) {
                for (int it = 0; it < 6; ++it) r = (r + v / r) >> 1;
            }
            const uint32_t s = r >> 8;
            return s > 255u ? 255u : s;
        };
        const bool isFp16 = directScanout && !packedScanout && stride >= video.v_width * 8u;
        for (uint64_t y = 0; y < rows; ++y) {
            const unsigned row = y * video.v_height / rows;
            const auto *source = reinterpret_cast<const volatile uint8_t *>(packedScanout ?
                packedScanout[row / 256] + (row % 256) * stride : linear + row * stride);
            auto *dest = capture.pixels + y * capture.width;
            if (isFp16) {
                for (uint64_t x = 0; x < capture.width; ++x) {
                    const auto *pixel = source + (x * video.v_width / capture.width) * 8u;
                    const uint16_t rh = uint16_t(pixel[0]) | (uint16_t(pixel[1]) << 8);
                    const uint16_t gh = uint16_t(pixel[2]) | (uint16_t(pixel[3]) << 8);
                    const uint16_t bh = uint16_t(pixel[4]) | (uint16_t(pixel[5]) << 8);
                    const uint32_t r8 = fp16ToSrgb8(rh);
                    const uint32_t g8 = fp16ToSrgb8(gh);
                    const uint32_t b8 = fp16ToSrgb8(bh);
                    dest[x] = static_cast<uint16_t>(((r8 & 0xf8u) << 8) | ((g8 & 0xfcu) << 3) | (b8 >> 3));
                }
            } else {
                for (uint64_t x = 0; x < capture.width; ++x) {
                    const auto *pixel = source + (x * video.v_width / capture.width) * (packedScanout ? 3 : 4);
                    const uint32_t bgrx = pixel[0] | (uint32_t(pixel[1]) << 8) | (uint32_t(pixel[2]) << 16);
                    dest[x] = static_cast<uint16_t>(((bgrx >> 8) & 0xf800) |
                        ((bgrx >> 5) & 0x07e0) | ((bgrx >> 3) & 0x001f));
                }
            }
        }"""
    assert legacy_src.count(old_cap_loop) == 1
    legacy_patched = legacy_out / "PadLegacyDisplay27.cpp"
    legacy_patched.write_text(legacy_src.replace(old_cap_loop, new_cap_loop, 1))
    source = source.replace("ROOT / 'kits/qvanise/LegacyDisplayProbe.cpp'", f"Path({str(legacy_patched)!r})")

    # Prepare NativeLegacyDisplay.cpp with caihong SM8650 DPU 10.0 direct scanout (iPadOS 27 ABI)
    driver_dir = PAD / "sources/UniXNU/drivers/GopFramebuffer"
    display_source = (driver_dir / "NativeLegacyDisplay.cpp").read_text()

    # Keep PadDpuScanout.inc safe for iPadOS 27 (!NATIVE_LEGACY_MACOS):
    # - define kLegacyCurrentSwap from legacy-display-24A446.json (0x1a40)
    # - make padNoteSwapInfoTime & padNotifyRelbuf no-ops when NATIVE_LEGACY_MACOS is not defined
    flip = (PAD / "package/PadDpuScanout.inc").read_text()
    old_note = "void padNoteSwapInfoTime(uint64_t ts) {"
    assert flip.count(old_note) == 1
    flip = flip.replace(old_note, "void padNoteSwapInfoTime(uint64_t ts) {\n#ifndef NATIVE_LEGACY_MACOS\n    (void)ts;\n    return;\n#else", 1)
    old_comp = "uint64_t padSwapCompletionTime() {"
    assert flip.count(old_comp) == 1
    flip = flip.replace(old_comp, "#endif\n}\n\nuint64_t padSwapCompletionTime() {\n#ifndef NATIVE_LEGACY_MACOS\n    return mach_absolute_time();\n#else", 1)
    # Close padNoteSwapInfoTime's extra brace cleanly instead:
    flip = (PAD / "package/PadDpuScanout.inc").read_text()
    old_swap_fns = """void padNoteSwapInfoTime(uint64_t ts) {
    if (!ts) ts = mach_absolute_time();
    auto *self = reinterpret_cast<unsigned char *>(this);
    uint64_t prev = 0;
    memcpy(&prev, self + kLegacySwapInfoTime, sizeof(prev));
    if (ts <= prev) ts = prev + 1;
    const uint64_t delta = prev ? (ts - prev) : padEffectivePeriod();
    memcpy(self + kLegacySwapInfoTime, &ts, sizeof(ts));
    memcpy(self + kLegacySwapInfoTime + 8, &delta, sizeof(delta));
}

uint64_t padSwapCompletionTime() {
    const uint64_t now = mach_absolute_time();
    uint64_t ts = padLastLatchAbs;
    const uint64_t maxAge = padEffectivePeriod() * 2ULL;
    if (!ts || ts > now || (maxAge && now - ts > maxAge)) ts = now;
    padNoteSwapInfoTime(ts);
    return ts;
}

void padNotifyRelbuf(uint32_t swapID, uint64_t shownAt = 0) {"""
    new_swap_fns = """void padNoteSwapInfoTime(uint64_t ts) { (void)ts; }
uint64_t padSwapCompletionTime() { return mach_absolute_time(); }
void padNotifyRelbuf(uint32_t swapID, uint64_t shownAt = 0) { (void)swapID; (void)shownAt; return;"""
    assert flip.count(old_swap_fns) == 1
    flip = flip.replace(old_swap_fns, new_swap_fns, 1)

    # Inline PadDpuColor.inc with iPadOS 27 non-IOAV color ID definitions and non-override gamma/matrix helpers
    color_inc = (PAD / "package/PadDpuColor.inc").read_text()
    old_pub = "bool padPublishColorElements(OSArray *colors, OSArray *timingColors) {"
    end_pub = "\nIOReturn padSelectColorId(uint32_t colorID) {"
    assert color_inc.count(old_pub) == 1 and color_inc.count(end_pub) == 1
    color_inc = (
        "static constexpr uint32_t kDisplayColorID = 100u;\n"
        "static constexpr uint32_t kDisplayTimingID = 200u;\n"
        + color_inc[:color_inc.index(old_pub)]
        + "bool padPublishColorElements(OSArray *, OSArray *) { return true; }\n"
        + color_inc[color_inc.index(end_pub):]
    )
    for ov_old, ov_new in (
        ("IOReturn getGammaTable(void *t) override {", "IOReturn getGammaTable(void *t) {"),
        ("IOReturn setGammaTable(void *t) override {", "IOReturn setGammaTable(void *t) {"),
        ("IOReturn getDisplayMatrix(uint32_t loc,void *v) const override {", "IOReturn getDisplayMatrix(uint32_t loc,void *v) const {"),
        ("IOReturn setDisplayMatrix(uint32_t loc,const void *v) override {", "IOReturn setDisplayMatrix(uint32_t loc,const void *v) {"),
        ("IOReturn swapSetColorMatrix(void *v,uint32_t function,uint32_t index) override {", "IOReturn swapSetColorMatrix(void *v,uint32_t function,uint32_t index) {"),
    ):
        assert color_inc.count(ov_old) == 1
        color_inc = color_inc.replace(ov_old, ov_new, 1)
    assert flip.count('#include "PadDpuColor.inc"') == 1
    flip = flip.replace('#include "PadDpuColor.inc"', color_inc, 1)

    # Inline PadDpuPanel.inc with iPadOS 27 non-IOAV timing stub
    panel_inc = (PAD / "package/PadDpuPanel.inc").read_text()
    old_pt = "bool padPublishPanelTimings(OSArray *list, OSArray *colors, const uint8_t *base,"
    end_pt = "\nstatic IOReturn padEnsureInitAction("
    assert panel_inc.count(old_pt) == 1 and panel_inc.count(end_pt) == 1
    panel_inc = (
        panel_inc[:panel_inc.index(old_pt)]
        + "bool padPublishPanelTimings(OSArray *, OSArray *, const uint8_t *, uint32_t, uint32_t, unsigned) { return true; }\n"
        + panel_inc[panel_inc.index(end_pt):]
    )
    assert flip.count('#include "PadDpuPanel.inc"') == 1
    flip = flip.replace('#include "PadDpuPanel.inc"', panel_inc, 1)

    for previous, selected in (
        ('!attributes->setObject("SupportsPQEOTF",kOSBooleanFalse)',
         '!attributes->setObject("SupportsPQEOTF",kOSBooleanTrue) || !attributes->setObject("SupportsHLGEOTF",kOSBooleanTrue)'),
        ("// 32-bit BGRA, plain ('BGRA') or in Apple's lossless-compressed spelling ('&BGA', one plane): the GPU that renders the surface here writes plain rows\n"
         "// either way (no compression is implemented), so the bytes are the same.",
         "// SM8650 display accepts BGRA and single-plane &BGA."),
        ('!putNumber(source,"IOMFBMaxCompressedSizeInBytes",0)',
         '!putNumber(source,"IOMFBMaxCompressedSizeInBytes",64u*1024u*1024u) ||\n'
         '               !putNumber(source,"IOMFBCompressionSupport",1) ||\n'
         '               !putNumber(source,"IOMFBAsyncRGBCompressionSupport",0)'),
        ('extern "C" uint64_t native_legacy_surface_stride(OSObject *),native_legacy_surface_allocation(OSObject *);',
         'extern "C" uint64_t native_legacy_surface_stride(OSObject *),native_legacy_surface_allocation(OSObject *);\n'
         'extern "C" uint64_t native_legacy_surface_plane_stride(OSObject *, uint32_t);'),
        ('static inline bool nativeBgra(uint32_t format,uint32_t planes) {\n'
         '    return (format==0x42475241 && !planes) || (format==0x26424741 && planes<=1);\n'
         '}',
         'static inline bool nativeBgra(uint32_t format,uint32_t planes) {\n'
         '    return (format==0x42475241 && !planes) || (format==0x26424741 && planes<=1);\n'
         '}\n'
         'extern "C" volatile int qvanise_dpu_wide_scanout __attribute__((weak_import));\n'
         'static inline bool nativeDirectRgb(uint32_t format,uint32_t planes) {\n'
         '    if (nativeBgra(format,planes)) return true;\n'
         '    return !planes && (format==0x6c313072u || format==0x52476841u) &&\n'
         '           (!&qvanise_dpu_wide_scanout || __atomic_load_n(&qvanise_dpu_wide_scanout,__ATOMIC_RELAXED)!=0);\n'
         '}\n'
         'static inline uint64_t padSurfaceStride(OSObject *surface) {\n'
         '    if (!surface) return 0;\n'
         '    if (native_legacy_surface_format(surface)==0x26424741u && native_legacy_surface_planes(surface)==1u) {\n'
         '        const uint64_t pb=native_legacy_surface_plane_stride(surface,0);\n'
         '        if (pb) return pb;\n'
         '    }\n'
         '    return native_legacy_surface_stride(surface);\n'
         '}'),
        ('uint64_t sourceStride=native_legacy_surface_stride(surface);',
         'uint64_t sourceStride=padSurfaceStride(surface);'),
        ('static inline bool nativeScanoutFormat(uint32_t format,uint32_t planes) {return nativeBgra(format,planes) || nativeHalf(format,planes);}',
         'static inline bool nativeScanoutFormat(uint32_t format,uint32_t planes) {return nativeBgra(format,planes) || nativeHalf(format,planes) || (format==0x6c313072u && !planes);}'),
        ('    bool isMainDisplay() override {return primary;}',
         '    bool isMainDisplay() override {return primary;}\n'
         '    uint64_t protectionBits() override {return 0;}'),
        ('extern "C" const unsigned native_legacy_request_layout[6]={kRequestRect0,kRequestRect1,kRequestMasks,kRequestOptions,kRequestDims,kRequestSurfaces};',
         ''),
        ('class NativeLegacyDisplay;',
         'extern "C" const unsigned native_legacy_request_layout[6]={kRequestRect0,kRequestRect1,kRequestMasks,kRequestOptions,kRequestDims,kRequestSurfaces};\nclass NativeLegacyDisplay;'),
        ('if(!consoleReleased){consoleReleased=true;PE_initialize_console(nullptr,kPEDisableScreen);}',
         'if(!consoleReleased){consoleReleased=true;vc_progress_set(0,0);PE_initialize_console(nullptr,kPEDisableScreen);}'),
    ):
        if display_source.count(previous) != 1:
            raise SystemExit(f"Display anchor mismatch: {previous!r}")
        display_source = display_source.replace(previous, selected, 1)

    surface_copy = """        if (directCandidate) {
            const int slot = directSlot(surface, memory);
            if (slot == -2 || (slot >= 0 && padSlotUbwc[slot].active &&
                !padQuerySlotUbwc(slot, uint32_t(sourceStride), padFullGeom).active)) {
                OSSafeReleaseNULL(source);
                padDpuCount(padDpuPerf.rejects);
                native_legacy_transfer_observed(kIOReturnBadArgument, request, 0);
                finishTransfer(request, true);
                return;
            }
            if (slot >= 0) {
                const uint64_t began = nowUs();
                const unsigned cleanLen = padDirectCleanBytes(directSlots[slot].physical, source->getLength(), static_cast<unsigned>(sourceStride * height));
                padCleanDirectScanout(request, slot, directSlots[slot].physical, source->getVirtualAddress(), cleanLen);
                qvanise_source_views[3] = static_cast<uint32_t>(nowUs() - began);
                OSSafeReleaseNULL(padNextView);
                padNextView = source;
                countFormat(5);
                const uint32_t sFmt = native_legacy_surface_format(surface);
                padSubmit(request, slot, uint32_t(sourceStride), sFmt, padReadTransfer(surface, sFmt));
                return;
            }
            OSSafeReleaseNULL(source);
            source = padMapSource(memory, false);
            if (!source || !source->getVirtualAddress() || source->getLength() < allocation) {
                OSSafeReleaseNULL(source);native_legacy_transfer_observed(kIOReturnNoMemory,request,0);finishTransfer(request,true);return;
            }
        }
        const uint64_t cpuFlushStart = nowUs();
        flush_dcache64((addr64_t)source->getVirtualAddress(), (unsigned)source->getLength(), false);
        qvanise_source_views[3] = static_cast<uint32_t>(nowUs() - cpuFlushStart);
        if (dpuReady) {
            uint64_t begin, end;
            __asm__ volatile("isb\\n\\tmrs %0, cntpct_el0" : "=r"(begin) :: "memory");
            const bool copied = padDraw(reinterpret_cast<const uint8_t *>(source->getVirtualAddress()),
                                        sourceStride, source->getLength(), half);
            __asm__ volatile("dsb sy\\n\\tisb\\n\\tmrs %0, cntpct_el0" : "=r"(end) :: "memory");
            OSSafeReleaseNULL(source);
            if (!copied) { native_legacy_transfer_observed(kIOReturnBadArgument,request,0); finishTransfer(request,true); return; }
            native_legacy_copy_timing_observed(end-begin, padTailShown ? length : 3ull*padWidth*padHeight);
            countFormat(half ? 9 : 8);
            padSubmit(request);
            return;
        }"""
    blank_copy = """            if (padInitialize()) {
                padDraw(nullptr, 0, 0, false);
                native_legacy_frame_observed(1,0,0,0,0,0);
                stat(8); note(8,-1,request);
                padSubmit(request);
                return;
            }"""

    for anchor, replacement in (
        ("        if(!native_legacy_ring) {", "        if (!native_legacy_ring && padSwapHistoryRequested()) {"),
        ("        uint32_t submitted=0,retired=0;uint32_t outstanding=0;",
         "        if (!native_legacy_ring_cap) {\n            __atomic_fetch_add(&qvanise_swap_history_skipped, 1, __ATOMIC_RELAXED);\n            return;\n        }\n        uint32_t submitted=0,retired=0;uint32_t outstanding=0;"),
        ("        if(!native_legacy_ring_cap)return;\n        const uint32_t n=native_legacy_ring_count;",
         "        const uint32_t n=native_legacy_ring_count;"),
        ("class NativeLegacyDisplay : public IOMobileFramebufferLegacy {",
         f"static constexpr unsigned kLegacyCurrentSwap = {abi['display']['current']};\n" +
         (PAD / "package/PadDpuVblank.inc").read_text() + "\n" +
         (PAD / "package/PadDpuTimedPresent.inc").read_text() +
         "\nclass NativeLegacyDisplay : public IOMobileFramebufferLegacy {"),
        ("        if(!vsyncTimer || vsyncArmed || !vsyncWanted())return;",
         "        padArmVblank();\n        if(!vsyncTimer || vsyncArmed || !vsyncWanted())return;"),
        ("        native_legacy_vsync_notify(this,now,mach_continuous_time(),vsyncInterval);\n"
         "        native_legacy_vsync_observed(1,vsyncHz);",
         "        const uint64_t effPeriod = padEffectivePeriod();\n"
         "        if (!padLastHwNotify || now - padLastHwNotify >= 2 * effPeriod) {\n"
         "            padLastNotify = now;\n"
         "            native_legacy_vsync_notify(this,now,mach_continuous_time(),effPeriod);\n"
         "            native_legacy_vsync_observed(1,padActivePanelHz ? padActivePanelHz : vsyncHz);\n"
         "            ++qvanise_vblank_stats[5];\n"
         "        }"),
        ("static constexpr unsigned kDirectSlots=4;", "static constexpr unsigned kDirectSlots=8;"),
        ("        for(unsigned k=0;k<kDirectSlots;++k)if(directSlots[k].surface==surface && directSlots[k].memory==memory){directSlots[k].used=directClock;return int(k);}",
         "        for (unsigned k = 0; k < kDirectSlots; ++k) {\n"
         "            if (directSlots[k].surface == surface && directSlots[k].memory == memory) {\n"
         "                const bool match = !&qvanise_ubwc_companion_matches ||\n"
         "                    qvanise_ubwc_companion_matches(padSlotIosPa0[k], padSlotCompMem[k], padSlotUbwc[k].active);\n"
         "                if (match) { directSlots[k].used = directClock; return int(k); }\n"
         "                directSlots[k].used = 0;\n"
         "            }\n"
         "        }"),
        ("if(int(k)==shownSlot || int(k)==pendingSlot)continue;", "if(padSlotPinned(int(k)))continue;"),
        ("directPages=static_cast<uint64_t *>(IOMallocData(8192*sizeof(uint64_t)));",
         "directPages=static_cast<uint64_t *>(IOMallocData(16384*sizeof(uint64_t)));"),
        ("IOFreeData(directPages,8192*sizeof(uint64_t));",
         "IOFreeData(directPages,16384*sizeof(uint64_t));"),
        ("if(memory->getLength()>8192ull*4096 || memory->prepare()!=kIOReturnSuccess){native_legacy_direct[2]=native_legacy_direct[2]+1;return -1;}",
         "if (memory->getLength() > 16384ull * 4096 || memory->prepare() != kIOReturnSuccess) {\n"
         "            native_legacy_direct[2] = native_legacy_direct[2] + 1; return -1;\n"
         "        }\n"
         "        IOByteCount iosSeg0Len = 0;\n"
         "        const uint64_t iosPa0 = memory->getPhysicalSegment(0, &iosSeg0Len, kIOMemoryMapperNone);\n"
         "        IOMemoryDescriptor *compMem = nullptr;\n"
         "        PadUbwcScanInfo slotUbwc{};\n"
         "        if (iosPa0 && &qvanise_retain_ubwc_companion &&\n"
         "            qvanise_retain_ubwc_companion(iosPa0, &compMem, &slotUbwc.totalBytes,\n"
         "                &slotUbwc.pixelOffset, &slotUbwc.pixelPitch, &slotUbwc.flagPitch)) {\n"
         "            if (compMem) {\n"
         "                if (compMem->getLength() <= 16384ull * 4096 && compMem->getLength() >= uint64_t(slotUbwc.totalBytes)) {\n"
         "                    slotUbwc.active = true;\n"
         "                } else { compMem->complete(); OSSafeReleaseNULL(compMem); memory->complete(); return -2; }\n"
         "            } else if (memory->getLength() >= uint64_t(slotUbwc.totalBytes)) { slotUbwc.active = true; }\n"
         "            else { memory->complete(); return -2; }\n"
         "        } else if (iosPa0 && &qvanise_query_ubwc_surface && qvanise_query_ubwc_surface(iosPa0, nullptr, nullptr, nullptr, nullptr)) {\n"
         "            memory->complete(); return -2;\n"
         "        }\n"
         "        IOMemoryDescriptor *scanMem = compMem ? compMem : memory;\n"
         "        if (compMem) memory->complete();"),
        ("for(IOByteCount offset=0;offset<memory->getLength() && ok;) {\n            IOByteCount length=0;\n            const addr64_t pa=memory->getPhysicalSegment(offset,&length,kIOMemoryMapperNone);\n            if(!pa || (pa&0xfff) || !length){ok=false;break;}\n            for(IOByteCount at=0;at<length && offset+at<memory->getLength();at+=4096)directPages[count++]=pa+at;\n            offset+=length;\n        }",
         "for (IOByteCount offset = 0; offset < scanMem->getLength() && ok;) {\n"
         "            IOByteCount length = 0;\n"
         "            const addr64_t pa = scanMem->getPhysicalSegment(offset, &length, kIOMemoryMapperNone);\n"
         "            if (!pa || (pa & 0xfff) || !length || (length < scanMem->getLength() - offset && (length & 0xfff))) { ok = false; break; }\n"
         "            for (IOByteCount at = 0; at < length && offset + at < scanMem->getLength(); at += 4096) directPages[count++] = pa + at;\n"
         "            offset += length;\n"
         "        }"),
        ("if(!iova){memory->complete();native_legacy_direct[2]=native_legacy_direct[2]+1;return -1;}",
         "if(!iova){if(compMem){compMem->complete();OSSafeReleaseNULL(compMem);}else memory->complete();native_legacy_direct[2]=native_legacy_direct[2]+1;return slotUbwc.active ? -2 : -1;}"),
        ("slot.memory->complete();OSSafeReleaseNULL(slot.memory);OSSafeReleaseNULL(slot.surface);",
         "if (!native_ufs_dpu_map(unsigned(pick),nullptr,0)) return -1;\n"
         "            padSlotUncached[pick] = false; padSlotUbwc[pick] = {}; padSlotIosPa0[pick] = 0;\n"
         "            if (&qvanise_set_dpu_scanout_slot) qvanise_set_dpu_scanout_slot(unsigned(pick), 0);\n"
         "            if (padSlotCompMem[pick]) { padSlotCompMem[pick]->complete(); OSSafeReleaseNULL(padSlotCompMem[pick]); }\n"
         "            else { slot.memory->complete(); }\n"
         "            OSSafeReleaseNULL(slot.memory);OSSafeReleaseNULL(slot.surface);"),
        ("slot={surface,memory,iova,directClock,directPages[0]};",
         "slot={surface,memory,iova,directClock,directPages[0]};\n"
         "        padSlotCompMem[pick] = compMem; padSlotUbwc[pick] = slotUbwc; padSlotIosPa0[pick] = iosPa0;\n"
         "        padSlotMid[pick] = directPages[count / 2]; padSlotLast[pick] = directPages[count - 1]; padSlotPages[pick] = count;\n"
         "        padSlotMapping[pick] = __atomic_add_fetch(&padMappingSerial,1ull,__ATOMIC_RELAXED);\n"
         "        if (&qvanise_set_dpu_scanout_slot) qvanise_set_dpu_scanout_slot(unsigned(pick), iosPa0);\n"
         "        padSlotUncached[pick] = &qvanise_pages_uncached && qvanise_pages_uncached(directPages, count);"),
        ("    void startDirect() {", flip + "\n    void startDirect() {"),
        ("        if(!request || !isValidated(request)){stat(4);return;}",
         "        if(!request){stat(4);padUpdateLiveDiag(4u);return;}\n"
         "        if(!isValidated(request) && !padAdoptUnvalidatedSwap(request)){ stat(4); finishTransfer(request, true); return; }\n"
         "        if (padBlanked || !padDisplayBusLive()) { if (fenceFor == request) padForgetSwapFence(request); native_legacy_transfer_observed(kIOReturnSuccess, request, 0); finishTransfer(request, true); return; }\n"
         "        const bool retryFence = padReady && fenceFor == request && fenceSince;\n"
         "        if (padWbArmed) { padWbDeferredKick = true; return; }\n"
         "        if (!retryFence && padPresentNotDue(request)) { return; }\n"
         "        if (retryFence && !gpuWrote(request)) { transferred = true; return; }"),
        ("        if(!gpuBypass) {\n            if(!native_legacy_prepare_scanout())",
         "        if (!retryFence && padInitialize() && !gpuWrote(request)) { transferred = true; return; }\n"
         "        if(!gpuBypass) {\n            if(!native_legacy_prepare_scanout())"),
        ("            fenceSlow=true;\n        }",
         "            fenceSlow=true;\n        }\n"
         "        if(ns>=3000000000ull) { padForgetSwapFence(request); return true; }"),
        ("        fenceTimer->setTimeoutUS(200);",
         "        padWaitForGpu(request, fenceCaptured, fenceTarget);"),
        ("    void fenceTick() {transferred=false;kickSwapQueue();}",
         "    void fenceTick() {\n"
         "        if (padPending) return;\n"
         "        if (!fenceFor || !fenceSince || !isValidated(fenceFor) || pendingSwapRequest() != fenceFor) {\n"
         "            padDeferredFence = nullptr; padReleaseReservations(); padEndGpuWait();\n"
         "            fenceFor = nullptr; fenceSince = 0; fenceCaptured = false; fenceSlow = false;\n"
         "            if (!gpuRequest && !latchRequest) { transferred = false; kickSwapQueue(); }\n"
         "            return;\n"
         "        }\n"
         "        transferred=false; kickSwapQueue();\n"
         "    }"),
        ("        const bool known=&native_adreno_fences_detail?native_adreno_fences_detail(&submitted,&retired,detail):\n"
         "            (&native_adreno_fences && native_adreno_fences(&submitted,&retired));",
         "        const int hardware = padQuerySwapFences(request,&submitted,&retired);\n"
         "        if (hardware < 0) { padForgetSwapFence(request); return true; }\n"
         "        const bool known = hardware == 1;"),
        ("        if(known && int32_t(retired-fenceTarget)>=0) {",
         "        if(known && int32_t(retired-fenceTarget)>=0) {\n            padMarkReadyFence(request);\n            if (fenceSince) padEndGpuWait();"),
        ("const OriginalLegacySwapRequest *validated[8]={};", "const OriginalLegacySwapRequest *validated[32];"),
        ("    bool isValidated(const OriginalLegacySwapRequest *request) const {\n"
         "        if(!request)return false;\n"
         "        for(auto entry: validated)if(entry==request)return true;\n"
         "        return false;\n"
         "    }",
         "    bool isValidated(const OriginalLegacySwapRequest *request) const {\n"
         "        if(!request)return false; bool found=false;\n"
         "        const IOInterruptState st=padValLock();\n"
         "        for(unsigned i=0;i<32;++i)if(validated[i]==request){found=true;break;}\n"
         "        padValUnlock(st); return found;\n"
         "    }"),
        ("void removeValidated(const OriginalLegacySwapRequest *request) {for(unsigned i=0;i<8;++i)if(validated[i]==request){validated[i]=nullptr;validatedAt[i]=0;traceRequestIds[i]=0;}}",
         "void removeValidated(const OriginalLegacySwapRequest *request) {const IOInterruptState st=padValLock();padForgetValidatedPlan(request);for(unsigned i=0;i<32;++i)if(validated[i]==request){validated[i]=nullptr;validatedAt[i]=0;traceRequestIds[i]=0;}padValUnlock(st);padForgetSwapFence(request);}"),
        ("uint64_t traceRequestIds[8];", "uint64_t traceRequestIds[32];"),
        ("uint64_t traceId(const OriginalLegacySwapRequest *r) {for(unsigned i=0;i<8;++i)if(validated[i]==r){if(!traceRequestIds[i])traceRequestIds[i]=++traceNextRequest;return traceRequestIds[i];}return 0;}",
         "uint64_t traceId(const OriginalLegacySwapRequest *r) {uint64_t id=0;const IOInterruptState st=padValLock();for(unsigned i=0;i<32;++i)if(validated[i]==r){if(!traceRequestIds[i])traceRequestIds[i]=++traceNextRequest;id=traceRequestIds[i];break;}padValUnlock(st);return id;}"),
        ("uint64_t validatedAt[8];", "uint64_t validatedAt[32];"),
        ("for(unsigned i=0;i<8;++i)if(validated[i]==request && validatedAt[i])return nowUs()-validatedAt[i];",
         "uint64_t age=0;const IOInterruptState st=padValLock();for(unsigned i=0;i<32;++i)if(validated[i]==request && validatedAt[i]){age=nowUs()-validatedAt[i];break;}padValUnlock(st);if(age)return age;"),
        ("    void addValidated(const OriginalLegacySwapRequest *request) {\n"
         "        if(isValidated(request))return;\n"
         "        for(unsigned i=0;i<8;++i)if(!validated[i]){validated[i]=request;validatedAt[i]=nowUs();return;}\n"
         "        validated[0]=request;validatedAt[0]=nowUs();\n"
         "    }",
         "    void addValidated(const OriginalLegacySwapRequest *request) {\n"
         "        const OriginalLegacySwapRequest *evicted=nullptr;\n"
         "        const IOInterruptState st=padValLock();\n"
         "        for(unsigned i=0;i<32;++i)if(validated[i]==request){validatedAt[i]=nowUs();padValUnlock(st);return;}\n"
         "        for(unsigned i=0;i<32;++i)if(!validated[i]){validated[i]=request;validatedAt[i]=nowUs();traceRequestIds[i]=0;padValUnlock(st);return;}\n"
         "        const unsigned ev=padPickValidatedEvictSlotLocked();\n"
         "        evicted=validated[ev];padForgetValidatedPlan(evicted);\n"
         "        validated[ev]=request;validatedAt[ev]=nowUs();traceRequestIds[ev]=0;\n"
         "        padValUnlock(st);\n"
         "        if(evicted)padForgetSwapFence(evicted);\n"
         "    }"),
        ("        if(fenceFor!=request) {\n            fenceFor=request;",
         "        if(fenceFor!=request) {\n            padForgetSwapFence(fenceFor);\n            fenceFor=request;"),
        ("        if(transferred){stat(2);return;}",
         "        if(transferred && !padPending && !gpuRequest && !latchRequest && !fenceSince) { ++padDpuDiag.staleTransRescued; transferred = false; }\n"
         "        if(transferred || padPending){stat(2);return;}"),
        ("        if(!activateOnlyPendingSwap(request))return false;",
         "        if (padActiveRequest == request) { if (padFamilyCurrent() != request) return false; padActiveRequest = nullptr; } else if (!activateOnlyPendingSwap(request)) return false;"),
        ("        if(!retireSwap(request,force))return;",
         "        if(!retireSwap(request,force)) { ++padDpuDiag.retireFailCount; if (!padPending && !gpuRequest && !latchRequest && !fenceSince) { transferred = false; kickSwapQueue(); } return; }\n"
         "        if (validatedCount() > 8u) padPruneStaleValidated();"),
        ("IOMemoryMap *source=memory->map(kIOMapAnywhere|kIOMapReadOnly|kIOMapCopybackCache);",
         "const bool dpuReady = padInitialize();\n"
         "        const bool directCandidate = dpuReady && padUseSlots &&\n"
         "            nativeDirectRgb(native_legacy_surface_format(surface), native_legacy_surface_planes(surface)) &&\n"
         "            !padBlanked && sourceStride <= 0xffff && !(sourceStride & 3) && sourceStride * height <= UINT32_MAX;\n"
         "        const uint64_t mappingStart = nowUs();\n"
         "        IOMemoryMap *source=padMapSource(memory, directCandidate);"),
        ("        flush_dcache64((addr64_t)source->getVirtualAddress(),(unsigned)source->getLength(),false);",
         "        qvanise_source_views[2] = static_cast<uint32_t>(nowUs() - mappingStart);"),
        ("                valid=native_legacy_gop_mapping_observed(this,bootMapping,width,height);",
         "                padSelectRefresh();\n                padReserveTail();\n                valid=native_legacy_gop_mapping_observed(this,bootMapping,width,height);"),
        ("            directToBoot();\n            if(!native_legacy_fill_pixels",
         blank_copy + "\n            directToBoot();\n            if(!native_legacy_fill_pixels"),
        ("        if(half) {\n            if(!native_legacy_prepare_scanout())",
         surface_copy + "\n        if(half) {\n            if(!native_legacy_prepare_scanout())"),
        ("    bool startDisplay(IOService *provider) {",
         "    bool startDisplay(IOService *provider) {\n        if(!padPreparePlans()) return false;"),
        ("void free() override {stopVsync();", "void free() override {padStop();stopVsync();padFreePlans();"),
        ("void stop(IOService *provider) override {\n", "void stop(IOService *provider) override {\n        padStop();\n"),
    ):
        if display_source.count(anchor) != 1:
            raise SystemExit(f"Scanout anchor mismatch: {anchor!r}")
        display_source = display_source.replace(anchor, replacement, 1)

    display_source = (
        '#define QVANISE_DIRECT_GOP 1\n#include <stdint.h>\n#include <kern/thread_call.h>\n'
        '#include <libkern/c++/OSSerialize.h>\n'
        '#define PAD_DPU_COMMIT_ACTIVE 1\n'
        '#define PAD_BACKLIGHT_PM 1\n'
        'extern "C" bool qvanise_backlight_power(bool);\n'
        '#define PAD_DPU_FENCE_GATE 1\n'
        'extern "C" int qvanise_panel_active_hz;\nextern "C" int qvanise_panel_auto_hz;\nextern "C" int qvanise_panel_auto_min_hz;\n'
        'extern "C" uint32_t qvanise_flip_stats[5], qvanise_pack_workers[2], qvanise_panel_mode[4];\n'
        'extern "C" int qvanise_frame_fences(uint32_t *, uint32_t *);\n'
        'extern "C" uint32_t qvanise_source_views[4];\n'
        'extern "C" void qvanise_clean_scanout(uintptr_t, unsigned);\n'
        'extern "C" int qvanise_dpu_shared_clean, qvanise_dpu_skip_gpu_clean;\n'
        'extern "C" bool qvanise_consume_gpu_cleaned_import(uint64_t, size_t) __attribute__((weak_import));\n'
        'extern "C" bool qvanise_pages_uncached(const uint64_t *, unsigned) __attribute__((weak_import));\n'
        'extern "C" uint64_t qvanise_clean_frames[2], qvanise_clean_ns[2], qvanise_clean_worker_chunks, qvanise_clean_total_chunks, qvanise_clean_skipped_gpu, qvanise_clean_skipped_uncached, qvanise_direct_page_attr;\n'
        'extern "C" uint32_t qvanise_scanout_clean_frames[3];\n'
        'extern "C" uint32_t qvanise_direct_latches, qvanise_display_cadence[11];\n'
        'extern "C" uint64_t qvanise_present_us[2];\n'
        'extern "C" uint32_t qvanise_dpu_interrupts[5];\n'
        'extern "C" uint32_t qvanise_dpu_detach_stats[52];\n'
        'extern "C" int qvanise_dpu_ubwc_scanout;\n'
        'extern "C" uint32_t qvanise_dpu_ubwc_flips;\n'
        'extern "C" bool qvanise_query_ubwc_surface(uint64_t, uint32_t *, uint32_t *, uint32_t *, uint32_t *) __attribute__((weak_import));\n'
        'class IOMemoryDescriptor;\n'
        'extern "C" bool qvanise_retain_ubwc_companion(uint64_t, IOMemoryDescriptor **, uint32_t *, uint32_t *, uint32_t *, uint32_t *) __attribute__((weak_import));\n'
        'extern "C" bool qvanise_ubwc_companion_matches(uint64_t, const IOMemoryDescriptor *, bool) __attribute__((weak_import));\n'
        'extern "C" void qvanise_set_dpu_scanout_slot(unsigned, uint64_t) __attribute__((weak_import));\n'
        'extern "C" void qvanise_display_fence_wait();\n'
        'extern "C" void qvanise_scanout_latched(const uintptr_t *, unsigned, uintptr_t);\n'
        'extern "C" unsigned qvanise_display_queue_events[3];\n'
        'extern "C" void vc_progress_set(int enable, unsigned vc_delay);\n'
        'extern "C" void qvanise_note_gop_power_on(void *);\n'
        'extern "C" void qvanise_note_gop_power_request(unsigned long);\n'
        'extern "C" void qvanise_gop_set_asleep(bool);\n'
        'typedef int (*QvaniseGopPowerFn)(void *, unsigned long);\n'
        'extern "C" void qvanise_register_gop_power_fn(QvaniseGopPowerFn);\n'
        + display_source
    )

    # Also update write-combine GOP mapping
    mapping = "provider->mapDeviceMemoryWithIndex(0,kIOMapInhibitCache)"
    assert display_source.count(mapping) == 1
    display_source = display_source.replace(mapping, mapping.replace("Inhibit", "WriteCombine"), 1)

    display_out = TREE / "build/native-legacy-display"
    display_out.mkdir(parents=True, exist_ok=True)
    subprocess.run([sys.executable, PAD / "scripts/prepare_pad_dpu.py", display_out / "PadDpuPanelData.h"], check=True)
    display_view = display_out / "NativeLegacyDisplay.cpp"
    display_view.write_text(display_source)

    compile_recipe = TREE / "scripts/build-arm-driver.py"
    compile_source = compile_recipe.read_text()
    source_line = "source = ROOT / 'drivers' / directory / filename"
    assert compile_source.count(source_line) == 1
    board_compile = TREE / "scripts/build-pad-legacy-display-component.py"
    board_compile.write_text(compile_source.replace(source_line, f"source = Path({str(display_view)!r})"))
    compile_call = "ROOT / 'scripts/build-arm-driver.py', 'NativeLegacyDisplay'"
    assert source.count(compile_call) == 1
    source = source.replace(compile_call, f"ROOT / 'scripts/{board_compile.name}', 'NativeLegacyDisplay'")
    original = "llvm = Path(run(['brew', '--prefix', 'llvm'], text=True).strip()) / 'bin'"
    assert source.count(original) == 1
    source = source.replace(original, "llvm = Path('/usr/lib/llvm-21/bin')")
    abi_line = "ABI_PATH = Path(__file__).resolve().with_name(f'legacy-display-{BUILD}.json')"
    assert source.count(abi_line) == 1
    source = source.replace(abi_line, "ABI_PATH = display_abi_path")

    trace_headers = Path(os.environ.get("UNIXNU_PAD_ADRENO_SOURCE", PAD / "sources/UniXNU/drivers/Adreno740"))
    previous = os.environ.get("CPLUS_INCLUDE_PATH")
    include_paths = [str(driver_dir), str(trace_headers), str(PAD / "package")]
    if previous:
        include_paths.append(previous)
    os.environ["CPLUS_INCLUDE_PATH"] = os.pathsep.join(include_paths)

    namespace = dict(__file__=str(TREE / "scripts/build_ipados27_display.py"), __name__="pad_display_recipe",
                     display_abi_path=display_abi_path)
    provider_objects = []
    try:
        exec(compile(source, str(reference), "exec"), namespace)
        shared_power = UPSTREAM_QVANISE / "package"

        # Core QVANISE SM8650 hardware providers
        def comp_cpp(src_path, out_name, extra=()):
            obj = namespace["OUT"] / out_name
            namespace["compile_cpp"](src_path, obj, extra)
            return obj

        def comp_cpp_late(src_path, stem, extra=()):
            obj = comp_cpp(src_path, f"{stem}.o", extra)
            late = namespace["OUT"] / f"{stem}.late.o"
            subprocess.run(["llvm-objcopy", "--remove-section=__DATA,__mod_init_func",
                            f"--globalize-symbol=__GLOBAL__sub_I_{src_path.name}", obj, late], check=True)
            return late

        def comp_c(src_path, out_name):
            obj = namespace["OUT"] / out_name
            namespace["compile_c"](src_path, obj)
            return obj

        provider_objects.append(comp_cpp(PAD / "package/PadPowerButton.cpp", "PadPowerButton.o", ("-I", str(shared_power))))
        clock = json.loads((PAD / "evidence/qvanise-clock-calibration.json").read_text())
        provider_objects.append(comp_cpp(PAD / "package/PadBoardClock.cpp", "PadBoardClock.o", (
            "-I", str(shared_power), f"-DPAD_RTC_REFERENCE={clock['reference_counter']}u", f"-DPAD_RTC_OFFSET={clock['epoch_offset']}u")))
        provider_objects.append(comp_cpp(PAD / "package/PadRpmhVote.cpp", "PadRpmhVote.o", ("-I", str(PAD / "package"), "-I", str(shared_power))))
        provider_objects.append(comp_cpp(PAD / "package/PadCpuFreq.cpp", "PadCpuFreq.o", ("-I", str(shared_power))))

        # PadCpuIdle: replace 3 unsigned __int128 divisions with overflow-free 64-bit arithmetic (avoids __udivti3)
        idle_src = (PAD / "package/PadCpuIdle.cpp").read_text()
        for old_i128, new_i64 in (
            (
                "(static_cast<unsigned __int128>(waitNs) * gCntFreq) / 1000000000ULL",
                "(waitNs / 1000000000ULL) * gCntFreq + ((waitNs % 1000000000ULL) * gCntFreq) / 1000000000ULL",
            ),
            (
                "(static_cast<unsigned __int128>(clampedNs) * gCntFreq) / 1000000000ULL",
                "(clampedNs / 1000000000ULL) * gCntFreq + ((clampedNs % 1000000000ULL) * gCntFreq) / 1000000000ULL",
            ),
            (
                "(static_cast<unsigned __int128>(kMinResidencyNs[c]) * freq) / 1000000000ULL",
                "(kMinResidencyNs[c] / 1000000000ULL) * freq + ((kMinResidencyNs[c] % 1000000000ULL) * freq) / 1000000000ULL",
            ),
        ):
            assert idle_src.count(old_i128) == 1
            idle_src = idle_src.replace(old_i128, new_i64, 1)
        idle_view = namespace["OUT"] / "PadCpuIdle27.cpp"
        idle_view.write_text(idle_src)
        provider_objects.append(comp_cpp(idle_view, "PadCpuIdle.o"))

        provider_objects.append(comp_cpp(PAD / "package/PadSleep.cpp", "PadSleep.o"))
        provider_objects.append(comp_cpp(PAD / "package/PadThermal.cpp", "PadThermal.o"))
        provider_objects.append(comp_cpp_late(PAD / "package/PadThermalLevel.cpp", "PadThermalLevel"))
        provider_objects.append(comp_c(shared_power / "GeniI2c.c", "GeniI2c.o"))

        # Audio: 6x AW88261 speakers + AudioReach ADSP + dual mic + USB-C analog headset + DP audio
        provider_objects.append(comp_c(PAD / "package/PadAudioReach.c", "PadAudioReach.o"))
        provider_objects.append(comp_c(PAD / "package/PadAw882xx.c", "PadAw882xx.o"))
        provider_objects.append(comp_c(PAD / "package/PadAudioDsp.c", "PadAudioDsp.o"))
        audio_svc_src = (PAD / "package/PadAudioService.cpp").read_text()
        old_grant = 'setProperty("NativeSandboxGrantProcess",\n                    "coreaudiod,com.apple.audio.DriverHelper,com.apple.audio.Core-Audio-Driver-Service.helper");'
        new_grant = 'setProperty("NativeSandboxGrantProcess",\n                    "audiomxd,mediaserverd,coreaudiod");'
        assert audio_svc_src.count(old_grant) == 1
        audio_svc_view = namespace["OUT"] / "PadAudioService.cpp"
        audio_svc_view.write_text(audio_svc_src.replace(old_grant, new_grant, 1))
        provider_objects.append(comp_cpp_late(audio_svc_view, "PadAudioService", ("-I", str(PAD / "package"), "-I", str(shared_power))))
        # Patch PadAudio.cpp for native 16 KiB pages: IOBufferMemoryDescriptor(4096, 4096) can land
        # at a +0x1000/+0x2000/+0x3000 sub-page offset so IOConnectMapMemory64 in 16 KiB userspace
        # maps page offset 0 instead of QvaniseAudioControl (c->magic == 0). Use 16384 alignment/size.
        audio_src = (PAD / "package/PadAudio.cpp").read_text()
        old_ctrl = "IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, shared, 4096, 4096)"
        new_ctrl = "IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, shared, 16384, 16384)"
        assert audio_src.count(old_ctrl) == 1
        audio_src = audio_src.replace(old_ctrl, new_ctrl, 1)
        audio_src = audio_src.replace(", 4096), OSNoRetain);", ", 16384), OSNoRetain);")
        audio_view = namespace["OUT"] / "PadAudio27.cpp"
        audio_view.write_text(audio_src)
        provider_objects.append(comp_cpp(audio_view, "PadAudio.o", ("-I", str(PAD / "package"), "-I", str(shared_power))))

        # Camera (SM8650 CCI/CSIPHY/IFE front 8MP SC820CS + rear 13MP SC1320CS)
        provider_objects.append(comp_cpp(PAD / "package/PadCamera.cpp", "PadCamera.o", ("-I", str(PAD / "package"), "-I", str(shared_power))))

        provider_objects.append(comp_cpp(PAD / "package/PadBacklight.cpp", "PadBacklight.o", ("-I", str(shared_power))))
        provider_objects.append(comp_cpp_late(PAD / "package/PadBacklightService.cpp", "PadBacklightService", ("-I", str(shared_power))))
        provider_objects.append(comp_cpp(PAD / "package/PadChargerLink.cpp", "PadChargerLink.o", ("-I", str(shared_power))))
        provider_objects.append(comp_cpp(PAD / "package/PadPmicGlink.cpp", "PadPmicGlink.o", ("-I", str(shared_power))))
        provider_objects.append(comp_cpp(PAD / "package/PadSc8547.cpp", "PadSc8547.o", ("-I", str(PAD / "package"), "-I", str(shared_power))))
        provider_objects.append(comp_cpp(PAD / "package/PadPencilCharger.cpp", "PadPencilCharger.o", ("-I", str(PAD / "package"), "-I", str(shared_power))))
        provider_objects.append(comp_cpp(PAD / "package/PadSensors.cpp", "PadSensors.o", ("-I", str(PAD / "package"), "-I", str(shared_power))))
        provider_objects.append(comp_cpp(PAD / "package/PadFastRpc.cpp", "PadFastRpc.o", ("-I", str(PAD / "package"), "-I", str(shared_power))))
        provider_objects.append(comp_cpp(PAD / "package/PadHaptics.cpp", "PadHaptics.o", ("-I", str(PAD / "package"), "-I", str(shared_power))))
        provider_objects.append(comp_cpp(PAD / "package/PadDpuPower.cpp", "PadDpuPower.o", ("-I", str(display_out), "-I", str(PAD / "package"), "-I", str(shared_power))))
        provider_objects.append(comp_cpp(PAD / "package/PadDp.cpp", "PadDp.o", ("-I", str(PAD / "package"), "-I", str(shared_power))))
        provider_objects.append(comp_cpp_late(PAD / "package/PadBattery.cpp", "PadBattery"))
        for stem in ("QcomSmem", "QcomSmp2p", "QcomGlink", "QvaniseGpr"):
            provider_objects.append(comp_c(shared_power / f"{stem}.c", f"{stem}.o"))

        # Bluetooth 5.4 (WCN7850 QcaBluetooth + PadBluetooth compiled in isolated TREE/build/qvanise-bluetooth)
        if os.environ.get("UNIXNU_PAD_BLUETOOTH") == "1":
            sys.path.insert(0, str(PAD / "scripts"))
            from build_pad_bluetooth import firmware_properties as bt_firmware_properties
            bt_comp = PAD / "sources/UniXNU-qvanise/drivers/QcaBluetooth"
            bt_linux = PAD / "out/bluetooth-wcn7850/linux"
            bt_out = TREE / "build/qvanise-bluetooth"
            bt_out.mkdir(parents=True, exist_ok=True)
            bsd_cmd = TREE / "build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/bsd/DEVELOPMENT/kern_exec.o.json"
            bsd_entry = json.loads("[" + bsd_cmd.read_text().strip().rstrip(",") + "]")[0]
            bsd_flags = bsd_entry["arguments"]
            # iPadOS 27 uses the UART.SK kernel control frontend (qbt_transport.c), NOT macOS /dev/cu.BLTH (qbt_tty.c).
            for bt_src in (bt_comp / "src/qbt_core.c", bt_comp / "src/qbt_linux.c", bt_comp / "src/qbt_transport.c", bt_linux / "btqca.c"):
                bt_obj = bt_out / (bt_src.stem + ".o")
                cc = bsd_flags.copy()
                cc[cc.index("-xc") + 1] = str(bt_src)
                cc[cc.index("-o") + 1] = str(bt_obj)
                for opt, pth in (("-MF", bt_obj.with_suffix(".d")), ("-MJ", bt_obj.with_suffix(".compile.json"))):
                    if opt in cc:
                        cc[cc.index(opt) + 1] = str(pth)
                cc.extend("-I" + str(p) for p in (bt_comp / "include", bt_comp / "src", bt_comp / "shim", bt_linux))
                cc.append("-Wno-sign-compare")
                subprocess.run(cc, cwd=bsd_entry["directory"], check=True)
                provider_objects.append(bt_obj)
            fw_rows = []
            for fw_name, (prop_name, blob) in bt_firmware_properties().items():
                digest_bytes = ", ".join(f"0x{b:02x}" for b in hashlib.sha256(blob).digest())
                fw_rows.append(f'{{"qca/{fw_name}", "{prop_name}", {len(blob)}, {{{digest_bytes}}}}},')
            (bt_out / "PadBluetoothFirmware.inc").write_text("\n".join(fw_rows) + "\n")
            provider_objects.append(comp_cpp(
                PAD / "package/PadBluetooth.cpp", "PadBluetooth.o",
                ("-I", str(bt_comp / "include"), "-I", str(bt_comp / "src"), "-I", str(bt_out)),
            ))

        # IRIS33 Hardware Video Codec (QcomIris + VtHost + VtParavirt)
        if os.environ.get("UNIXNU_PAD_IRIS33") == "1":
            sys.path.insert(0, str(PAD / "scripts"))
            from build_pad_iris_video import board_objects as iris_video_objects
            provider_objects.extend(iris_video_objects(TREE, namespace))

        # AppleKeyStoreState (pure-integer software keybag + iPadOS 27 selectors)
        ks_pkg = PAD / "package/keystore"
        ks_dir = TREE / "build/apple-key-store-state"
        ks_dir.mkdir(parents=True, exist_ok=True)
        for hdr in ks_pkg.glob("*.h"):
            (ks_dir / hdr.name).write_bytes(hdr.read_bytes())
        provider_objects.append(comp_cpp(ks_pkg / "PadKeyStoreProbe.cpp", "KeyStoreProbe.o", ("-I", str(ks_dir))))
        ks_src = (ks_pkg / "NativeKeyStoreEvents.cpp").read_text()
        ks_src = '#include <stdint.h>\nextern "C" uint64_t qvanise_aks_stats[6];\n' + ks_src
        ks_view = ks_dir / "NativeKeyStoreEvents.cpp"
        ks_view.write_text(ks_src)
        ks_compile = TREE / "scripts/build-pad-keystore-component.py"
        ks_compile.write_text(compile_source.replace(source_line, f"source = Path({str(ks_view)!r})"))
        subprocess.run([sys.executable, ks_compile, "NativeKeyStoreEvents"], check=True)
        ks_late = ks_dir / "NativeKeyStoreEvents.late.o"
        subprocess.run(["llvm-objcopy", "--remove-section=__DATA,__mod_init_func",
                        "--globalize-symbol=__GLOBAL__sub_I_NativeKeyStoreEvents.cpp",
                        ks_dir / "NativeKeyStoreEvents.o", ks_late], check=True)
        provider_objects.append(ks_late)

        # Touch HID (IOHIDDevice bound strictly to hid-device-24A446.json)
        # Keep NativeHidInput's arm64e iPadOS 27 (24A446) edge::install() ENABLED so screen-edge swipes
        # (Home, Switcher, Control Center, Notification Center) carry kIOHIDDigitizerEventFromEdgeTip (0x800).
        object_readers = reference_source.index("def object_symbols(")
        object_end = reference_source.index("# The keyboard cover's HID device", object_readers)
        exec(compile(reference_source[object_readers:object_end], str(reference), "exec"), namespace)

        hid_path = UPSTREAM_QVANISE / f"scripts/hid-device-{build}.json"
        hid_fixture = json.loads(hid_path.read_text())
        hid_table = int(hid_fixture["vtable"], 16)
        hid_slots = [(int(t, 16), int(d, 16)) for t, d in hid_fixture["slots"]]
        for i, (t, d) in enumerate(hid_slots):
            if pointers.get(hid_table + i * 8) != (t, 1, 0, d, 1):
                raise SystemExit(f"IOHIDDevice 24A446 ABI mismatch at slot {i}")
        hid_out = TREE / "build/qvanise-touch-hid"
        hid_out.mkdir(parents=True, exist_ok=True)
        hid_src = (PAD / "sources/QvaniseHidInput/NativeHidInput.cpp").read_text()
        for before, after in (
            ("static const int32_t kEdgeX=48*65536/3048,kEdgeY=48*65536/2032;",
             "static const int32_t kEdgeX=48*65536/3000,kEdgeY=48*65536/2120;"),
            ("xs[i],30480", "xs[i],30000"),
            ("ys[i],20320", "ys[i],21200"),
            ('touchEnabled=PE_parse_boot_argn("qvanise-touch-hid",&touch,sizeof(touch)) && touch==1;',
             'touchEnabled=true; (void)touch;'),
            ("Offline touch digitizer", "QVANISE NT36532"),
            ("Offline HID input probe", "QVANISE NT36532"),
            ('setProperty("OfflineInputProbe",true);', ''),
            ("if(!self->down && !hasEventDriver(self,4)) {",
             "if(!self->down && !self->hasEventDriverCached()) {"),
        ):
            if hid_src.count(before) != 1:
                raise SystemExit(f"NativeHidInput.cpp anchor mismatch: {before!r}")
            hid_src = hid_src.replace(before, after, 1)
        digitizer_inc = (PAD / "package/PadTouchDigitizer.inc").read_text()
        uuid_helper = digitizer_inc[:digitizer_inc.index("\n// Report 3")]
        (hid_out / "NativeHidInput.cpp").write_text("\n".join((
            hid_src,
            uuid_helper,
            (PAD / "package/PadTouchPointer.inc").read_text(),
            (PAD / "package/PadPanelPen.inc").read_text(),
            (PAD / "package/PadAlsHid.inc").read_text(),
            (PAD / "package/PadPogoHid.inc").read_text(),
            'extern "C" void qvanise_sensor_hid_start(IOService *) {}',
            'extern "C" IOService *qvanise_touch_digitizer_allocate(void) { return native_hid_input_allocate(); }',
        )))
        hid_ref = (TREE / "refer/IOHIDFamily").resolve()
        hid_hdrs = hid_out / "include/IOKit"
        hid_hdrs.mkdir(parents=True, exist_ok=True)
        for nm, target_p in (("hid", hid_ref / "IOHIDFamily"), ("hidsystem", hid_ref / "IOHIDSystem/IOKit/hidsystem")):
            lnk = hid_hdrs / nm
            if not lnk.exists():
                lnk.symlink_to(target_p, target_is_directory=True)
        sdk_hdrs = PAD / ".cache/pad-metal-linux/sdk-extract/Library/Developer/CommandLineTools/SDKs/MacOSX27.2.sdk/System/Library/Frameworks/Kernel.framework/Versions/A/Headers"
        namespace["compile_cpp"](
            hid_out / "NativeHidInput.cpp", hid_out / "NativeHidInput.o",
            ("-DNATIVE_HID_SOURCE_API=1", "-I", str(PAD / "package"), "-I", str(hid_hdrs.parent), "-idirafter", str(sdk_hdrs)),
        )
        ns = namespace.copy()
        ns.update(SRC=hid_out, OUT=hid_out, hid_abi=hid_fixture, hid_slots=hid_slots,
                  hid_pure={i for i, (t, _) in enumerate(hid_slots) if t == namespace["PURE_TARGET"]})
        start_h = reference_source.index("hid_bindings = ")
        end_h = reference_source.index("# The keyboard probe registers", start_h)
        recipe_h = reference_source[start_h:end_h]
        objects_h = "(SRC / 'NativeHidInput.o', KEYBOARD_DIR / 'KeyboardCover.o')"
        assert recipe_h.count(objects_h) == 1
        exec(compile(recipe_h.replace(objects_h, "(SRC / 'NativeHidInput.o',)"), str(reference), "exec"), ns)

        # Adapt PadTouchHid.cpp for iPadOS 27:
        # 1. Remove macOS-only IOHIDEventService 0xc8 size check.
        # 2. Publish Built-In=true, DisplayIntegrated=true, PrimaryUsagePage=0x0d, PrimaryUsage=4
        #    onto BOTH IOHIDEventDriver (AppleUserHIDEventService) and its parent IOHIDInterface
        #    via a 2 ms digitizerPairGuard thread + 1 s live checkpoint so backboardd's
        #    BKHIDDirectTouchEventProcessor accepts every multitouch report.
        # 3. Pulse Consumer Menu (Home) at t=75s & t=110s after SpringBoard starts for Lock Screen unlock.
        # 4. Report native_touch_edge_install[] & native_touch_edge_stats[] in qvanise_digitizer_report().
        touch_hid_src = (PAD / "package/PadTouchHid.cpp").read_text()
        es_check = """    auto esName = OSSymbol::withCString("IOHIDEventService");
    const auto *esParent = esName ? OSMetaClass::getMetaClassWithName(esName) : nullptr;
    OSSafeReleaseNULL(esName);
    if (!esParent || esParent->getClassSize() != 0xc8) return nullptr;"""
        assert touch_hid_src.count(es_check) == 1
        touch_hid_src = touch_hid_src.replace(es_check, "", 1)

        old_req = 'extern "C" bool native_hid_input_requested() { return false; }'
        new_req = """#include <pexpert/pexpert.h>
#include <kern/thread.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSNumber.h>
extern "C" {
extern volatile uint32_t native_touch_edge_install[3];
extern volatile uint32_t native_touch_edge_stats[4];
}
extern "C" bool qvanise_desktop_processes_running(void) __attribute__((weak_import));
static IORegistryEntry *padFindEventDriver(IORegistryEntry *parent, unsigned depth)
{
    if (!depth || !parent) return nullptr;
    OSIterator *it = parent->getChildIterator(gIOServicePlane);
    if (!it) return nullptr;
    IORegistryEntry *found = nullptr;
    while (OSObject *child = it->getNextObject()) {
        auto *entry = OSDynamicCast(IORegistryEntry, child);
        if (!entry) continue;
        if (entry->metaCast("IOHIDEventDriver")) { found = entry; break; }
        if ((found = padFindEventDriver(entry, depth - 1))) break;
    }
    it->release();
    return found;
}
static bool padHasDigitizerPair(IORegistryEntry *driver)
{
    OSObject *pageVal = driver->copyProperty("PrimaryUsagePage");
    OSObject *usageVal = driver->copyProperty("PrimaryUsage");
    OSObject *biVal = driver->copyProperty("Built-In");
    auto *page = OSDynamicCast(OSNumber, pageVal);
    auto *usage = OSDynamicCast(OSNumber, usageVal);
    const bool ok = page && usage && biVal == kOSBooleanTrue &&
        page->unsigned32BitValue() == 0x0du && usage->unsigned32BitValue() == 4u;
    OSSafeReleaseNULL(biVal);
    OSSafeReleaseNULL(usageVal);
    OSSafeReleaseNULL(pageVal);
    return ok;
}
static void padPublishDigitizerProps(IORegistryEntry *driver)
{
    driver->setProperty("Built-In", kOSBooleanTrue);
    driver->setProperty("DisplayIntegrated", kOSBooleanTrue);
    driver->setProperty("PrimaryUsagePage", static_cast<unsigned long long>(0x0du), 32);
    driver->setProperty("PrimaryUsage", static_cast<unsigned long long>(4u), 32);
    if (IORegistryEntry *iface = driver->getParentEntry(gIOServicePlane)) {
        iface->setProperty("Built-In", kOSBooleanTrue);
        iface->setProperty("DisplayIntegrated", kOSBooleanTrue);
        iface->setProperty("PrimaryUsagePage", static_cast<unsigned long long>(0x0du), 32);
        iface->setProperty("PrimaryUsage", static_cast<unsigned long long>(4u), 32);
    }
}
static void padDigitizerPairGuard(void *context, wait_result_t)
{
    thread_set_thread_name(current_thread(), "caihong-hid-guard");
    auto *device = static_cast<IORegistryEntry *>(context);
    unsigned stopAt = 180000u;
    for (unsigned ms = 0; ms < stopAt; ms += 2u) {
        if (IORegistryEntry *driver = padFindEventDriver(device, 4)) {
            if (!padHasDigitizerPair(driver)) {
                padPublishDigitizerProps(driver);
                IOLog("QVANISE iPadOS27: digitizer usage pair (0x0d,4) + Built-In published at +%u ms\\n", ms);
            }
            IOService *svc = OSDynamicCast(IOService, driver);
            if (stopAt == 180000u && svc && (svc->getState() & kIOServiceRegisteredState) && ms + 10000u < stopAt)
                stopAt = ms + 10000u;
        }
        IOSleep(2);
    }
    thread_terminate(current_thread());
}
extern "C" bool native_hid_input_requested()
{
    static uint32_t pulses = 0;
    uint64_t absNow = 0, ns = 0;
    clock_get_uptime(&absNow);
    absolutetime_to_nanoseconds(absNow, &ns);
    const uint64_t sec = ns / 1000000000ULL;
    const bool ready = !qvanise_desktop_processes_running || qvanise_desktop_processes_running();
    if (!ready) return false;
    if (pulses == 0 && sec >= 75) {
        pulses = 1;
        IOLog("QVANISE iPadOS27: sending Home unlock pulse #1 at uptime=%llus\\n", (unsigned long long)sec);
        return true;
    }
    if (pulses == 1 && sec >= 110) {
        pulses = 2;
        IOLog("QVANISE iPadOS27: sending Home unlock pulse #2 at uptime=%llus\\n", (unsigned long long)sec);
        return true;
    }
    return false;
}"""
        assert touch_hid_src.count(old_req) == 1
        touch_hid_src = touch_hid_src.replace(old_req, new_req, 1)

        old_live = """extern "C" void native_hid_live_checkpoint(IOService *device)
{
    __atomic_store_n(&consumerClasses, hidChildren(device, 4), __ATOMIC_RELAXED);
    if (auto *pointer = __atomic_load_n(&pointerSource, __ATOMIC_ACQUIRE))
        __atomic_store_n(&pointerClasses, hidChildren(pointer, 4), __ATOMIC_RELAXED);
}"""
        new_live = """extern "C" void native_hid_live_checkpoint(IOService *device)
{
    __atomic_store_n(&consumerClasses, hidChildren(device, 4), __ATOMIC_RELAXED);
    if (IORegistryEntry *driver = padFindEventDriver(device, 4)) {
        if (!padHasDigitizerPair(driver)) padPublishDigitizerProps(driver);
    }
    if (auto *pointer = __atomic_load_n(&pointerSource, __ATOMIC_ACQUIRE))
        __atomic_store_n(&pointerClasses, hidChildren(pointer, 4), __ATOMIC_RELAXED);
}"""
        assert touch_hid_src.count(old_live) == 1
        touch_hid_src = touch_hid_src.replace(old_live, new_live, 1)

        old_hid_start = """        __atomic_store_n(&pointerSource, qvanise_pointer_start(provider), __ATOMIC_RELEASE);
        __atomic_store_n(&hidStage, 3u, __ATOMIC_RELEASE);"""
        new_hid_start = """        __atomic_store_n(&pointerSource, qvanise_pointer_start(provider), __ATOMIC_RELEASE);
        {
            thread_t guard = THREAD_NULL;
            if (kernel_thread_start(padDigitizerPairGuard, digitizer, &guard) == KERN_SUCCESS)
                thread_deallocate(guard);
        }
        __atomic_store_n(&hidStage, 3u, __ATOMIC_RELEASE);"""
        assert touch_hid_src.count(old_hid_start) == 1
        touch_hid_src = touch_hid_src.replace(old_hid_start, new_hid_start, 1)

        old_rep_tail = 'pen_reports=%u pen_errors=%u",'
        new_rep_tail = 'pen_reports=%u pen_errors=%u edge_inst=%u,%u,%u edge=%u,%u,%u,%u",'
        assert touch_hid_src.count(old_rep_tail) == 1
        touch_hid_src = touch_hid_src.replace(old_rep_tail, new_rep_tail, 1)
        old_rep_args = 'uptimeMs(&lastValidFrame), uptimeMs(&lastContact), uptimeMs(&lastPointerDown), uptimeMs(&lastPointerUp), penReports, penErrors);'
        new_rep_args = (
            'uptimeMs(&lastValidFrame), uptimeMs(&lastContact), uptimeMs(&lastPointerDown), uptimeMs(&lastPointerUp), penReports, penErrors,\n'
            '        native_touch_edge_install[0], native_touch_edge_install[1], native_touch_edge_install[2],\n'
            '        native_touch_edge_stats[0], native_touch_edge_stats[1], native_touch_edge_stats[2], native_touch_edge_stats[3]);'
        )
        assert touch_hid_src.count(old_rep_args) == 1
        touch_hid_src = touch_hid_src.replace(old_rep_args, new_rep_args, 1)

        (hid_out / "PadTouchHid27.cpp").write_text(touch_hid_src)
        touch_board_obj = hid_out / "PadTouchHid27.o"
        namespace["compile_cpp"](hid_out / "PadTouchHid27.cpp", touch_board_obj)
        provider_objects.extend([touch_board_obj, ns["hid_late"], hid_out / "hid-bindings.o", hid_out / "hid-addresses.o"])

        # USB-C Dual-Role Controller (SM8650 DWC3 AppleUSBXDCI + AppleUSBXHCI bound strictly to 24A446 ABI)
        sys.path.insert(0, str(PAD / "scripts"))
        usb_src = (PAD / "scripts/pad_usb_build.py").read_text()
        for old_u, new_u in (
            (
                'qvanise_scripts = device / "sources/UniXNU-qvanise/scripts"',
                f'qvanise_scripts = Path({str(UPSTREAM_QVANISE / "scripts")!r})',
            ),
            (
                'usb_names = {int(k): v for k, v in xdci_abi["macros"].items()}',
                'usb_names = ({int(k): v for k, v in xdci_abi["macros"].items()} if "macros" in xdci_abi else '
                '{179: "XDCI_KEEP_CONFIGURATIONS", 227: "XDCI_DESIRED_POWER", 267: "XDCI_TRANSPORT_ACTIVE", '
                '268: "XDCI_POWER_ON", 269: "XDCI_POWER_OFF", 270: "XDCI_PARAMETERS", '
                '275: "XDCI_CONTROLLER_RESET", 277: "XDCI_PERIODIC_USAGE", 278: "XDCI_PERIODIC_SET"})',
            ),
            (
                'xhci_names = {int(k): v for k, v in xhci_abi["macros"].items()}',
                'xhci_names = ({int(k): v for k, v in xhci_abi["macros"].items()} if "macros" in xhci_abi else '
                '{188: "XHCI_DESIRED_POWER", 315: "XHCI_READ64", 317: "XHCI_WRITE64"})',
            ),
        ):
            assert usb_src.count(old_u) == 1, f"pad_usb_build anchor mismatch: {old_u!r}"
            usb_src = usb_src.replace(old_u, new_u, 1)
        usb_ns = {}
        exec(compile(usb_src, str(PAD / "scripts/pad_usb_build.py"), "exec"), usb_ns)
        provider_objects.extend(usb_ns["build_pad_usb"](PAD, TREE, namespace, root, pointers))
    finally:
        if previous is None:
            os.environ.pop("CPLUS_INCLUDE_PATH", None)
        else:
            os.environ["CPLUS_INCLUDE_PATH"] = previous

    out = namespace["OUT"]
    subprocess.run([sys.executable, TREE / "scripts/build-arm-driver.py", "NativeGOPPresenter"], check=True)
    gop = TREE / "build/native-gop-presenter"
    subprocess.run(["llvm-objcopy", "--remove-section=__DATA,__mod_init_func",
                    "--globalize-symbol=__GLOBAL__sub_I_NativeGOPPresenter.cpp",
                    gop / "NativeGOPPresenter.o", gop / "NativeGOPPresenter.late.o"], check=True)
    archive = out / "libNativeLegacyDisplay.late.a"
    archive.parent.mkdir(parents=True, exist_ok=True)
    archive.unlink(missing_ok=True)
    objects = [out / name for name in ("NativeLegacyDisplay.late.o", "original-bindings.o", "original-addresses.o",
                                       "LegacyDisplayProbe.o", "LegacyDisplaySupport27.o")]
    objects.append(gop / "NativeGOPPresenter.late.o")
    objects.extend(provider_objects)

    # Provide strong stubs (no N_WEAK_DEF -> zero chained-fixup imports)
    # for optional macOS-only subsystems not linked in iPadOS 27
    stubs = out / "Ipados27OptionalStubs.cpp"
    stubs.write_text('''#include <IOKit/IOLib.h>
#include <stdint.h>
#include <stddef.h>

struct PadBatteryReading;

void qvanise_smc_update(const PadBatteryReading &) {}
void qvanise_smc_publish() {}

extern "C" {
void _GLOBAL__sub_I_PadExternalDisplay_stub(void) __asm("__GLOBAL__sub_I_PadExternalDisplay.cpp");
void _GLOBAL__sub_I_PadExternalDisplay_stub(void) {}
void *pad_external_display_allocate(void *) { return nullptr; }
void qvanise_ext_display_stats(uint32_t out[12]) {
    if (out) for (unsigned i = 0; i < 12; ++i) out[i] = 0;
}
void qvanise_uvc_start(void) {}
unsigned qvanise_uvc_report(char *, size_t) { return 0; }
uint32_t qvanise_bt_tty_drain_waiters = 0;
void qvanise_bt_tty_finish_close(void) {}
bool qvanise_bt_tty_wire_idle(void) { return true; }

void iokit_physical_descriptor_close_notify(void *) {}
void ml_static_mfree_prepare(void *, size_t) {}

uint64_t native_legacy_surface_plane_stride(void *, uint32_t) { return 0; }
void *pad_surface_copy_value(void *, void *) { return nullptr; }
uint64_t pad_surface_plane_element(void *, uint32_t) { return 0; }
uint64_t pad_surface_plane_height(void *, uint32_t) { return 0; }
uint64_t pad_surface_plane_offset(void *, uint32_t) { return 0; }
uint64_t pad_surface_plane_size(void *, uint32_t) { return 0; }
uint64_t pad_surface_plane_width(void *, uint32_t) { return 0; }

void qvanise_start_watchdog_service(void) {}
uint64_t qvanise_watchdog_last_extend_tick = 0;
uint32_t qvanise_watchdog_extend_count = 0;
uint32_t qvanise_watchdog_disable_count = 0;
int qvanise_watchdog_boot_stage = -1;
int qvanise_watchdog_service_state = 0;

unsigned qvanise_smc_report(char *, size_t) { return 0; }
void qvanise_timesync_interface_probe(void) {}
uint32_t qvanise_timesync_interface_state = 0;
void qvanise_software_aes_probe(void) {}
}
''')
    namespace["compile_cpp"](stubs, out / "ipados27-optional-stubs.o")
    objects.append(out / "ipados27-optional-stubs.o")
    subprocess.run(["xcrun", "ar", "rcs", archive, *objects], check=True)
    report = {
        "archive_sha256": hashlib.sha256(archive.read_bytes()).hexdigest(),
        "source_sha256": {},
    }
    (out / "build-report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"Built iPadOS 27 (24A446) display + SM8650 providers archive: {archive}", flush=True)


if __name__ == "__main__":
    main()
