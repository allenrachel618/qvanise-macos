# 努比亚平板 Pro（NT01 / qvanise）macOS 27.3 移植

> 联系方式 / Contact：1017014456@qq.com

本仓库是 **nubia Pad Pro（代号 `qvanise`，型号 `PQ83P02`，工程名 `NT01`）** 的 **macOS 27.3（arm64e，原生 16 KiB 页）** 移植项目，基于 UniXNU 生态（`Mu-Silicium` / `uefi-sheng` UEFI 引导链 + `BootShim` + `DarwinBoot` + XNU）构建。

> **当前最新里程碑（2026-12-30 真机实测）**：
> 在 **NT01 真机**（16 GiB RAM / 512 GiB UFS）上通过单次 `fastboot boot`（纯内存 RAM 启动，不刷写 `boot` 分区）：
> 1. 跑通 `BootShim → UEFI → DarwinBoot → ExitBootServices → XNU`，内核在屏幕完整输出启动日志；
> 2. 通过早期 `corecrypto` 自检、AMFI / Sandbox / EndpointSecurity 策略与外部信任缓存加载；
> 3. **SM8650 八核拓扑全部启用运行**（2× Cortex-A520 E 核 + 5× Cortex-A720 P 核 + 1× Cortex-X4 P 核）；
> 4. **从平板本地 UFS 成功挂载 macOS APFS 根 System 卷（`fsck_apfs` 校验干净、挂载返回 0）以及 Data 数据卷**，并挂载 owner `apfs_boot_util` 替代 shim 通过 `mount-phase-1`；
> 5. **成功启动 `/sbin/launchd` 进入多用户进程引导阶段**（launchd 持续拉起后台服务，屏幕日志中进程 PID 已超过 300～500+，运行十余分钟不重启）。
>
> 目前正在做最后一段用户态兼容收尾：AMFI 启动约束（Launch Constraints）与 Darwin 26 `_posix_spawnattr`（`0x100` 字节布局）转换适配（部分守护进程通过 `xpcproxy` 启动时返回 `EX_CONFIG` / 退出码 78），以及后续图形显示接管（WindowServer / IOMobileFramebuffer / 背光）。

---

## 1. 目标硬件

| 项目 | 参数 |
| --- | --- |
| 设备 | nubia Pad Pro（NT01 / `qvanise` / `PQ83P02`） |
| SoC | Qualcomm SM8650（骁龙 8 Gen 3，`pineapple`） |
| CPU 拓扑 | 8 核：CPU0–1 `cortex-a520`（E）、CPU2–6 `cortex-a720`（P）、CPU7 `cortex-x4`（P） |
| GPU | Adreno 750 |
| 内存 / 存储 | 16 GiB LPDDR5X / 512 GiB UFS 4.0（`sda` 物理扇区/LBA 单位 4096 B） |
| 屏幕 | 原生 1800×2880 竖屏（GOP 帧缓冲基址 `0xE3940000`） |
| 原厂系统 | HyperOS（Android），bootloader 已解锁（`unlocked: yes`） |
| `boot_a` / `boot_b` 分区 | **仅 96 MiB**——测试镜像只用 `fastboot boot` 纯内存启动（镜像控制在约 41 MB） |

## 2. 当前验证状态（2026-12-30）

| 环节 | 状态 |
| --- | --- |
| 16 KiB 页内核与 Stage-2 直连 UFS 驱动编译 | 通过（`mapping_complete=True`） |
| 原生 UEFI 固件（含编译的 `DarwinBoot.efi`）与 `bootimg` v4 打包 | 通过 |
| 真机 RAM 启动（`fastboot boot`）至 XNU 内核并输出屏幕日志 | **已验证** |
| 8 核 CPU 拓扑与多核启动（`cpus=8`） | **已验证**（需 DTS `cpu@0..700` 全部 `status = "okay"` 使 ADT `/cpus` 包含 8 个节点） |
| UFS 本地根 System 卷挂载（APFS + `fsck_apfs` + VerifiedRoot / `SHNGROOT`） | **已验证成功** |
| owner Data 卷挂载（`/private/var` APFS）与 firmlinks | **已验证成功** |
| `/sbin/launchd` 启动与多用户进程拉起（PID 300–500+） | **已验证进入用户态** |
| `apfs-boot-shim=1`（owner `apfs_boot_util` 跳过不存在的 VM/xART 角色卷） | **已验证生效**（通过 `GpuAddon` 附件包 + owner trust cache CDHash 注入提供） |
| AMFI 启动约束 / Darwin 26 `posix_spawnattr` 适配 | **调试中**（内核补齐 `psa_from_darwin26` `0x100` 结构转换后验证中） |
| WindowServer / 图形界面桌面 / 触控 / Wi-Fi 等 | 待内核用户态稳定后逐项验证 |

### 真机调试过程中已定位并解决的关键坑（供同机参考）

1. **容器格式铁律**：NT01 ABL 只接受 UniXNU 原生 `bootimg.py` 生成的 **v4 + gzip + `uefi-chunks`** 容器；自制 Boot header v2 容器会 `Booting OKAY` 后几秒内退回 fastboot。
2. **FAT 邮箱映射**：BootShim 把 `UNXNFAT1` 包地址写入邮箱，UEFI `Nt01XnuBoot` 必须确认邮箱地址所在页已建立内存映射并做按需 1 MiB 分块解压，避免 UEFI 堆分配巨大连续内存。
3. **PMIC 硬件看门狗导致冻结失效**：平台驱动内置多层看门狗（外部 PMIC 硬件看门狗 40 s 硬复位、每核定时器看门狗、Gunyah 看门狗 + Bark 中断，以及 panic 时追加的 10 s PMIC 紧急复位）。仅在内核 `kdp_machine_reboot_type` 里写死循环无法阻止硬件断电复位；做 panic 取证需在关看门狗后冻结在 `PEHaltRestart` 阶段，并把 panic 字符串写到屏幕控制台。
4. **单核设备树 + `cpus=8` 引发 `recount_track_cpu` 越界 panic**：若 DTS 将 7 个副核标为 `status = "disabled"`，`topology_info.num_cpus` 只有 1，能耗统计 zone 只按 1 核分配 56 字节；一旦传 `cpus=8` 多核运行，`recount` 按 `processor->cpu_id` 写 `tracks[]` 越界，触发 `zalloc` 报 `[recount_track_cpu]: element modified after free` panic。解决方法：DTS 八个 CPU 节点全部设为 `status = "okay"`（DTS 需含 `psci { compatible = "arm,psci-1.0"; method = "smc"; };` 节点）。
5. **只读根容器与角色卷**：macOS 原版 `apfs_boot_util` 会尝试挂载 VM、Update、xART（role 256）等角色卷，导致 `mount-phase-1` 失败退出 SIGABRT。需通过 `GpuAddon` 携带 owner 版 `bootshim/apfs_boot_util`（直接返回 0）并配合 `apfs-boot-shim=1` 联合挂载覆盖，同时将二进制 CDHash 追加进 owner trust cache。
6. **启动参数避坑**：`offline-mobile-graphics-client=1` 在 macOS 27.3 上容易触发 `IOUserClient2022` panic（只保留 `offline-mobile-graphics-load=1` 和 `offline-legacy-*`）；`disable-watchdogd=1`、`cs-lazy=1`、`vmm-present=1` 有助于避开无 Apple SEP 环境下的早期 AMFI/watchdog 问题。

### 测试机 UFS 存储分区说明（512 GiB 版本）

为让 XNU 从本地 UFS 直接挂载根与数据卷，测试机在本机 `userdata` 尾部划出专用空间（仅针对 512 GiB 机型，LBA 单位为 4096 B）：
- `userdata` 经 F2FS 在线缩容后保留约 **153.6 GiB**（`LBA 3302440..43569919`）；
- 新增 `unixnu-boot`（1 GiB）、`unixnu-root`（17 GiB，写 `SHNGROOT` 容器）、`unixnu-data`（288 GiB，写入 APFS Data 卷）三个 GPT 分区，供 macOS 使用约 **306 GiB**（受驱动约束 `unixnu-data` 末 LBA 钉在 `123785983`）。

> 注：写 GPT / 缩容属于**有数据风险的操作**，需事先离线备份完整 GPT 主/备表并明确授权；日常内核镜像验证仍优先使用纯 RAM `fastboot boot`，不刷写 `boot` 分区。HyperOS 系统分区（`super`、`boot`、`vendor_boot` 等）完全未改动。

## 3. 构建环境说明

本项目镜像构建在 **Apple Silicon Mac（原生 arm64 macOS，非 Intel runner）** 上进行。当前使用 Mac mini（M4 Max）原生编译验证通过的环境：

- macOS 27.x（Apple Silicon），Xcode 27.2（`DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer`）
- Python 3.13
- Homebrew（`/opt/homebrew`）：`llvm`、`lld`、`mtools`、`dosfstools`、`dtc`、`cmake`、`ninja`、`pkgconf`、`zstd`、`bison`、`lzfse`、`nasm`、`acpica` 及 `ipsw` 工具
- 访问苹果 IPSW 内加密系统卷时使用 macOS 原生 `/usr/bin/aea`（Linux/WSL 无法原生完成 `aea` 解密和 APFS `ditto` 打包）
- 内核 / 用户态基线说明：内核 OS profile 为 `macos-27.3-26C5035r`（带 `26C62` prelink ABI 适配），IPSW 根文件系统基线为 `UniversalMac_27.3_26C62_Restore.ipsw`（`26C62`）
- 私有 UniXNU 核心源码与私有输入不提交到本公开仓库；不要向仓库提交任何 Apple 版权 IPSW / DMG 二进制文件、设备唯一芯片 ID 或访问令牌。

## 4. 核心构建命令（在 macOS 主机上）

```bash
export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
export UNIXNU_ROOT=/path/to/UniXNU
export UNIXNU_DEVICE="$(pwd)"
export UNIXNU_PAD_DIRECT_UFS=1

# 1. 离线门禁
python3 scripts/verify_ci_preflight.py

# 2. 16 KiB 基线内核
python3 scripts/build_qvanise_kernel.py

# 3. Stage-2 存储内核 + runtime trust + payload FAT
python3 scripts/build_pad_storage_kernel.py --direct-ufs
python3 scripts/build_pad_storage_runtime.py --direct-ufs
python3 scripts/build_pad_storage_payload.py --direct-ufs
```

## 5. 安全边界与硬约束

- 常规真机迭代测试**只执行经授权的单次 `fastboot boot`（纯内存启动）**；不主动 `fastboot flash` 刷写 `boot` 分区、不 `erase`、不切槽、不改动工程 ABL。
- 写 UFS 分区 / 修改 GPT 只在单独明确授权、完成完整 GPT 备份并确认回滚脚本可用后执行。
- 后续面向普通用户的正式安装包会要求**屏幕端物理确认 + 写盘前自动备份 GPT / boot** 后才执行写盘。

## 6. 发行包规划

计划参考 [yzddmr6/onepluspad-2pro-macos](https://github.com/yzddmr6/onepluspad-2pro-macos) 的小包发行思路：

- GitHub Release **只发自编译的小体积组件**（`prebuilt-*.tar.zst` + `manifest.json` + `SHA256SUMS` + 引导安装器），**不上传任何 Apple 版权文件**；
- 电脑端仅做一次 `fastboot boot installer.img` 内存启动，后续文件下载（从 Release 拉取预构建包、从 Apple 官方 CDN 拉取系统文件并核对哈希）和本地组装均在平板端或受控安装流程中完成。

## 7. 相关仓库

- **本仓库**：`allenrachel618/qvanise-macos`（NT01 macOS 27.3 移植）
- **iPadOS 线仓库**：[`allenrachel618/qvanise-ipados`](https://github.com/allenrachel618/qvanise-ipados)（目标 iPadOS 27.0.1 `24A446`，将在 macOS 线稳定后独立推进）

## 8. 致谢与参考

- UniXNU 项目及 `Mu-Silicium` / `uefi-sheng`（UEFI / BootShim / Mu 固件基础设施）
- `xin1104/oneplus-pad-pro-macos` 与 `breezeczz/UniXNU-caihong`（同代骁龙平板 macOS 移植参考与脚本起点）
- [`kaoyu726-alt/UniXNU-nt01`](https://github.com/kaoyu726-alt/UniXNU-nt01)（NT01 SM8650 macOS 27.3 独立移植线，提供 `offline-mobile-graphics-client`、Darwin 26 `posix_spawnattr` / PSCI idle / AMFI 参数等宝贵实测经验；注意其测试机为 8G+256G，分区 LBA 与内存图不可直接照搬）
- `VeloXNU/UniXNU-qvanise`（NT01 板级适配参考；注意上游部分 `main` 配置实为 sheng SM8550 板，使用需区分）
- `yzddmr6/onepluspad-2pro-macos`（`installer.img` 与预编译小包发行模式参考）

## 联系方式

如有适配建议、问题反馈或合作交流，欢迎邮件联系：**1017014456@qq.com**
