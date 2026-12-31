# NT01 UEFI 固件设计说明 (`uefi-nt01`)

`uefi-nt01` 基于 **`UniXNU/uefi-sheng`**（锁定的 Mu-Silicium 分支提交 `f8cd5789f33614fabee0901fbb512b050efbaa58`），叠加本仓库的 [`firmware/`](../firmware/) 目录构建而成。

## 关键架构决策

| 决策项 | 数值 | 说明 |
| --- | --- | --- |
| SoC 包 | `LanaiPkg/LanaiPkg.dsc.inc` | SM8650（Snapdragon 8 Gen 3）对应 `LanaiPkg`，**不是** SM8550 的 `KailuaPkg` |
| 厂商目录 | `Platforms/ZTE/nt01Pkg` | 努比亚属中兴体系，复用 `Silicium-ACPI/Platforms/ZTE` 路径 |
| `PLATFORM_GUID` | `9BA94B63-BC87-44F2-B7AA-92A0505BE08A` | NT01 全新唯一 GUID（不与 `nx729jPkg` / `nx769jPkg` 冲突） |
| `FvNameGuid` | `3E8A450B-851C-4DCC-B86B-8530FDA3ABA4` | NT01 全新唯一 GUID |
| `uefi_fd.base` / `size` | `0xA7100000` / `0x300000` | 沿用 ZTE/Qualcomm SM8650 基线，严格要求输出恰好 3 MiB |
| `SOC_TYPE` | `2`（占位） | `2` = SM8650-AB (3.30 GHz)，`4` = SM8650-AC (3.40 GHz)，需实机确认 |
| GOP 分辨率 | `2880×1800×32`（占位） | 依据公开规格；需通过 `card0-DSI-1/modes` 核实方向 |
| Boot header version | `board.toml = 0` / `nt01.toml = 4` | 参考 `NX769J` 经验，首测用 v0 兼容 `unixnu bootimg` 校验；若 NT01 ABL 拒绝 v0，再切换 v4 |

## 已集成的 UniXNU 必需模块

DSC `[Components]` 与 FDF `FV.FvMain` 均已包含：

- `UniXNUPkg/Application/UniXNU/UniXNU.inf`
- `UniXNUPkg/Driver/UniXNUDxe/UniXNUDxe.inf`
- `UniXNUPkg/Driver/UniXNURamDiskDxe/UniXNURamDiskDxe.inf`（已映射 `HobLib` 与 `FdtLib`）
- `DarwinBootPkg/Driver/DarwinBoot.inf`
- `UniXNUPkg/Driver/AdvancedLogDxe/AdvancedLogDxe.inf`（已映射 `AdvancedLoggerAccessLib` 与 `QrEncoderLib`）

## 待关闭项（实战前必须完成）

1. 从 `NT01` 原厂 `uefi.img` 提取 vendor DXE 驱动并校验 `check-nt01-firmware.py --require-vendors`。
2. 从 `NT01` 原厂 `vendor_boot.img` 提取 DTB，用 `check-memory-map.py` 逐项验证并替换 `MemoryMapLib.c`，随后移除 `#define NT01_MEMORY_MAP_TEMPLATE 1`。
3. 核实 `PcdFrameBufferWidth/Height` 与 `splash_region` 地址。
4. 核实 `SOC_TYPE`（3.30 GHz vs 3.40 GHz）。
5. （Stage 2）若需 UEFI/macOS 下的 ACPI 启动，再补全 `Lanai` ACPI 表（XNU 仅读 ADT，不受 Kailua ACPI 影响）。
