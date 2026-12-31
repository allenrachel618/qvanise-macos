# UniXNU-nt01 — 努比亚平板 Pro (NT01) 原生 macOS 27.3 移植仓库

面向 **努比亚平板 Pro（`NT01` / `PQ83P02` / `qvanise`，高通骁龙 8 Gen 3 / `SM8650`）** 的 **UniXNU Format 2** 设备仓库，目标系统为 **macOS 27.3（`26C5035r`，`arm64e`）**，通过 **GitHub Actions `macos-26` 云编译** 构建。

> **当前阶段说明（重要）**：本仓库已完成 **Stage 1 全套代码、UEFI 平台包骨架（`LanaiPkg`）、只读硬件采集/回填脚本、静态校验及 GitHub Actions 云编译工作流**。遵循 UniXNU 规范，**所有尚未实机测量的硬件值（GPT `userdata` 边界、`splash_region`、面板方向、`SOC_TYPE`、原厂 DXE 与 DTB）均未编造**，需在准备真机测试前通过 `scripts/collect-device-inputs.sh` 只读采集回填。

| 项目 | 数值 |
| --- | --- |
| 设备 | 努比亚平板 Pro（nubia Pad Pro） |
| 内部型号 / 代号 | `NT01` / `PQ83P02` / `qvanise` |
| SoC | Qualcomm SM8650（Snapdragon 8 Gen 3，`LanaiPkg`） |
| 目标系统 | `macos-27.3-26C5035r`（`arm64e`，`xnu-12377.121.6`） |
| 页表模式 | 默认 16 KiB CPU + 4 KiB GPU 混合（可选 `--page-size 4k`） |
| 公开屏幕规格 | 10.9" `2880×1800` 144Hz IPS（实机方向待 `card0-DSI-1/modes` 核实） |
| 启动链 | Android ABL → `uefi-nt01` (`SILICIUM_UEFI.fd`) → `DarwinBoot` → XNU → macOS 27.3 |

## 仓库内容

- [`board.toml`](board.toml)：UniXNU Format 2 设备配置（Stage 1 可云编译核心组件集）
- [`configs/companion-pins.toml`](configs/companion-pins.toml)：锁定的 `UniXNU` / `uefi-sheng` / `UniXNU-sm8550-common` 提交
- [`configs/nt01_macos_defconfig`](configs/nt01_macos_defconfig) / [`nt01_macos_4k_defconfig`](configs/nt01_macos_4k_defconfig)：16K 混合与 4K 回退配置
- [`dts/nt01.dts`](dts/nt01.dts)：SM8650（`2×A520 + 5×A720 + 1×X4`）硬件设备树
- [`firmware/`](firmware/)：待叠加至 `UniXNU/uefi-sheng` 的 `Platforms/ZTE/nt01Pkg`（`LanaiPkg` + 全新唯一 GUID + UniXNU/DarwinBoot/AdvancedLogDxe）
- [`.github/workflows/build-macos.yml`](.github/workflows/build-macos.yml)：分阶段云编译工作流（`check` / `kernel` / `package` / `firmware` / `kernel-and-package` / `full`）
- [`.github/workflows/package.yml`](.github/workflows/package.yml)：标准 `scripts/package.sh` 云打包入口
- [`.github/workflows/porting-record.yml`](.github/workflows/porting-record.yml)：官方 `porting.toml` 校验工作流
- [`scripts/`](scripts/)：只读采集、原厂 DXE/DTB 提取、安全回填、内存映射校验、全仓一致性检查与标准 `package.sh`
- [`docs/DEVICE-INPUTS.md`](docs/DEVICE-INPUTS.md)：实机只读采集与回填步骤
- [`docs/UEFI-FIRMWARE.md`](docs/UEFI-FIRMWARE.md)：`uefi-nt01` 架构说明与待关闭项
- [`docs/FLASHING.md`](docs/FLASHING.md)：后续 `fastboot boot` 零写入测试与双系统分区注意事项

## 立即开始云编译（无需碰设备）

1. 在 GitHub 创建一个**私有仓库**（例如 `<你>/UniXNU-nt01`），将本目录推送到 `main`：
   ```sh
   git remote add origin https://github.com/<你>/UniXNU-nt01.git
   git push -u origin main
   ```
2. 推送后 **Static & Porting Record Check** 会在 `ubuntu-latest` 上自动运行。
3. 打开 **Actions → NT01 macOS Cloud Build → Run workflow**：
   - 第一次建议选 `mode = kernel`（**无需任何 Secret 或原厂固件**，直接在 `macos-26` + Xcode 26 编译 XNU `macOS 27.3 arm64e` 内核并完成 prelink）。
   - 第二次选 `mode = package` 或 `kernel-and-package`（编译 `UniXNUPkg` 与 `DarwinBoot`）。
   - 准备好原厂 `uefi.img` 与 `vendor_boot.img` 并配置私有 Secret（`NT01_UEFI_IMG_URL`、`NT01_VENDOR_BOOT_IMG_URL`、`UNIXNU_UNIQUE_CHIP_ID`、`UNIXNU_LAB_PASSWORD`）后，再运行 `mode = firmware` 或 `mode = full`。

## 本地静态校验（Windows / Linux / macOS 通用）

```sh
python scripts/check-repository.py
python -m unittest scripts/test_check_memory_map.py -v
python ../refs/UniXNU/scripts/porting-record.py check --device .
```

## 风险提示

- 在完成实机只读采集并消除 `MemoryMapLib.c` 的 `NT01_MEMORY_MAP_TEMPLATE` 标记和 `board.toml [userdata]` 的 `0` 占位之前，**禁止刷机或向设备写入任何镜像**。
- `upload_images=true` 仅允许在**私有仓库**开启；衍生自 Apple IPSW 或中兴原厂固件的二进制文件绝不可公开发布。
