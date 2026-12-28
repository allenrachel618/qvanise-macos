"""Compose the shared Adreno BO implementation for QVANISE CPU page ownership."""


def native_bo_sources(adreno, compile_view):
    header = '#include "PadA750NativePage.h"\n'
    cpu = compile_view(adreno / "NativeAdrenoCpu.cpp", {
        "IOReturn NativeAdrenoMaintainPhysicalPages(uint64_t physical,size_t bytes,NativeAdrenoCacheOperation op)":
            '#include "PadA750CacheRanges.inc"\n'
            "IOReturn NativeAdrenoMaintainPhysicalPages(uint64_t physical,size_t bytes,NativeAdrenoCacheOperation op)",
    }, header)

    memory_source = (adreno / "NativeAdrenoMemory.cpp").read_text()
    cache_start = memory_source.index("IOReturn NativeAdrenoMemory::maintainImported(")
    cache_end = memory_source.index("\n}", cache_start) + len("\n}")
    memory = compile_view(adreno / "NativeAdrenoMemory.cpp", {
        '#include "NativeAdrenoMemory.h"':
            '#include "NativeAdrenoMemory.h"\n'
            'IOReturn padMaintainGpuRanges(const NativeAdrenoPhysicalSpan *, size_t, size_t, size_t, NativeAdrenoCacheOperation, bool);\n'
            'extern "C" bool qvanise_pool_contains_spans(const NativeAdrenoPhysicalSpan *, size_t, uint64_t *, size_t *);',
        """        if(NativeAdrenoPoolContains(physical,step)) {
            out->stage=18;out->fail_pa=physical;out->fail_offset=offset;
            IODeleteData(spans,NativeAdrenoPhysicalSpan,cap);
            desc->complete();desc->release();
            return out->status=kIOReturnNotPermitted;
        }
        if(count && physical==spans[count-1].physical+spans[count-1].bytes)
            spans[count-1].bytes+=step;
        else spans[count++]={offset,physical,step};
        offset+=step;
    }
    out->stage=19;""":
            """        if(count && physical==spans[count-1].physical+spans[count-1].bytes)
            spans[count-1].bytes+=step;
        else spans[count++]={offset,physical,step};
        offset+=step;
    }
    {
        uint64_t bad_pa = 0;
        size_t bad_off = 0;
        if (qvanise_pool_contains_spans(spans, count, &bad_pa, &bad_off)) {
            out->stage = 18; out->fail_pa = bad_pa; out->fail_offset = bad_off;
            IODeleteData(spans, NativeAdrenoPhysicalSpan, cap);
            desc->complete(); desc->release();
            return out->status = kIOReturnNotPermitted;
        }
    }
    out->stage=19;""",
        """        if(NativeAdrenoPoolContains(physical,step))
            {native_adreno_import_stage=18;native_adreno_import_fail_pa=physical;native_adreno_import_fail_offset=offset;
             status=kIOReturnNotPermitted;goto failed;}
        if(span_count_ && physical==spans_[span_count_-1].physical+spans_[span_count_-1].bytes)
            spans_[span_count_-1].bytes+=step;
        else spans_[span_count_++]={offset,physical,step};
        offset+=step;
    }
    native_adreno_import_stage=19;""":
            """        if(span_count_ && physical==spans_[span_count_-1].physical+spans_[span_count_-1].bytes)
            spans_[span_count_-1].bytes+=step;
        else spans_[span_count_++]={offset,physical,step};
        offset+=step;
    }
    {
        uint64_t bad_pa = 0;
        size_t bad_off = 0;
        if (qvanise_pool_contains_spans(spans_, span_count_, &bad_pa, &bad_off)) {
            native_adreno_import_stage = 18;
            native_adreno_import_fail_pa = bad_pa;
            native_adreno_import_fail_offset = bad_off;
            status = kIOReturnNotPermitted;
            goto failed;
        }
    }
    native_adreno_import_stage=19;""",
        memory_source[cache_start:cache_end]:
            "IOReturn NativeAdrenoMemory::maintainImported(size_t offset, size_t bytes, NativeAdrenoCacheOperation op)\n"
            "{\n    return padMaintainGpuRanges(spans_, span_count_, offset, bytes, op, false);\n}",
        "if(imported_) {NativeAdrenoNotePhase(phase,bytes);return maintainImported(offset,bytes,writes?NativeAdrenoCleanInvalidate:NativeAdrenoClean);}":
            """if (imported_) {
        NativeAdrenoNotePhase(phase, bytes);
        return padMaintainGpuRanges(spans_, span_count_, offset, bytes,
            writes ? NativeAdrenoCleanInvalidate : NativeAdrenoClean, !writes && phase == NativeAdrenoPhaseSubmit);
    }""",
    }, header)
    slab_pool = compile_view(adreno / "NativeAdrenoPool.cpp", {
        (adreno / "NativeAdrenoPool.cpp").read_text(): '#include "PadA750SlabPool.inc"\n',
    })
    return [cpu, memory, slab_pool]
