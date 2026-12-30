# 努比亚平板 Pro（NT01 / qvanise）macOS 27.3 移植

本仓库是 **nubia Pad Pro（代号 `qvanise`，型号 `PQ83P02`）** 的 **macOS 27.3（26C62 / 构建 26C5035r）arm64e、原生 16 KiB 页**移植项目，基于 UniXNU 生态（`uefi-sheng` / Mu-Silicium UEFI 引导链 + DarwinBoot + XNU）构建。

> **当前最新里程碑（2026-12-30）**：已在 **NT01 真机**上通过单次 `fastboot boot`（纯内存 RAM 启动，不刷写任何分区）跑通
> `BootShim → UEFI SEC/DXE → BDS 内核加载器 → DarwinBoot → ExitBootServices → XNU 内核入口`，
> **XNU 内核已在真机屏幕上输出启动日志**，顺利执行到 `corecrypto`（FIPSPOST 自检全过）、AMFI / Sandbox / EndpointSecurity 策略加载和外部信任缓存加载完成，随后进入 `PE_lockdown_iokit()` / `bsd_init()`（根文件系统挂载与用户态引导阶段）调试中。

---

## 1. 目标硬件

| 项目 | 参数 |
| --- | --- |
| 设备 | nubia Pad Pro（NT01 / `qvanise` / `PQ83P02`） |
| SoC | Qualcomm SM8650（骁龙 8 Gen 3，`pineapple`） |
| GPU | Adreno 750 |
| 内存 / 存储 | 16 GiB LPDDR5X / 512 GiB UFS 4.0 |
| 原厂系统 | HyperOS（Android 17），bootloader 已解锁 |
| `boot_a` / `boot_b` 分区 | **仅 96 MiB（`0x6000000`）**——所有测试镜像只做 `fastboot boot` 内存启动，**绝不刷入 boot 分区** |

## 2. 当前验证状态（2026-12-30）

| 环节 | 状态 |
| --- | --- |
| 离线预检与门禁（`scripts/verify_ci_preflight.py` 等 7 项） | 331/331 通过 |
| 16 KiB 页内核编译（`build_qvanise_kernel.py`） | 通过 |
| Stage-2 直连 UFS 内核（`build_pad_storage_kernel.py --direct-ufs`） | 通过（`mapping_complete=True`，`_qvanise_pmgr_run` 符号已确认链接进 `kernel.macho`） |
| Runtime trust bundle（`build_pad_storage_runtime.py --direct-ufs`） | 通过 |
| Payload FAT（`build_pad_storage_payload.py --direct-ufs`） | 通过 |
| macOS 原生 APFS Data seed（`hdiutil` + `ditto` + `ipsw`/`aea` 解密 IPSW 系统卷） | 已在原生 macOS 生成 82 GiB 逻辑大小的打包 seed 并通过元数据校验 |
| 原生 UEFI 固件（含真正编译的 `DarwinBoot.efi`）与 `bootimg` 自校验 | 通过 |
| 真机 RAM 启动至 XNU 内核并打印屏幕启动日志 | **已验证**（约 1 秒内推进到外部信任缓存加载完毕与 `kernel_do_post`） |
| 根文件系统挂载 / 进入用户态 launchd | **调试中**（当前正在补齐 `kernel.macho.initrd` ramdisk / IPSW 根卷，并对内核 panic 路径做屏幕冻结诊断） |
| 触控、Wi-Fi/蓝牙、音频、相机、充电等外设完整验证 | 尚未完成，待内核进入用户态后逐项推进 |

### 关于「根文件系统 / IPSW」的当前排查
目前 RAM 启动包内 FAT 仅包含 `kernel.macho`、`.adt`、`.trustcache`、`.vroot` 和 `unixnu.toml`，**尚未包含 `kernel.macho.initrd` 根 ramdisk**，且平板 UFS 上也未写入 macOS 系统卷（启动参数带 `native-ufs-root=1`）。因此当前内核运行到 `bsd_init()` 附近时的复位现象高度怀疑与**缺少可挂载的 macOS 根文件系统（ramdisk 或 UFS APFS 卷）**有关，正在用内核启动阶段日志与 panic 屏幕冻结补丁精确定位。

## 3. 构建环境说明

本项目镜像构建在 **Apple Silicon Mac（原生 arm64 macOS，非 Intel runner）** 上进行。当前使用 Mac mini（M4 Max）原生编译验证通过的环境：

- macOS 27.x（Apple Silicon），Xcode 27.2（`DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer`）
- Python 3.13
- Homebrew（`/opt/homebrew`）：`llvm`、`lld`、`mtools`、`dosfstools`、`dtc`、`cmake`、`ninja`、`pkgconf`、`zstd`、`bison`、`lzfse`、`nasm`、`acpica` 及 `ipsw` 工具
- 访问苹果 IPSW 内加密系统卷时使用 macOS 原生 `/usr/bin/aea`（Linux/WSL 无法原生完成 `aea` 解密和 APFS `ditto` 打包）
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

### RAM 启动镜像容器要点（NT01 实测结论）

- NT01 的 ABL 实测稳定接受 **UniXNU 原生 `bootimg.py` 生成的 Android boot header v4 + gzip 压缩 kernel 段**容器。
- 为控制在几十 MB（小于 96 MiB boot 分区大小，适合 `fastboot boot` 内存加载），FAT 使用 UniXNU 原生 **`uefi-chunks`（`UNXNFAT1`，按 1 MiB 独立 `TianoCompress` 分块压缩）** 并开启 **`embed_ramdisk_in_kernel`** 拼接在 `BootShim + UEFI FD` 之后：
  - `BootShim` 自动识别尾部 `UNXNFAT1` 并将包地址写入邮箱；
  - UEFI `Nt01XnuBoot` 通过自有 `BlockIo` 回调**按需解压 1 MiB 分块**挂载 FAT，无需在 UEFI 堆中解压整块 1 GiB 镜像。
- 未压缩裸 kernel 或非标准手工容器在 NT01 ABL 上可能出现 `Booting OKAY` 后数秒内退回 fastboot，**不建议绕过 `bootimg.py` 自行拼装 Boot header v2 容器**。

## 5. 安全边界与硬约束

- 在本机做真机验证时，**只执行经授权的单次 `fastboot boot`（纯内存启动）**；不主动 `fastboot flash` 刷写分区、不 `erase`、不切槽、不修改 GPT、不改动工程 ABL。
- 不在未单独明确授权的情况下往 UFS 写入 macOS 系统卷或 Data 卷。
- 后续面向普通用户的正式安装包会要求**屏幕端物理确认 + 写盘前自动备份 GPT / boot** 后才执行写盘。

## 6. 发行包规划

计划参考 [yzddmr6/onepluspad-2pro-macos](https://github.com/yzddmr6/onepluspad-2pro-macos) 的小包发行思路：

- GitHub Release **只发自编译的小体积组件**（`prebuilt-*.tar.zst` + `manifest.json` + `SHA256SUMS` + 引导安装器），**不上传任何 Apple 版权文件**；
- 电脑端仅做一次 `fastboot boot installer.img` 内存启动，后续文件下载（从 Release 拉取预构建包、从 Apple 官方 CDN 拉取系统文件并核对哈希）和本地组装均在平板端或受控安装流程中完成。

## 7. 相关仓库

- **本仓库**：`allenrachel618/qvanise-macos`（NT01 macOS 27.3 移植）
- **iPadOS 线仓库**：[`allenrachel618/qvanise-ipados`](https://github.com/allenrachel618/qvanise-ipados)（目标 iPadOS 27.0.1 `24A446`，将在 macOS 线跑通后独立推进）

## 8. 致谢与参考

- UniXNU 项目及 `Mu-Silicium` / `uefi-sheng`（UEFI / BootShim / Mu 固件基础设施）
- `xin1104/oneplus-pad-pro-macos` 与 `breezeczz/UniXNU-caihong`（同代骁龙平板 macOS 移植参考与脚本起点）
- `VeloXNU/UniXNU-qvanise`（NT01 板级适配参考；注意上游部分 `main` 配置实为 sheng SM8550 板，使用需区分）
- `yzddmr6/onepluspad-2pro-macos`（`installer.img` 与预编译小包发行模式参考）
