#!/usr/bin/env python3
"""Canonical qvanise macOS direct-UFS kernel_args set and guardrails.

Combining caihong direct-UFS base args with qvanise iPadOS-verified hardware
args. Excludes QVANISE-specific switches and RAM-disk-era data-reset=1.
"""
import json

BASE_DIRECT_UFS = [
    "-v", "serial=3", "vc-text=1", "exec-log=1", "smp=1",
    "armcpu-edge=1", "armcpu-diagnostics=1", "timebase-hz=24000000",
    "vm_compression_limit=524288", "kern.compressor_pool_multiplier=4",
    "vm-swapin-io=1", "vmm-hide=corebrightnessd,Weather",
    "native-source-storage=1", "native-ufs-root=1", "pmgr=2",
    "data-persist=2", "cpus=8", "armcpu-self-ipi=1", "armcpu-spi-ipi=1",
    "qvanise-ufs-ice=0", "uefi-watchdog=1",
]

QVANISE_HARDWARE = [
    "debug=0x14e", "kt_fixed_zones=120", "-no_slto_panic", "use_contiguous_hint=0",
    "offline-mobile-graphics-load=1", "offline-mobile-graphics-client=1",
    "offline-legacy-register=1", "offline-legacy-gop=1", "offline-legacy-unit-scale=2",
    "offline-legacy-pm=1", "offline-legacy-validate=1", "offline-legacy-transfer=1",
    "offline-legacy-cpu-present=1", "offline-legacy-phase=4",
    "offline-key-events=1", "aks=1", "aks-sls=3",
    "offline-hid-input=1", "offline-hid-home=1",
    "touch=4", "touch-hid=1", "buttons=1", "keyboard=1", "log=1",
    "backlight=1", "cpufreq=4", "dpu-scanout=2", "no-lc=1",
    "vsync=120", "vsync-fixed=1", "usb=1", "adsp=2", "audio=12",
    "wifi=5", "ethernet=1", "bluetooth=1", "apfs-boot-shim=1",
    "fb-half=2", "gpu-power=9", "gpu-metal=1", "fb-gpu=1", "fb-bgra=1",
    "gpu-dcvs=1", "gpu-addon=1",
    "ca-triple-buffer=1", "ca-free-wakeup=1",
    "diag=1", "diag-export=7140", "gpu-trace=1", "log-gpu=1",
    "log-video=1", "log-bluetooth=3", "build-tag=s00000", "ci-mps=0",
]

FORBIDDEN_PREFIXES = ("data-reset=",)
REQUIRED = (
    "native-source-storage=1", "native-ufs-root=1", "pmgr=2",
    "data-persist=2", "cpus=8", "qvanise-ufs-ice=0",
)


# The DarwinBoot command line buffer holds 1000 bytes; the 75-entry Stage-1 set
# is 1147 bytes.  The storage checkpoint build omits the peripheral flags whose
# drivers are not enabled in this build (touch/keyboard/audio/GPU/Wi-Fi/verbose
# GPU logs) while keeping the canonical base, console, display-link and AKS flags.
STAGE2_OMIT_PREFIXES = (
    "touch=", "touch-hid=", "buttons=", "keyboard=", "backlight=", "cpufreq=",
    "dpu-scanout=", "no-lc=", "vsync=", "vsync-fixed=", "usb=", "adsp=", "audio=",
    "wifi=", "ethernet=", "bluetooth=", "fb-half=", "fb-gpu=", "fb-bgra=",
    "gpu-power=", "gpu-metal=", "gpu-dcvs=", "gpu-addon=", "ca-triple-buffer=",
    "ca-free-wakeup=", "diag=", "diag-export=", "log-gpu=", "log-video=",
    "log-bluetooth=", "offline-hid-", "offline-key-events=",
)


def stage2_storage_args():
    """Unique Stage-2 storage-checkpoint arguments that fit the 1000-byte command line."""
    args, seen = [], set()
    for item in merged():
        if item in seen or item.startswith(STAGE2_OMIT_PREFIXES):
            continue
        seen.add(item)
        args.append(item)
    line = " ".join(args)
    if len(line) > 1000:
        raise ValueError(f"Stage-2 command line is {len(line)} bytes; the limit is 1000")
    return args


def merged():
    args = []
    seen = set()
    for item in BASE_DIRECT_UFS + QVANISE_HARDWARE:
        if item in seen:
            continue
        if item.startswith(FORBIDDEN_PREFIXES):
            raise ValueError("forbidden boot arg: " + item)
        seen.add(item)
        args.append(item)
    missing = [item for item in REQUIRED if item not in seen]
    if missing:
        raise ValueError("missing required boot args: " + ", ".join(missing))
    return args


def main():
    args = merged()
    print(json.dumps({
        "count": len(args),
        "forbidden_prefixes": list(FORBIDDEN_PREFIXES),
        "required": list(REQUIRED),
        "kernel_args": args,
    }, indent=2))


if __name__ == "__main__":
    main()
