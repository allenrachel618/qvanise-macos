#!/usr/bin/env sh
# Read-only hardware inventory collector for nubia Pad Pro (NT01 / PQ83P02 / qvanise).
#
# Collects every hardware value UniXNU-nt01 needs before first hardware boot:
#   - Live GPT layout (`userdata` first_lba / last_lba / lba_bytes)
#   - DRAM base/size and /reserved-memory (including splash_region)
#   - DSI panel native resolution & refresh modes (2880x1800 vs 1800x2880)
#   - CPU core count and prime core max frequency (SM8650-AB 3.30 vs AC 3.40 GHz)
#   - Touch IC, Wi-Fi/BT chip, audio DSP/amp, PMIC/battery identifiers
#   - Firmware versions, slot suffix, and partition paths for stock backup
#
# STRICTLY READ-ONLY: writes nothing to the tablet. Only writes `device-inputs.txt`
# on the host computer.
#
# Usage:
#   sh scripts/collect-device-inputs.sh            # run via adb (read-only)
#   sh scripts/collect-device-inputs.sh --offline  # emit command sheet only

set -eu

OUT="device-inputs.txt"
OFFLINE=0
[ "${1:-}" = "--offline" ] && OFFLINE=1

run() {
    title="$1"
    shift
    printf '\n=== %s ===\n# %s\n' "$title" "$*" >>"$OUT"
    if [ "$OFFLINE" -eq 1 ]; then
        printf '<run manually>\n' >>"$OUT"
    else
        "$@" >>"$OUT" 2>&1 || printf '<command failed>\n' >>"$OUT"
    fi
}

: >"$OUT"
printf '# nubia Pad Pro (NT01) read-only device inputs collected %s\n' "$(date -u '+%Y-%m-%dT%H:%M:%SZ')" >>"$OUT"

# 1. Identity and firmware versions
run "Identity: props" adb shell "getprop ro.product.model; getprop ro.product.device; getprop ro.product.name; getprop ro.boot.slot_suffix; getprop ro.board.platform; getprop ro.build.fingerprint; getprop ro.build.version.release; getprop ro.build.version.security_patch; getprop gsm.version.baseband"
run "Identity: kernel" adb shell "uname -a"

# 2. Bootloader / partition layout (requires root for sgdisk / blockdev / iomem)
run "GPT: sda" adb shell "su -c 'sgdisk --print /dev/block/sda'"
run "GPT: by-name" adb shell "su -c 'ls -l /dev/block/by-name'"
run "GPT: logical block size" adb shell "su -c 'blockdev --getss /dev/block/sda'"
run "GPT: partitions" adb shell "cat /proc/partitions"
run "Storage: mounts" adb shell "cat /proc/mounts"
run "Storage: blkid" adb shell "su -c 'toybox blkid'"

# 3. DRAM and reserved memory regions
run "DRAM: meminfo" adb shell "head -n 5 /proc/meminfo"
run "DRAM: iomem" adb shell "su -c 'cat /proc/iomem'"
run "Reserved: device-tree list" adb shell "ls -la /proc/device-tree/reserved-memory"
run "Reserved: splash_region reg" adb shell "su -c 'xxd -p /proc/device-tree/reserved-memory/splash_region/reg'"

# 4. CPU topology and max frequencies (determines SOC_TYPE 2 vs 4 vs Q variant)
run "CPU: core count and max freq" adb shell "for c in /sys/devices/system/cpu/cpu[0-9]*; do printf '%s ' \"\$c\"; cat \"\$c/cpufreq/cpuinfo_max_freq\" 2>/dev/null || echo n/a; done"
run "CPU: cpuinfo" adb shell "cat /proc/cpuinfo"

# 5. Display panel geometry and orientation
run "Display: DRM connectors" adb shell "for p in /sys/class/drm/card*-*; do [ -f \"\$p/modes\" ] && { echo \"[\$p]\"; cat \"\$p/modes\"; }; done"
run "Display: cmdline panel" adb shell "su -c 'cat /proc/cmdline'"

# 6. Peripherals (touch IC, Wi-Fi/BT, audio codec/PA, sensors)
run "Peripherals: input devices" adb shell "cat /proc/bus/input/devices"
run "Peripherals: i2c/spi drivers" adb shell "ls /sys/bus/i2c/drivers /sys/bus/spi/drivers"
run "Peripherals: modules" adb shell "lsmod"
run "Peripherals: dmesg touch/display/wifi/audio" adb shell "su -c 'dmesg | grep -iE \"panel|dsi|touch|goodix|novatek|focal|synaptics|wcn|wifi|bluetooth|bt|tas2|cs35|aw88|tfa98|adsp|battery|pm8550\" | head -n 200'"

# 7. Active boot image metadata (for verifying header_version and backup targets)
run "Boot: active partitions" adb shell "su -c 'ls -l /dev/block/by-name/boot* /dev/block/by-name/vendor_boot* /dev/block/by-name/uefi* /dev/block/by-name/dtbo* /dev/block/by-name/abl* /dev/block/by-name/xbl*'"

printf '\nWrote %s.\n' "$OUT"
printf 'Next (only when ready to pull read-only backups to host):\n'
printf '  adb shell su -c "dd if=/dev/block/by-name/uefi_a of=/sdcard/uefi_a.img" && adb pull /sdcard/uefi_a.img\n'
printf '  adb shell su -c "dd if=/dev/block/by-name/vendor_boot_a of=/sdcard/vendor_boot_a.img" && adb pull /sdcard/vendor_boot_a.img\n'
printf '  adb shell su -c "dd if=/dev/block/by-name/boot_a of=/sdcard/boot_a.img" && adb pull /sdcard/boot_a.img\n'
printf '(Adjust _a/_b to match ro.boot.slot_suffix in %s.)\n' "$OUT"
