#!/usr/bin/env python3
"""Build QVANISE source-storage (QvaniseUfs + MCQ + ICE + 4-layer Watchdog + BootTrace + A750 + Wi-Fi + IRIS33) for iPadOS 27."""
import os
from pathlib import Path
import subprocess
import sys
import types

tree = Path(__file__).resolve().parents[1]
device = Path(os.environ["UNIXNU_DEVICE"]).resolve()
pad = device.parent


def compose_ipados27_wifi(pad_root: Path, output: Path) -> None:
    """Compose Ath12k callbacks + WifiFirmware.c + iPadOS 27 native WifiNet.cpp (QVANISE_WIFI_ETHERNET=0)."""
    sys.path.insert(0, str(pad_root / "scripts"))
    from compose_pad_wifi import compose

    # Generate PadAth12kCallbacks.inc and WifiFirmware.c via existing recipe
    compose(pad_root, output)

    # Replace WifiNet.cpp with unpatched iPadOS 27 WifiNet.cpp (QVANISE_WIFI_ETHERNET=0,
    # native en0 ifnet_input + IO80211 registry) plus QVANISE telemetry & 5 GHz / 11ax support.
    net = (pad_root / "sources/UniXNU-qvanise/package/WifiNet.cpp").read_text()

    decls = (
        '#include <stdint.h>\n'
        'extern "C" void qvanise_wifi_request_observed(bool, bool, bool, int);\n'
        'extern "C" void qvanise_wifi_dhcp(bool, unsigned, bool);\n'
        'extern "C" void qvanise_wifi_input_progress(unsigned, uint64_t, bool);\n'
        'extern "C" void qvanise_wifi_country_get(unsigned, int);\n'
        'extern "C" void qvanise_wifi_phy_info(uint32_t *flags, uint32_t *bw, uint32_t *nss, uint32_t *mcs);\n'
        'extern "C" unsigned qvanise_wifi_supported_freqs(uint16_t *out_mhz, unsigned max_count);\n'
        'extern "C" int qvanise_wifi_set_country(const char cc[2]);\n'
    )
    net = decls + net

    for old, new in (
        (
            "  gAssocResult = kAssocFailed;\n  post_link_down(true, reason);\n}",
            "  gAssocResult = kAssocFailed;\n  post_link_down(true, reason);\n}\n"
            'extern "C" void qvanise_wifi_notify_link_lost(int reason) {\n'
            "  if (!gPower || gLinkSuppressed) return;\n"
            "  on_link_lost(reason);\n"
            "}",
        ),
        (
            "void fill_channel(channel &c, uint32_t mhz) {\n"
            "  c.version = 1;\n"
            "  if (mhz >= 4900) { c.channel = (mhz - 5000) / 5; c.flags = 0x2 | 0x10; } else { c.channel = mhz == 2484 ? 14 : (mhz - 2407) / 5; c.flags = 0x2 | 0x8; }\n"
            "}",
            "void fill_channel_bw(channel &c, uint32_t mhz, uint32_t bw_code) {\n"
            "  c.version = 1;\n"
            "  uint32_t wf = 0x2u;\n"
            "  if (bw_code == 3u) wf = 0x4u;\n"
            "  else if (bw_code == 4u) wf = 0x400u;\n"
            "  else if (bw_code == 5u || bw_code == 7u) wf = 0x800u;\n"
            "  if (mhz >= 4900) { c.channel = (mhz - 5000) / 5; c.flags = wf | 0x10u; }\n"
            "  else { c.channel = mhz == 2484 ? 14 : (mhz - 2407) / 5; c.flags = wf | 0x8u; }\n"
            "}\n"
            "void fill_channel(channel &c, uint32_t mhz) { fill_channel_bw(c, mhz, 0u); }",
        ),
        (
            "case kScanCacheClear: case kLocale: case kCountryCode: case kPowerSave: case kAuthType: case kCipherKey: return 0;",
            "case kCountryCode: {\n"
            "      char cc[4] = {};\n"
            "      if (rq.req_len >= 2 && !copy_in(rq, cc, 3)) (void)qvanise_wifi_set_country(cc);\n"
            "      return 0;\n"
            "    }\n"
            "    case kScanCacheClear: case kLocale: case kPowerSave: case kAuthType: case kCipherKey: return 0;",
        ),
        (
            "case kPhyMode: w[0] = 1; w[1] = 0x1 | 0x2 | 0x4 | 0x8 | 0x10 | 0x20 | 0x40; w[2] = st.state == NW_STA_UP ? 0x8 : 0; return copy_out(rq, w, 12);",
            "case kPhyMode: {\n"
            "    uint32_t flags = 0, bw = 0, nss = 0, mcs = 0;\n"
            "    qvanise_wifi_phy_info(&flags, &bw, &nss, &mcs);\n"
            "    uint32_t active = 0;\n"
            "    if (st.state == NW_STA_UP) {\n"
            "      if (flags & (0x10u | 0x80u)) active = 0x100u;\n"
            "      else if (flags & 0x02u)      active = 0x80u;\n"
            "      else if (flags & 0x01u)      active = 0x10u;\n"
            "      else active = st.freq_mhz >= 4900 ? 0x2u : 0x8u;\n"
            "    }\n"
            "    w[0] = 1; w[1] = 0x1u | 0x2u | 0x4u | 0x8u | 0x10u | 0x80u | 0x100u; w[2] = active;\n"
            "    return copy_out(rq, w, 12);\n"
            "  }",
        ),
        (
            "case kChannel: if (st.state < NW_STA_AUTH) return ENOENT; w[0] = 1; fill_channel(*reinterpret_cast<channel *>(out.raw + 4), st.freq_mhz); return copy_out(rq, w, 16);",
            "case kChannel: {\n"
            "    if (st.state < NW_STA_AUTH) return ENOENT;\n"
            "    uint32_t flags = 0, bw = 0;\n"
            "    qvanise_wifi_phy_info(&flags, &bw, nullptr, nullptr);\n"
            "    w[0] = 1; fill_channel_bw(*reinterpret_cast<channel *>(out.raw + 4), st.freq_mhz, st.state == NW_STA_UP ? bw : 0u);\n"
            "    return copy_out(rq, w, 16);\n"
            "  }",
        ),
        (
            "    static const uint16_t known[] = { 2412, 2417, 2422, 2427, 2432, 2437, 2442, 2447, 2452, 2457, 2462, 5180, 5200, 5220, 5240, 5745, 5765, 5785, 5805, 5825 };\n"
            "    for (uint16_t f : known) { fill_channel(*reinterpret_cast<channel *>(&out.chans.list[n]), f); out.chans.list[n].flags |= 0x80; n++; }",
            "    uint16_t freqs[64];\n"
            "    unsigned cnt = qvanise_wifi_supported_freqs(freqs, 64);\n"
            "    if (!cnt) {\n"
            "      static const uint16_t fallback[] = {\n"
            "        2412, 2417, 2422, 2427, 2432, 2437, 2442, 2447, 2452, 2457, 2462, 2467, 2472,\n"
            "        5180, 5200, 5220, 5240, 5260, 5280, 5300, 5320, 5500, 5520, 5540, 5560, 5580,\n"
            "        5600, 5620, 5640, 5660, 5680, 5700, 5720, 5745, 5765, 5785, 5805, 5825\n"
            "      };\n"
            "      cnt = sizeof(fallback) / sizeof(fallback[0]);\n"
            "      memcpy(freqs, fallback, sizeof(fallback));\n"
            "    }\n"
            "    for (unsigned i = 0; i < cnt && n < 400; ++i) {\n"
            "      const uint16_t f = freqs[i];\n"
            "      fill_channel_bw(*reinterpret_cast<channel *>(&out.chans.list[n]), f, 0u);\n"
            "      out.chans.list[n].flags |= 0x80u; n++;\n"
            "      if (f >= 4900 && n + 2 <= 400) {\n"
            "        fill_channel_bw(*reinterpret_cast<channel *>(&out.chans.list[n]), f, 3u); out.chans.list[n].flags |= 0x80u; n++;\n"
            "        fill_channel_bw(*reinterpret_cast<channel *>(&out.chans.list[n]), f, 4u); out.chans.list[n].flags |= 0x80u; n++;\n"
            "      }\n"
            "    }",
        ),
        (
            "    int e = apple80211(cmd == SIOCSA80211, *rq);",
            "    int e = apple80211(cmd == SIOCSA80211, *rq);\n"
            "    if (cmd == SIOCGA80211 && rq->req_type == kCountryCode) qvanise_wifi_country_get(len, e);\n"
            "    qvanise_wifi_request_observed(ifp == kKernelRequest,\n"
            "        cmd == SIOCSA80211 && (rq->req_type == kScanReq || rq->req_type == kScanReqMultiple),\n"
            "        cmd == SIOCSA80211 && rq->req_type == kAssociate, e);",
        ),
        (
            "  static unsigned shown[2]; if (shown[out]++ < 24 && bl >= 240)",
            "  if (bl >= 240 && b[236] == 99 && b[237] == 130 && b[238] == 83 && b[239] == 99\n"
            "      && ((out && sp == 68 && dp == 67 && b[0] == 1) || (!out && sp == 67 && dp == 68 && b[0] == 2)))\n"
            "    qvanise_wifi_dhcp(out, msg, (b[12] | b[13] | b[14] | b[15]) != 0);\n"
            "  static unsigned shown[2]; if (shown[out]++ < 24 && bl >= 240)",
        ),
        (
            "  lastIn = stats.packets_in; lastFrames = gRxFrames;",
            "  lastIn = stats.packets_in; lastFrames = gRxFrames;\n"
            "  qvanise_wifi_input_progress(lastFrames, lastIn, !moving && offered && !stalled);",
        ),
    ):
        if net.count(old) != 1:
            raise SystemExit(f"iPadOS 27 WifiNet.cpp anchor mismatch: {old[:80]!r}")
        net = net.replace(old, new, 1)

    # Drop BootUiTraceProbe scheduler diagnostic hooks not linked on QVANISE
    first = net.index("    // Where the interface's input thread stands")
    end = net.index("\n  }", first)
    net = net[:first] + net[end:]
    first = net.index("  if (stalled > 3) return;")
    end = net.index("\n}", first)
    net = net[:first] + net[end:]
    (output / "WifiNet.cpp").write_text(net)


def build_ipados27_ath12k(pad_root: Path, out_dir: Path) -> list[str]:
    """Compile Ath12kWifi objects into an isolated ipados27 build directory."""
    src_script = (pad_root / "scripts/build_pad_ath12k.py").read_text()
    old_out = 'output = root / "out/wifi-wcn7850/objects"'
    assert src_script.count(old_out) == 1
    src_script = src_script.replace(old_out, f"output = Path({str(out_dir)!r})", 1)
    # Run in subprocess so sys.argv / module globals stay clean
    wrapper = out_dir.parent / "run_ath12k_build.py"
    wrapper.parent.mkdir(parents=True, exist_ok=True)
    wrapper.write_text(src_script.replace(
        'root = Path(__file__).resolve().parents[1]',
        f'root = Path({str(pad_root)!r})',
        1,
    ))
    result = subprocess.check_output([sys.executable, str(wrapper)], text=True)
    objs = [line.removeprefix("OBJ ") for line in result.splitlines() if line.startswith("OBJ ")]
    if not objs or not all(Path(p).is_file() for p in objs):
        raise SystemExit("Isolated iPadOS 27 ath12k build returned incomplete object list")
    return objs


def patch_ipados27_boot_trace(text: str) -> str:
    """Inject compact seq%8 telemetry for all adapted iPadOS 27 hardware subsystems into PadUfsBootTrace.inc."""
    decl_anchor = 'extern "C" unsigned qvanise_power_button_report(char *, size_t) __attribute__((weak_import));'
    extra_decls = (
        decl_anchor + "\n"
        'extern "C" unsigned qvanise_audio_driver_report(char *, size_t) __attribute__((weak_import));\n'
        'extern "C" volatile int32_t qvanise_audio_service_stats[8] __attribute__((weak_import));\n'
        'extern "C" unsigned qvanise_cpu_idle_report(char *, size_t) __attribute__((weak_import));\n'
        'extern "C" unsigned qvanise_usb_report(char *, size_t) __attribute__((weak_import));\n'
        'extern "C" unsigned qvanise_dp_report(char *, size_t) __attribute__((weak_import));\n'
        'extern "C" size_t qvanise_camera_report(char *, size_t) __attribute__((weak_import));\n'
        'extern "C" unsigned qvanise_sensors_report(char *, size_t) __attribute__((weak_import));\n'
        'extern "C" unsigned qvanise_fastrpc_report(char *, size_t) __attribute__((weak_import));\n'
        'extern "C" unsigned qvanise_haptics_report(char *, size_t) __attribute__((weak_import));\n'
        'extern "C" unsigned qvanise_thermal_report(char *, size_t) __attribute__((weak_import));\n'
        'extern "C" unsigned qvanise_sleep_report(char *, size_t) __attribute__((weak_import));\n'
        'extern "C" unsigned qvanise_sc8547_report(char *, size_t) __attribute__((weak_import));\n'
        'extern "C" unsigned qvanise_dpu_power_report(char *, size_t) __attribute__((weak_import));\n'
        'extern "C" size_t qvanise_pencil_report(char *, size_t) __attribute__((weak_import));\n'
        'extern "C" unsigned qvanise_cpufreq_report(char *, size_t) __attribute__((weak_import));\n'
        'extern "C" volatile int qvanise_addon_mounts[10] __attribute__((weak_import));\n'
        'extern "C" unsigned qvanise_daemon_exits_report(char *, size_t) __attribute__((weak_import));\n'
        'extern "C" unsigned qvanise_watchdog_report(char *, size_t);\n'
    )
    assert text.count(decl_anchor) == 1
    text = text.replace(decl_anchor, extra_decls, 1)

    body_anchor = '    sample->textBytes += qvanise_pogo_report(sample->text + sample->textBytes,\n        sizeof(sample->text) - sample->textBytes);'
    extra_body = (
        '    switch (sample->sequence % 8u) {\n'
        '    case 0:\n'
        '        if (qvanise_audio_driver_report)\n'
        '            sample->textBytes += qvanise_audio_driver_report(sample->text + sample->textBytes, sizeof(sample->text) - sample->textBytes);\n'
        '        if (&qvanise_audio_service_stats) {\n'
        '            const size_t r = sizeof(sample->text) - sample->textBytes;\n'
        '            const int n = snprintf(sample->text + sample->textBytes, r,\n'
        '                "QVANISE audio-svc: state=%d opens=%d closes=%d calls=%d errs=%d props=%d\\n",\n'
        '                qvanise_audio_service_stats[0], qvanise_audio_service_stats[1],\n'
        '                qvanise_audio_service_stats[2], qvanise_audio_service_stats[3],\n'
        '                qvanise_audio_service_stats[4], qvanise_audio_service_stats[5]);\n'
        '            if (n > 0 && static_cast<size_t>(n) < r) sample->textBytes += n;\n'
        '        }\n'
        '        if (qvanise_cpu_idle_report)\n'
        '            sample->textBytes += qvanise_cpu_idle_report(sample->text + sample->textBytes, sizeof(sample->text) - sample->textBytes);\n'
        '        break;\n'
        '    case 1:\n'
        '        if (qvanise_usb_report)\n'
        '            sample->textBytes += qvanise_usb_report(sample->text + sample->textBytes, sizeof(sample->text) - sample->textBytes);\n'
        '        if (qvanise_dp_report)\n'
        '            sample->textBytes += qvanise_dp_report(sample->text + sample->textBytes, sizeof(sample->text) - sample->textBytes);\n'
        '        break;\n'
        '    case 2:\n'
        '        if (qvanise_camera_report)\n'
        '            sample->textBytes += static_cast<uint32_t>(qvanise_camera_report(sample->text + sample->textBytes, sizeof(sample->text) - sample->textBytes));\n'
        '        if (qvanise_sensors_report)\n'
        '            sample->textBytes += qvanise_sensors_report(sample->text + sample->textBytes, sizeof(sample->text) - sample->textBytes);\n'
        '        break;\n'
        '    case 3:\n'
        '        if (qvanise_fastrpc_report)\n'
        '            sample->textBytes += qvanise_fastrpc_report(sample->text + sample->textBytes, sizeof(sample->text) - sample->textBytes);\n'
        '        if (qvanise_haptics_report)\n'
        '            sample->textBytes += qvanise_haptics_report(sample->text + sample->textBytes, sizeof(sample->text) - sample->textBytes);\n'
        '        if (qvanise_thermal_report)\n'
        '            sample->textBytes += qvanise_thermal_report(sample->text + sample->textBytes, sizeof(sample->text) - sample->textBytes);\n'
        '        break;\n'
        '    case 5:\n'
        '        sample->textBytes += qvanise_watchdog_report(sample->text + sample->textBytes, sizeof(sample->text) - sample->textBytes);\n'
        '        if (qvanise_sleep_report)\n'
        '            sample->textBytes += qvanise_sleep_report(sample->text + sample->textBytes, sizeof(sample->text) - sample->textBytes);\n'
        '        if (qvanise_sc8547_report)\n'
        '            sample->textBytes += qvanise_sc8547_report(sample->text + sample->textBytes, sizeof(sample->text) - sample->textBytes);\n'
        '        break;\n'
        '    case 6:\n'
        '        if (qvanise_dpu_power_report)\n'
        '            sample->textBytes += qvanise_dpu_power_report(sample->text + sample->textBytes, sizeof(sample->text) - sample->textBytes);\n'
        '        if (qvanise_pencil_report)\n'
        '            sample->textBytes += static_cast<uint32_t>(qvanise_pencil_report(sample->text + sample->textBytes, sizeof(sample->text) - sample->textBytes));\n'
        '        if (qvanise_cpufreq_report)\n'
        '            sample->textBytes += qvanise_cpufreq_report(sample->text + sample->textBytes, sizeof(sample->text) - sample->textBytes);\n'
        '        break;\n'
        '    case 7:\n'
        '        if (&qvanise_addon_mounts) {\n'
        '            const size_t r = sizeof(sample->text) - sample->textBytes;\n'
        '            const int n = snprintf(sample->text + sample->textBytes, r,\n'
        '                "QVANISE mounts: audio=%d/%d xpc=%d/%d wifi_bin=%d/%d bt_lib=%d/%d bt_bin=%d/%d\\n",\n'
        '                qvanise_addon_mounts[0], qvanise_addon_mounts[1],\n'
        '                qvanise_addon_mounts[2], qvanise_addon_mounts[3],\n'
        '                qvanise_addon_mounts[4], qvanise_addon_mounts[5],\n'
        '                qvanise_addon_mounts[6], qvanise_addon_mounts[7],\n'
        '                qvanise_addon_mounts[8], qvanise_addon_mounts[9]);\n'
        '            if (n > 0 && static_cast<size_t>(n) < r) sample->textBytes += n;\n'
        '        }\n'
        '        if (qvanise_daemon_exits_report)\n'
        '            sample->textBytes += qvanise_daemon_exits_report(sample->text + sample->textBytes, sizeof(sample->text) - sample->textBytes);\n'
        '        sample->textBytes += qvanise_copy_display_wait_samples(sample->text + sample->textBytes, sizeof(sample->text) - sample->textBytes);\n'
        '        break;\n'
        '    default: break;\n'
        '    }\n'
        + body_anchor
    )
    assert text.count(body_anchor) == 1
    text = text.replace(body_anchor, extra_body, 1)

    # Make PADBTPAN (sec 255) 100% bulletproof on iPadOS 27:
    # 1. Flush the formatted panic message + ELR/ESR/FAR to UFS BEFORE backtrace()/GPU diag,
    #    then overwrite with the full backtrace+diag once they succeed.
    # 2. Gate padRefreshBootWatchdog's reset on padPanicDone (not padPanicStarted) so another
    #    CPU can never hard-reset mid-write.
    # 3. Record a PADBTPAN marker from padWatchdogBarkIrq before resetting.
    old_pvar = "static unsigned padPanicStarted;"
    new_pvar = (
        "static unsigned padPanicStarted;\n"
        "static volatile unsigned padPanicDone;\n"
        "static void padBarkFlushPanic(void)\n"
        "{\n"
        "    const uint64_t token = __atomic_load_n(&padTraceToken, __ATOMIC_ACQUIRE);\n"
        "    if (token && gHost.ready && gSlotCount >= 2 && padTraceFirst &&\n"
        "        !__atomic_exchange_n(&padPanicStarted, 1, __ATOMIC_RELAXED)) {\n"
        "        auto &sample = padPanicSample;\n"
        "        memset(&sample, 0, sizeof(sample));\n"
        "        memcpy(sample.magic, \"PADBTPAN\", sizeof(sample.magic));\n"
        "        sample.token = token;\n"
        "        sample.sequence = kPadPanicSector;\n"
        "        uint64_t elr = 0, esr = 0, far = 0;\n"
        "        __asm__ volatile(\"mrs %0, elr_el1\\n\\tmrs %1, esr_el1\\n\\tmrs %2, far_el1\"\n"
        "            : \"=r\"(elr), \"=r\"(esr), \"=r\"(far));\n"
        "        snprintf(sample.text, sizeof(sample.text),\n"
        "            \"QVANISE GUNYAH WDT BARK IRQ (SPI 0 / INTID 32) elr=0x%llx esr=0x%llx far=0x%llx slide=0x%llx\\n\",\n"
        "            static_cast<unsigned long long>(elr), static_cast<unsigned long long>(esr),\n"
        "            static_cast<unsigned long long>(far), static_cast<unsigned long long>(vm_kernel_slide));\n"
        "        sample.textBytes = static_cast<uint32_t>(strnlen(sample.text, sizeof(sample.text)));\n"
        "        gHostPanic = true;\n"
        "        hostWrite4k(0, padTraceFirst + kPadPanicSector, 1, &sample, true);\n"
        "        __atomic_store_n(&padPanicDone, 1u, __ATOMIC_RELEASE);\n"
        "    }\n"
        "}"
    )
    assert text.count(old_pvar) == 1
    text = text.replace(old_pvar, new_pvar, 1)

    old_early_flush = """        sample.textBytes = static_cast<uint32_t>(strnlen(sample.text, sizeof(sample.text)));
        uintptr_t frames[24];"""
    new_early_flush = """        sample.textBytes = static_cast<uint32_t>(strnlen(sample.text, sizeof(sample.text)));
        {
            uint64_t elr = 0, esr = 0, far = 0;
            __asm__ volatile("mrs %0, elr_el1\\n\\tmrs %1, esr_el1\\n\\tmrs %2, far_el1"
                : "=r"(elr), "=r"(esr), "=r"(far));
            const int regn = snprintf(sample.text + sample.textBytes, sizeof(sample.text) - sample.textBytes,
                "\\nQVANISE panic regs: elr=0x%llx esr=0x%llx far=0x%llx slide=0x%llx\\n",
                static_cast<unsigned long long>(elr), static_cast<unsigned long long>(esr),
                static_cast<unsigned long long>(far), static_cast<unsigned long long>(vm_kernel_slide));
            if (regn > 0 && sample.textBytes + static_cast<uint32_t>(regn) < sizeof(sample.text))
                sample.textBytes += static_cast<uint32_t>(regn);
        }
        if (padTraceFirst) {
            gHostPanic = true;
            hostWrite4k(0, padTraceFirst + kPadPanicSector, 1, &sample, true);
        }
        uintptr_t frames[24];"""
    assert text.count(old_early_flush) == 1
    text = text.replace(old_early_flush, new_early_flush, 1)

    old_pwrite = """        if (padTraceFirst) {
            gHostPanic = true;
            hostWrite4k(0, padTraceFirst + kPadPanicSector, 1, &sample, true);
        }
    }"""
    new_pwrite = """        if (padTraceFirst) {
            gHostPanic = true;
            hostWrite4k(0, padTraceFirst + kPadPanicSector, 1, &sample, true);
        }
        __atomic_store_n(&padPanicDone, 1u, __ATOMIC_RELEASE);
    }"""
    assert text.count(old_pwrite) == 2
    text = text.replace(old_pwrite, new_pwrite)

    old_wdt_chk = """            if (__atomic_load_n(&padPanicStarted, __ATOMIC_ACQUIRE)) {
                padSafeEmergencyReset(0u, false);
                break;
            }"""
    new_wdt_chk = """            if (__atomic_load_n(&padPanicDone, __ATOMIC_ACQUIRE)) {
                padSafeEmergencyReset(0u, false);
                break;
            }"""
    assert text.count(old_wdt_chk) == 1
    text = text.replace(old_wdt_chk, new_wdt_chk, 1)

    old_bark = """static void padWatchdogBarkIrq(void *)
{
    // Gunyah watchdog 28s Bark hardware IRQ (GIC SPI 0 = INTID 32).
    // Route through the unified single-CPU EOI + 4s PMIC hard-reset + SDI-disable + PSCI path.
    padSafeEmergencyReset(32u, true);
}"""
    new_bark = """static void padBarkFlushPanic(void);
static void padWatchdogBarkIrq(void *)
{
    // Gunyah watchdog 28s Bark hardware IRQ (GIC SPI 0 = INTID 32).
    padBarkFlushPanic();
    padSafeEmergencyReset(32u, true);
}"""
    assert text.count(old_bark) == 1
    text = text.replace(old_bark, new_bark, 1)

    return text


src_path = pad / "scripts/build_pad_source_storage.py"
source = src_path.read_text()

# 1. Point `device` at caihong pad root for shared hardware sources, keep `ipados_dev` for iPadOS 27 overrides.
old_dev = 'device = Path(os.environ["UNIXNU_DEVICE"]).resolve()'
assert source.count(old_dev) == 1
source = source.replace(
    old_dev,
    f'device = Path({str(pad)!r}).resolve()\nipados_dev = Path({str(device)!r}).resolve()',
    1,
)

# 2. Patch RootLayout.h so iPadOS 27 uses the carved 100 GiB tail of unixnu-data (sda17):
old_wanted = "'  static const char wanted[] = \"userdata\";':\n            '  static const char wanted[] = \"unixnu-root\";',"
new_wanted = (
    "'  static const char wanted[] = \"userdata\";':\n"
    "            '  static const char wanted[] = \"unixnu-data\";',\n"
    "            '      layout->userdataFirst = le64 (entry + 32);\\n      layout->userdataLast = le64 (entry + 40);':\n"
    "            '      layout->userdataFirst = entryFirst;\\n      layout->userdataLast = entryLast;',"
)
assert source.count(old_wanted) == 1
source = source.replace(old_wanted, new_wanted, 1)

old_data_match = """            '    if (nameMatch ("unixnu-data")) {\\n'
            '      if (layout->dataFirst) { *why = "duplicate unixnu-data partition"; return false; }\\n'
            "      layout->dataFirst = entryFirst;\\n"
            "      layout->dataLast = entryLast;\\n"
            "    }\\n" """.rstrip()
new_data_match = """            '    if (nameMatch ("unixnu-data")) {\\n'
            '      if (layout->dataFirst) { *why = "duplicate unixnu-data partition"; return false; }\\n'
            '      if (entryLast - entryFirst + 1 < 66060288ULL + 4194304ULL + 22020096ULL) { *why = "unixnu-data too small for ipados27 tail"; return false; }\\n'
            "      layout->dataFirst = entryFirst + 66060288ULL + 4194304ULL;\\n"
            "      layout->dataLast = entryLast;\\n"
            "      entryLast = entryFirst + 66060288ULL + 4194304ULL - 1ULL;\\n"
            "      entryFirst = entryFirst + 66060288ULL;\\n"
            "    }\\n" """.rstrip()
assert source.count(old_data_match) == 1
source = source.replace(old_data_match, new_data_match, 1)

# 3. Swap DirectUfsData.inc -> ipados27/package/DirectUfsData27.inc and adapt PadA750Graphics.inc for iPadOS 27
old_inc = '"PadUfsIce.inc", "DirectUfsData.inc",'
new_inc = '"PadUfsIce.inc",'
assert source.count(old_inc) == 1
source = source.replace(old_inc, new_inc, 1)

old_add = '    driver.write_text("\\n".join([driver_source, *(path.read_text() for path in additions)]))'
new_add = (
    '    additions.insert(additions.index(device / "package/PadUfsIce.inc") + 1, ipados_dev / "package/DirectUfsData27.inc")\n'
    '    parts = [driver_source]\n'
    '    for path in additions:\n'
    '        text = path.read_text()\n'
    '        if path.name == "PadA750Graphics.inc":\n'
    '            assert \'OSKextLoadKextWithIdentifier("com.apple.iokit.IOGraphicsFamily")\' in text\n'
    '            text = text.replace(\'OSKextLoadKextWithIdentifier("com.apple.iokit.IOGraphicsFamily")\', \'OSKextLoadKextWithIdentifier("com.apple.iokit.IOGPUFamily")\', 1)\n'
    '            assert \'OSSymbol::withCString("IOAccelerator")\' in text\n'
    '            text = text.replace(\'OSSymbol::withCString("IOAccelerator")\', \'OSSymbol::withCString("IOAcceleratorES")\', 1)\n'
    '            assert \'!accelerator->setProperty("MetalPluginName", "NativeAdrenoMetal") ||\' in text\n'
    '            text = text.replace(\n'
    '                \'!accelerator->setProperty("MetalPluginName", "NativeAdrenoMetal") ||\',\n'
    '                \'!accelerator->setProperty("MetalPluginName", "NativeAdrenoMetal") ||\\n        !accelerator->setProperty("NativeSandboxGrantProcess", "*") ||\',\n'
    '                1,\n'
    '            )\n'
    '            text = text.replace(\'"IOMatchCategory", "IOAccelerator"\', \'"IOMatchCategory", "IOAcceleratorES"\', 1)\n'
    '        elif path.name == "PadUfsBootTrace.inc":\n'
    '            text = patch_ipados27_boot_trace(text)\n'
    '        parts.append(text)\n'
    '    driver.write_text("\\n".join(parts))'
)
assert source.count(old_add) == 1
source = source.replace(old_add, new_add, 1)

# 4. Use isolated iPadOS 27 Wi-Fi composition (QVANISE_WIFI_ETHERNET=0) and isolated ath12k build directory
old_compose = "        from compose_pad_wifi import compose\n        wifi_package = device / \"sources/UniXNU-qvanise/package\"\n        wifi_module = device / \"sources/UniXNU-qvanise/drivers/Ath12kWifi\"\n        compose(device, wifi_inputs)"
new_compose = "        wifi_package = device / \"sources/UniXNU-qvanise/package\"\n        wifi_module = device / \"sources/UniXNU-qvanise/drivers/Ath12kWifi\"\n        compose_ipados27_wifi(device, wifi_inputs)"
assert source.count(old_compose) == 1
source = source.replace(old_compose, new_compose, 1)

old_ath = '        result = subprocess.check_output([sys.executable, device / "scripts/build_pad_ath12k.py"], text=True)\n        radio_objects = [line.removeprefix("OBJ ") for line in result.splitlines() if line.startswith("OBJ ")]'
new_ath = '        radio_objects = build_ipados27_ath12k(device, tree / "build/qvanise-wifi/objects")'
assert source.count(old_ath) == 1
source = source.replace(old_ath, new_ath, 1)

# 5. Point verified-root policy dir at 24A446
old_pol = 'policy_build = os.environ.get("UNIXNU_IPSW_BUILD", "26C5035r")'
assert source.count(old_pol) == 1
source = source.replace(old_pol, 'policy_build = os.environ.get("UNIXNU_IPSW_BUILD", "24A446")', 1)

mod = types.ModuleType("ipados27_source_storage")
mod.__file__ = str(tree / "scripts/build_ipados27_source_storage.py")
mod.compose_ipados27_wifi = compose_ipados27_wifi
mod.build_ipados27_ath12k = build_ipados27_ath12k
mod.patch_ipados27_boot_trace = patch_ipados27_boot_trace
exec(compile(source, str(src_path), "exec"), mod.__dict__)
