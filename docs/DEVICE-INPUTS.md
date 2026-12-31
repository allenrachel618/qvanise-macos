# NT01 实机只读硬件采集指南

本步骤**严格只读**，不会向平板写入任何数据。完成后即可把真实硬件值导入本仓库，让 GitHub Actions 的 `firmware` / `full` 构建产出真正适配 `NT01` 的镜像。

## 1. 采集文本档案

连接已 Root 的努比亚平板 Pro（USB 调试已开），在电脑上运行：

```sh
sh scripts/collect-device-inputs.sh
```

输出会写入当前目录的 `device-inputs.txt`（已加入 `.gitignore`）。

## 2. 导出原厂关键分区（同时作为永久备份）

先看 `device-inputs.txt` 里的 `ro.boot.slot_suffix`（通常是 `_a` 或 `_b`），然后按实际活动槽位导出：

```sh
adb shell su -c "dd if=/dev/block/by-name/uefi_a of=/sdcard/uefi_a.img"
adb shell su -c "dd if=/dev/block/by-name/vendor_boot_a of=/sdcard/vendor_boot_a.img"
adb shell su -c "dd if=/dev/block/by-name/boot_a of=/sdcard/boot_a.img"
adb shell su -c "dd if=/dev/block/by-name/dtbo_a of=/sdcard/dtbo_a.img"
adb shell su -c "dd if=/dev/block/by-name/abl_a of=/sdcard/abl_a.img"

adb pull /sdcard/uefi_a.img .
adb pull /sdcard/vendor_boot_a.img .
adb pull /sdcard/boot_a.img .
adb pull /sdcard/dtbo_a.img .
adb pull /sdcard/abl_a.img .
```

> 建议把这些备份和你的 9008 救砖包单独保存到安全位置。

## 3. 预览并回填到仓库

先 dry-run 预览解析结果：

```sh
python3 scripts/apply-device-inputs.py --inputs device-inputs.txt
```

确认无误后再执行回填（同时提取 DXE、DTB 并检查内存映射）：

```sh
python3 scripts/apply-device-inputs.py \
  --inputs device-inputs.txt \
  --uefi-img uefi_a.img \
  --vendor-boot vendor_boot_a.img \
  --uefi ../uefi-nt01 \
  --write
```

## 4. 必须人工复核的 4 项

1. **`MemoryMapLib.c`**：若 `check-memory-map.py` 报告 `NT01` 特有保留区未覆盖或冲突，用 `extract-firmware-dtb.py --vendor-boot vendor_boot_a.img` 打印的完整 `/reserved-memory` 列表替换，直到 0 error，再删掉 `#define NT01_MEMORY_MAP_TEMPLATE 1`。
2. **`PcdFrameBufferWidth/Height`**：确认 `card0-DSI-1/modes` 是 `2880x1800` 还是竖屏 `1800x2880`。
3. **`SOC_TYPE`**：确认超大核最大频率（`3.30 GHz` 为 `2`，`3.40 GHz` 为 `4`）。
4. **Stage 2 外设信息**：记录触控 IC、Wi-Fi/BT 芯片、功放/AudioReach IC，用于后续移植驱动。
