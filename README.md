# UniXNU 设备适配 · 努比亚平板 Pro（NT01 / qvanise / PQ83P02）

本仓库是 [UniXNU](https://github.com/UniXNU/UniXNU) 的设备适配仓库，目标设备为**努比亚平板 Pro**（nubia Pad Pro NT01，代号 `qvanise`，型号 `PQ83P02`；Qualcomm SM8650 + Adreno 750，16 GiB LPDDR5X + 512 GiB UFS 4.0）。

当前仓库处于 **Stage 1（板级配置 + 内核构建链）**：包含 macOS 27.3（`26C62`）arm64e、**原生 16 KiB 页**、直连 UFS 启动链路的板级配置、构建脚本与离线校验。**目前尚未在真机上启动验证**；显示、GPU、音频、触控、Wi-Fi/蓝牙、相机等外设属于后续 Stage 2，**尚未为 qvanise 适配或验证**。

> 来源说明：仓库以 `breezeczz/UniXNU-caihong`（一加平板 Pro）为参考基准派生，沿用其目录结构、部分通用脚本与工具。`board.toml`、`qvanise-hardware.json` 中 qvanise 专属数值来自 2026-12-28 对该机 HyperOS 17 的只读采集（`/proc/iomem`、GPT、UFS sysfs），与参考机型不同的部分均已单独改写；参考基准中的外设功能（GPU 栈、显示、音频等）**不代表本仓库已实现或已验证**。

## 当前状态（截至 2026-12-29）

| 项目 | 状态 |
| --- | --- |
| Stage 1 离线自检（`scripts/verify_qvanise_stage1.py`） | 通过 |
| 离线门禁 `bash scripts/run_offline_gates.sh` | `OFFLINE_GATES_ALL_PASS`（`verify_ci_preflight.py` 267 项全部通过、`UNIXNU_MIRROR_IN_SYNC`） |
| 16 KiB 编译期常数审计 | 通过（`[arch] page_size = 16384`；`-DXNU_ARM64_16K_PAGES=1`、`CONFIG_XNU_NATIVE_CS_HASH_CACHE=n`） |
| 26C62 root policies | 已从 26C62 IPSW 生成并校验 OS / SystemOS / App 三个窗口（`scripts/policies/macos-27.3-26C62/`） |
| macOS runner 内核构建（`qvanise-macos-stage1.yml`） | **整条 workflow 已全绿**（run `52513564871`，head `46dc802`，kernel-only）：离线门禁、12 个归档、最终链接、`== kernel: prelink`、`scripts/report_prelink_values.py` 与日志上传全部 `success`；prelink 产出 `kernel.macho`（142,802,944 字节，`MH_FILESET`，16 KiB 页，`mapping_complete`，`unresolved closure references: 0`、`stubbed functions: 0`、`closure_members: 91`）。**产物哈希不是逐位可复现的**：两次内核源码完全相同的构建分别得到 `34ae77d7…` 与 `b24f3fda…`，因此不把它钉进 `board.toml` |
| `board.toml [kernel.prelink]` | 已按 26C62 原始 kernelcache 回填 `kernelcache_sha256 = 7e467fe7…` 与 `early_security_init = com.apple.driver.AppleMobileFileIntegrity=0xfffffe00098497a8`；runner 上的 prelink 已跑通并产出 `kernel.macho`（该 pin 是**输入** kernelcache 的哈希，产物哈希每次构建重新计算） |
| 82 GiB APFS Data 镜像 | 未生成。CI 输入已就绪（`QVANISE_DATA_VOLUME_UUID = 1634B45D-BE90-4896-8E22-33467D6AEE30`、`QVANISE_SEED_USER`、`QVANISE_SEED_PASSWORD` 均已配置），但生成需要只读挂载 26C62 系统卷（本地 DMG 14.4 GB）并在 macOS 上以 root 运行 `scripts/build_qvanise_data_image.py`；GitHub macOS runner 可用磁盘约 14 GB、release 资产单文件上限 2 GB，故该步骤不在 CI 中执行（workflow 默认 `build_data_image=false`）。该步骤产出的是**打包 seed**（`DBRDISK1`，文件仅数百 MB、逻辑 82 GiB），并以 `--user-stdin` 传入账户、显式开启 `--skip-setup` / `--auto-login` |
| 真机启动 | 未执行（未写 GPT、未刷写/擦除分区；设备保持 HyperOS 17） |

## 目标设备与已核实参数

参数来源：2026-12-28 对 HyperOS 17 的只读采集（ADB / KernelSU 读取 `/proc/iomem`、GPT、sysfs），记录在 `qvanise-hardware.json` 与 `board.toml`。

| 项 | 值 |
| --- | --- |
| SoC / GPU | SM8650（`soc_source = "sm8650"`）/ Adreno 750（`0x43051401`） |
| 内存 | 16 GiB LPDDR5X（HyperOS `MemTotal` 15,707,852 kB） |
| DRAM 地址布局 | 低 2 GiB `0x80000000..0xffffffff` + 30 GiB 地址空洞 `0x100000000..0x87fffffff` + 高 14 GiB `0x880000000..0xbffffffff`；`darwinboot-memory-size` / `owned_memory_size = 0x380000000`；`kern.maxvnodes = 227423`（保守值，待启动后校准） |
| `chip_id` | `8142` |
| UFS | UFS 4.0，SK Hynix `KLUFG4NHHB-F0G1`，6 LUN，queue depth 64，控制器 `0x1d84000` / ICE `0x1d88000` |
| 实机 GPT `userdata` | entry **12**，LBA `3302440..124002298`（4096 B/块，460.433 GiB） |
| 直连 UFS 100 GiB 规划（**未写入设备**） | `unixnu-boot` 1 GiB（`97787899..98050042`）/ `unixnu-root` 17 GiB（`98050043..102506490`）/ `unixnu-data` 82 GiB（`102506491..124002298`），自 `userdata` 尾部划出 |
| macOS 基线 | `UniversalMac_27.3_26C62_Restore.ipsw`（`26C62`）；原厂 k114cap `kernelcache.release.mac17j` 解压后 SHA-256 `7e467fe7…` 作为 `[ipsw]` 与 `[kernel.prelink]` 的 `kernelcache_sha256` 锁定 |
| ADT 身份 | `model = NT01`、`target-type = qvanise`、`target-sub-type = PQ83P02`、`compatible = nubia,qvanise`、`manufacturer = nubia` |

## 已实现内容（Stage 1）

- **板级配置 `board.toml`**：组件列表 `ArmDTPlatform`、`ArmCpu`、`SoftwareAES`、`AppleKeyStoreState`、`XnuPrelink`、`DarwinBoot`、`ShengUfs`、`RamBlock`、`QcomGeniSpi`、`GopFramebuffer`、`VerifiedRoot`；`[kernel] archives` 列出 12 个归档构建步骤（含 `build_pad_armcpu.py` 替代上游 `component:ArmCpu`）；`[kernel] patch_series` 包含 `arch` / `soc-series` / `os` / `device:patches/xnu/series` / `device:patches/xnu/edge-series`；`[payload] kernel_args` 为 75 项（`scripts/qvanise_kernel_args.py` 生成，`verify_qvanise_stage1.py` 校验一致）；`[root]` 6 项卷哈希 pin 与 26C62 一致。
- **内核配置**：`configs/qvanise_macos_defconfig`（板级选择器 `-DXNU_BOARD_QVANISE=1`、原生 16 KiB 页、直连 UFS `-DXNU_PAD_DIRECT_UFS=1`、`CONFIG_XNU_SOURCE_STORAGE_TABLES="userdata"`、`CONFIG_XNU_NATIVE_RAM_BLOCK=n`、`CONFIG_XNU_NATIVE_CS_HASH_CACHE=n`、`CONFIG_XNU_CRYPTO_BOOTSTRAP="source"`；Stage 1 的外设总开关保持 `n`）。
- **内核构建入口 `scripts/build_qvanise_kernel.py`**（仅 macOS runner；`--dry-run` 可离线检查）：预检 `qvanise_build_preflight.py` → `prepare_qvanise_kernelcache.py`（按需 HTTP Range 读取 26C62 IPSW 的 `kernelcache.release.mac17j`，BuildManifest sha384 + sha256 校验后解压）→ `unixnu defconfig` / `unixnu build kernel` → 依次执行 `[kernel] archives` 中的板级归档构建器。
- **板级归档与直连 UFS 适配**：
  - `scripts/build_pad_source_storage.py`：把上游存储源组合改写为 qvanise 直连 UFS 组合（存储源位于 `package/SourceStorage.cpp`、`SourceRootPolicies.cpp`、`SourceRootBinding.cpp`、`KernelSupport.c`、`DirectUfsData.inc`、`PadUfsMcq.inc`、`PadUfsIce.inc`、`PadDpuTables.inc`、`PadUfsSmmu.h`、`PadGunyahWatchdog.h`、`PadUfsBootTrace.inc` 等；对上游 `ShengUfs@31f953f` 已自带的 DPU writeback / poison latch 不再重复注入旧版覆盖层）。
  - `scripts/build_pad_armcpu.py` + `patches/armcpu/qvanise-spi-ipi-routes.patch`：qvanise 命名的 SPI/IPI 路由与深度睡眠 overlay（在 `ArmCpu@3c8744f` 上干净应用；它引入的 `qvanise_sleep_*` / `bcast_sleep_*` 符号在 Stage 1 由 `KernelSupport.c` 弱回退占位）。
  - 其余归档构建器：`scripts/build_pad_kernel_support.py`、`build_pad_pmgr.py`、`build_pad_watchdog.py`、`build_pad_display.py`、`build_pad_armdtplatform.py` 等，产物按 `board.toml` 的归档顺序链接进内核。
  - `package/KernelSupport.c`：Stage 1 的板级内核支持；其中以 `QVANISE_STAGE1_WEAK` 属性给出约 160 个占位弱符号，供尚未编译的 Stage-2 外设代码与 owner-root 门使用，**只保证 Stage-1 内核可链接，不代表对应功能可用**。
- **板级 XNU 补丁实际生效**：`device:patches/xnu/series` 与 `edge-series` 里的板级补丁代码由 `-DXNU_BOARD_QVANISE=1` 门控（`patches/xnu/qvanise-native-16k.patch` 将其转发进汇编 SFLAGS_GEN），该选择器已在 defconfig 中启用；`scripts/prelink_pad_kernel.py` 会校验内核编译记录中存在同一选择器。
- **26C62 root policies**：`scripts/policies/macos-27.3-26C62/{OS,SystemOS,App}/`（`manifest.header.bin` 544 B、`trusted-key.bin` 395 B、`verification.json`），由真实 26C62 IPSW 生成并经 C provider 校验，与 `[root]` 的 6 项 pin 一致。
- **ABI 夹具**：`scripts/abi-26C62/*.json` 均锁定原厂 kernelcache SHA-256，供归档构建器做 ABI 校验。
- **预链接工具**：`scripts/prelink_pad_kernel.py` 与 `tools/xnuprelink/`，在 runner 上完成 prelink 并生成包含真实 hash 的 `kernel.json` / 预链接报告；`scripts/report_prelink_values.py` 复核该记录（重算候选哈希、核对 `board.toml [kernel.prelink]` 的 kernelcache pin、要求 `mapping_complete`）并把摘要写入 `logs/prelink-report.json`。
- **离线门禁**：`scripts/verify_qvanise_stage1.py`、`verify_input_gaps.py`、`qvanise_adt_dram.py`、`prepare_qvanise_ufs_gpt.py`（只生成规划 JSON，不写盘）、`build_pad_kernel_support.py --check`、`build_qvanise_kernel.py --dry-run`、`verify_ci_preflight.py`（267 项守卫），统一入口为 `scripts/run_offline_gates.sh`。
- **CI workflow**：`.github/workflows/qvanise-macos-stage1.yml`（`workflow_dispatch` 手动触发，`runs-on: macos-26`，超时 120 分钟）：恢复私密输入与 donor 源码 → 离线门禁 → 16 KiB 直连 UFS 内核构建 → 可选 Data 镜像 / payload → `scripts/report_prelink_values.py` 复核并输出预链接结果 → 仅上传文本日志与 JSON 元数据。

## 尚未实现 / 明确限制

- **真机启动未验证**：尚无 qvanise 上的 macOS 启动记录；runner 已产出 prelink 候选 `kernel.macho`，但 prelink 报告自身标注 `runtime qualification: pending`、`loadable: false`（未在真机启动验证，构建日志亦提示 `Source kernel POST integrity field populated; runtime selftests are still required`）；`82 GiB` APFS Data 镜像尚未生成；设备 GPT 未改动、未刷写或擦除任何分区。
- **Stage 1 为让内核链接通过，owner-root 审计/信任门是关闭的**：`CONFIG_XNU_OWNER_ROOT_AUDIT` / `CONFIG_XNU_OWNER_ROOT_TRUST` 未启用，`native_owner_root_accepted` / `native_owner_root_mount_device` 由 `QVANISE_STAGE1_WEAK` 弱回退占位（返回“未认证” / `ENODEV`）。后果：**真机启动到挂载 root 时会被 `bsd_init.c` 的 rootvp 认证检查挡住**（`rootvp not authenticated after mounting`），不能把“CI 链接通过”当作“可直接启动”。后续要打开时须同时启用 `CONFIG_XNU_OWNER_ROOT_AUDIT=y` + `CONFIG_XNU_OWNER_ROOT_TRUST=y` + `CONFIG_XNU_SOURCE_STORAGE=y`，并补齐显示归档等私有输入，不能只加前两项。
- **Stage 2 外设未适配**：DPU / 面板（该机为 10.9 英寸 2880×1800 144 Hz，与参考基准的 3000×2120 面板不同）、Adreno 750 GPU / Metal 栈、音频（4 扬声器 + 3 麦克风）、触控 / 手写笔 / 键盘、WCN7850 Wi-Fi / 蓝牙、相机、USB、充电与温控均**未在 qvanise 上实现或验证**。仓库中保留的 `package/`、`patches/`、`tools/` 等外设代码来自参考基准，在 Stage 1 defconfig 下未启用（`CONFIG_XNU_NATIVE_LEGACY_DISPLAY` / `NATIVE_MOBILE_DISPLAY` / `QVANISE_PMGR` / `NATIVE_ADRENO` / `NATIVE_UFS` 均为 `n`），相关符号仅由弱回退占位，仅供后续 Stage 2 参考。
- **边缘补丁暂缺一项**：`patches/xnu/edge-series` 中的 `qvanise-volfs-union-fallback.patch` 因新基线 `bsd/vfs/vfs_lookup.c` 上下文变化暂时注释掉，尚未重新适配。
- **需要私有输入**：完整构建依赖私有 UniXNU 镜像、`QVANISE_PRIVATE_INPUTS_B64`、`UNIXNU_UNIQUE_CHIP_ID` 等 Secrets/Variables；Apple 系统镜像、固件二进制、设备私有密钥与厂商私有源码均不在本仓库中（见 `.gitignore`）。自行触发 CI 前需在仓库 Secrets 中配置这些值。
- 仓库不提供刷机、写分区或改写 GPT 的操作步骤；如自行在设备上执行相关操作，风险自负。

## 仓库结构

- [board.toml](board.toml)、[qvanise-hardware.json](qvanise-hardware.json)、[feeds.toml](feeds.toml)：板级配置、实机采集的硬件数据与上游组件源 pin。
- [configs/](configs/)：`qvanise_macos_defconfig`、`qvanise_storage_macos.config`。
- [dts/](dts/)：板级设备树源文件（配合 `scripts/qvanise_adt_dram.py` 修正 ADT 内存包络）。
- [package/](package/)：内核侧板级驱动源码与头文件（Stage 1 使用其中直连 UFS / 内核支持 / 看门狗 / 显示与时序相关文件；其余为参考基准保留的外设代码）。
- [scripts/](scripts/)：Stage 1 构建与校验脚本、`scripts/policies/macos-27.3-26C62/`（26C62 root policy）、`scripts/abi-26C62/`（ABI 夹具）、`scripts/run_offline_gates.sh`（离线门禁）。
- [patches/](patches/)、[drivers/](drivers/)、[firmware/](firmware/)、[toolchain/](toolchain/)、[tools/](tools/)、[kits/](kits/)：沿用参考基准的补丁/驱动/固件/工具目录，Stage 2 及后续使用。
- [.github/workflows/qvanise-macos-stage1.yml](.github/workflows/qvanise-macos-stage1.yml)：macOS runner 构建工作流。
- [logs/](logs/)：离线生成的适配记录与 GPT 规划 JSON。

## 本地离线校验

改动脚本、板级配置或 `package/` 之后，先在 Linux / WSL 运行与 CI 完全一致的离线门禁，再触发 runner 构建：

```sh
bash scripts/run_offline_gates.sh
# 预期末行：OFFLINE_GATES_ALL_PASS
```

CI 构建通过 GitHub Actions 页面手动触发（`qvanise-macos-stage1` → Run workflow），默认只构建内核（`build_data_image=false`）；Data 镜像与 payload 需补齐相应 Variables/Secrets 后再开启。

## 许可

本仓库以 **BSD-2-Clause-Patent** 开源，全文见 [LICENSE](LICENSE)。[LICENSES/UniXNU-BSD-2-Clause-Patent.txt](LICENSES/UniXNU-BSD-2-Clause-Patent.txt) 保留上游 UniXNU 的许可声明；各源码文件保留其 SPDX 标记（`BSD-2-Clause-Patent`、`MIT`、`Apache-2.0 WITH LLVM-exception`、`GPL-2.0-only` 等）。Apple 系统镜像、XNU 原厂源码、固件二进制等不在本仓库内，受各自原始许可约束。
