# NT01 16 GiB 真机桌面验证记录与 Stage 0 交接（2026-12-31）

## 1. 本日真机已验证结论（平板为 16 GiB RAM SKU）

- **启动链硬性前提**：
  - `DarwinBoot` 必须使用 UniXNU 锁定的 gitlink **`28bf7ae`**（`BLOCK_SIZE = SIZE_32MB`），不能用旧版 `980cb3c`（`SIZE_2MB`）。旧固件在 16 KiB 页 TTBR1 L2 块映射下会在 `msr SCTLR_EL1` 后立刻静默卡死（无 panic 输出）。使用 `28bf7ae` 重新 `unixnu build firmware` 后即可正常引导。
  - NT01 ABL 只接受带 `AVB0` + `AVBf` 的 96 MiB（`100,663,296` B）v4 镜像（用 `scripts/sign-nt01-boot-avb.py` 或继承 AVB 属性封尾的 `boot-hook.py` 封装）。不带 AVBf 的普通 boot.img 会 Load Error 或秒退循环。
- **本机已落盘的 macOS 分区（GPT 标签，非原厂标签）**：
  - `sda14` 标签为 **`unixnu-root`**（容量 17.00 GiB）：写入了本地解密 26C5035r IPSW 打包的 `SHNGROOT` v2 根卷（大小 `17,603,493,888` B，sha256 `35b1c581c7074c626b4b3750af93901a988425e42671f1aaeafd7fd6e13de199`）。
  - Data 持久卷标签为 **`unixnu-data`**：内核参数配 `root-partition=unixnu-root data-partition=unixnu-data data-persist=2`。
  - 默认 `kernel_args` **不得包含 `data-reset=1`**（只在 `[payload.install]` `confirm_args` 首次初始化时携带）。每次带 `data-reset=1` 重启都会把 Data 清回种子初始状态。
- **无键盘进入桌面的关键参数：`aks-screen-lock=0`**：
  - 种子本身已用 `make-macos-data-seed.py --auto-login` 写入 `autoLoginUser=unixnu` 和 `/etc/kcpassword`（默认密码 `password`）。
  - 但无物理键盘时 macOS AKS 会触发软锁屏（`autoLoginUserScreenLocked`）弹出密码界面，且平板无 iOS 式自动弹出软键盘。
  - 在默认项加 `aks-screen-lock=0` 后，真机 15:45 实测跳过软锁屏直接自动登录进入桌面，**触摸正常可用**（触摸本来就好，之前只是被锁屏挡住）。镜像 FAT 中 `gpuaddon` 还放入了开机自启脚本把系统语言设为简体中文（`zh-Hans-CN`），中文桌面已实机生效。
- **设备树与启动参数组合说明**：
  - 本日首次进桌面的 `boot-fixed32m-t16b.img` 参数里带了 `window-auto=0`，因此当时使用的是 `owned_memory_size = 0x180000000`（6 GiB 高内存窗口）+ Bank-0 DXE Heap 吸收的保守组合（约 6.35 GiB）。
  - 本次提交合入了 `aeasy88` 的 `c177aed` 16 GiB SKU 内存图修正（`MemoryMapLib.c` 14 GiB 高位四段 + `Nt01Hardware.h` + 内存图检查脚本），默认 `kernel_args` **不加 `window-auto=0`**，让 DarwinBoot（默认开启 window-auto）自动拓宽到 14 GiB 高位窗口；这个 14 GiB 组合尚未在本机单独重测，若需复现已验证的保守窗口，显式加 `window-auto=0` 即可。
- **性能/外设实测计数（来自内核 `kern.nt01_perf_diag`）**：
  - CPU：`CPU=2265/2956/3302/3148`（`cpufreq=4` 已生效，频率正常），温度 `T=86/61`（CPU 86°C，GPU 61°C，存在热压力）；帧统计 `FL=503us CP=2736us MAX=7703us`（GOP 显示仍走 CPU 拷贝/旋转路径，`COPYN` 逐帧增长；DPU 零拷贝直出尚未接入）。
  - GPU：报告采样瞬时 `GPU=366MHz(L3,D64)`（空闲 DVFS 低档）；Metal 插件 `/System/Library/Extensions/NativeAdrenoMetal.bundle` 已在，`Nt01GpuProbe` 发布 `MetalPluginName=NativeAdrenoMetal`。
  - ADSP / 电池：`AD=13`（`Nt01AdspProbe` 枚举 `StChannel=13`，ADSP 与 GLINK 已完全启动），电池 `100%/1496mA`（`adsp=2` 生效）。
  - Wi-Fi：`wifi=2` 时 PCIe0 链路已认到 WCN7850（`0x110717CB` = `17cb:1107`），停在状态 13；源码 `Nt01WifiProbe.cpp` 仅当 `wifi>=3` 才调用 `nt01_wifi_runtime_start()` 启动 Ath12k 运行时（上游标注 `hardware_verified: false`）。
  - 蓝牙：`package/Nt01BluetoothProbe.cpp` 当前只是**只读探测**（`bluetooth=1`），尚未实现完整蓝牙协议栈，系统蓝牙开关打不开属预期。
  - 软键盘：系统自带 Accessibility Keyboard 在本移植上未能正常弹出/工作；Erhai 项目的 `ErhaiTouchKeyboard`（虚拟 HID 键盘）可作为后续参考。

## 2. 下一阶段：学习一加平板 2 Pro（erhai）Stage 0 开机菜单模式

用户希望“每次开机在屏幕上选安卓还是 macOS”，不需要在运行中切槽。下方为完整、可直接交给新会话执行的 Stage 0 移植指令全文。

---

# 任务：把一加平板 2 Pro（erhai）的 Stage 0 开机选系统模式移植到 NT01，并跑出纯内存可测的启动镜像

## 0. 你的目标与交付物
让努比亚平板 Pro（NT01 / qvanise / SM8650-AB）拥有类似一加平板 2 Pro（开源项目 `https://github.com/yzddmr6/onepluspad-2pro-macos`，代号 `erhai`）的启动体验：
- 每次按电源开机/重启，**先运行一段 Stage 0 小程序**：它读取 PMIC SDAM2 中的一次性启动请求 + 音量键状态，然后启动板级 UEFI 进入图形启动菜单（或按一次性请求直接跳转指定目标）。
- 用户在开机菜单里可以选择进 **macOS 27** 或 **Android (HyperOS)**：
  - 选 macOS：走原有 UniXNU UEFI / DarwinBoot 进我们已验证进桌面的 macOS。
  - 选 Android：Stage 0 **直接跳回镜像里跟在 Stage 0 后面的原厂安卓内核**启动 HyperOS（依靠 `boot-hook.py --android` 的原厂内核 hook 机制，不写 `boot_a`、不切槽、不改 GPT）。
- 支持通过 PMIC SDAM2 的 2 字节一次性请求 `[target, ~target]` 从系统内指定“下一次重启进哪个系统/停在菜单”（Stage 0 读取后会自动清零，严格一次性）。target 编号：`1=ANDROID`、`2=MACOS`、`4=MENU(停在菜单)`、`5=FASTBOOT`（定义见 Erhai 的 `boot/stage0/handoff.h`）。
- 交付物分阶段：**第一阶段（必须完成）** 是产出可通过 `fastboot boot` 纯内存启动验证的 96 MiB AVB 镜像，并在平板上实测“选 macOS 能进桌面、选 Android 能进 HyperOS 桌面”；**第二阶段（需用户单独明确授权）** 才把该镜像持久化到 `boot_a` 分区实现免电脑开机选系统。

---

## 1. 本机已备好的参考资料与关键文件路径（直接用，不要重写已有工具）
1. **已下载到本地的一加 Stage 0 / hook 资料目录**（Windows 路径，WSL 前缀 `/mnt/c/...`）：
   `<LOCAL_WORKSPACE>\macos-qvanise\refs\oneplus-erhai-boot\`
   里面有：
   - `boot-hook.py`（46 KB，完整官方脚本：把 Stage 0 + UEFI hook 到原厂 v4 `boot.img` 上，继承原厂 AVB `os_version`/`security_patch` 属性，封 `AVB0`+`AVBf` 到 `boot_bytes` 大小）
   - `ARCHITECTURE.md`（官方架构说明中文全文）
   - `erhai-board.toml`（一加参数表，注意只能参考字段名，硬件数值不能照抄）
   - `erhai-build.py`（`tools/build` 全文，搜 `stage0` 函数看官方怎么调 make）
   - `stage0-Makefile`（`boot/stage0/Makefile`，独立无依赖，支持 clang `--target=aarch64-none-elf` 编成扁平 `stage0.bin`）
   - `handoff.h`（SDAM2 编码 `[target, ~target]`、DRAM mailbox `mailbox_base` 里 `+0x40` 64 字节交接结构 `STAGE0_HANDOFF_MAGIC="STAGE0HO"` 的精确定义）
2. 如需 Stage 0 源码（`boot/stage0/stage0.c`、`handoff.h`、`stage0_fdt.h`、`Makefile`）和 `tools/build-support/avbtool.py`、`tools/board.py`，在 WSL 或 Mac mini 上新建干净目录执行：
   `git clone --depth 1 https://github.com/yzddmr6/onepluspad-2pro-macos.git`
   （工作区不要建在桌面项目根目录里搞乱原有文件，建议在 WSL `~/nt01-stage0-work/` 或桌面新建独立目录）。
3. **NT01 已验证能进 macOS 桌面且触摸可用的 UEFI + 内核镜像**（本地直接可用）：
   - 首选底包：`<LOCAL_WORKSPACE>\macos-qvanise\boot-t16b-wifi3.img`
   - 备选稳定底包：`<LOCAL_WORKSPACE>\macos-qvanise\boot-t16b-perf-zh.img`
   - 这两版都已经具备：
     - 修好的 32 MiB 对齐版 `SILICIUM_UEFI.fd`（DarwinBoot gitlink `28bf7ae`，`SIZE_32MB` 块映射——这是之前能开机的关键修复，**绝对不能换回旧 2 MiB 固件**）；
     - 干净可开机的 `Payloads/kernel.macho`（26C5035r，含 `aks-screen-lock`、`cpufreq=4`、AGXAccelerator GPU 等代码）；
     - FAT32 `EFI/UniXNU/unixnu.toml` 以及 `Payloads/` 下的 kernel/trustcache/gpuaddon/scratch-data.img/adt。
     - boot header 为 `ANDROID!` v4，`ramdisk_size=0`，63~66 MB 的 `kernel` 段 = `BootShim + SILICIUM_UEFI.fd + UNXN(FAT32)`，末尾带 `AVB0` 和 `AVBf`（总大小 `100,663,296` 字节 = 96 MiB）。
4. **NT01 原厂 `boot_a`（给 `boot-hook.py --android` 当底包）**：
   - 本地备份：`<LOCAL_WORKSPACE>\boot-backup\nt01-boot-backup\boot_a.img`
   - 已核实：大小 `100,663,296` B（`0x6000000`），`ANDROID!` v4，`kernel_size=35,564,032`（内核开头有 `MZ`/`ARMd` 头），末尾有 `AVBf` 且指向 `AVB0`，AVB `partition_size` 字段 = `0x6000000`。
   - 我们后续从没刷过 `boot_a`，这份就是当前 HyperOS 的原厂 `boot_a`。若平板在安卓 ADB 模式，可只读执行 `adb shell su -c 'sha256sum /dev/block/by-name/boot_a'` 与本地备份前 96 MiB 的 sha256 对比确认一致后再用。
5. **本地重封/改 FAT 参数工具（WSL 运行）**：
   - 解析/读写 FAT32 与 UNXN：`<LOCAL_WORKSPACE>\macos-qvanise\private\local_avb_repack.py`（`Fat32` 类支持 `read_file`/`write_file`，自动处理簇链扩缩和 FAT 镜像同步）
   - 增量重封参考脚本（可直接改来用）：同目录 `_build_perf_zh.py` / `_build_wifi3.py`（基于现有 AVB 镜像解码 FAT、改 `unixnu.toml` 或 `gpuaddon`、只重压变化的 1 MiB 块再 AVB 签名，约 10~20 秒出包）。
   - 签名器：`L.SIGN_PY`（指向 `sign-nt01-boot-avb.py`），WSL 用 openssl 后端即可。

---

## 2. NT01 专用的硬件参数（已核对源码，切勿照搬 Erhai 数值）
`boot-hook.py --board <TOML>` 需要读 `[boot.stage0]`（以及 `[input]` 或直接在 `[boot.stage0]` 提供下列键值——先读本地 `boot-hook.py` 的 `load_board_config` 函数确认每个键是从 `raw.get('input')` 还是 `stage0` 取的，严格按它的读取路径写你的 `nt01-board.toml`）。

### 2.1 已确认的 NT01 PMIC / 按键 / SDAM 硬件地址
- SPMI 四个基址（`Nt01Hardware.h` 和 `Nt01KeyInputDxe.c` 已验证）：
  - `spmi_core = 0x0c400000`
  - `spmi_cnfg = 0x0c42d000`
  - `spmi_obsv = 0x0c440000`
  - `spmi_chnl = 0x0c500000`
- PPID：
  - `pon_ppid = 0x013`（PMK8550 PON）
  - `gpio_ppid = 0x18d`（PM8550 GPIO6）
  - `sdam_ppid = 0x071`（PMK8550 SDAM2，SID 0）
- **按键位掩码（`boot-hook.py` 里 `*_bit` 存的是掩码不是位号，NT01 与 Erhai 相反，务必小心！）**：
  - 电源键：PON `RT_STS (0x10)` 的 bit 7，掩码 `0x80` -> `pon_power_bit = 0x80`
  - 音量减：PON RESIN bit 6，掩码 `0x40` -> `pon_vol_down_bit = 0x40`（注意 NT01 音量减在 PON 上）
  - 音量加：GPIO6（PPID `0x18D`）bit 0 **低电平有效**，掩码 `0x01` -> `gpio_vol_up_bit = 0x01`、`gpio_vol_down_bit = 0x00`
  - 源码依据：Mac mini 上 `~/nt01-ref-work/src/uefi-sheng/Platforms/ZTE/nt01Pkg/Drivers/Nt01KeyInputDxe/Nt01KeyInputDxe.c`（第 1–45 行注释和约 235–266 行实际读取逻辑）。**请务必读 `boot/stage0/stage0.c` 里判断 `gpio_vol_up_bit`/`pon_vol_down_bit` 的代码**，确认它对 GPIO 是取“按下时位为 1”还是“低有效按 0 判断”，如有极性差异就在 Stage 0 里对 NT01 适配这几行并静态检查逻辑（不要把电平写反导致误判按键）。
- PMIC SDAM2 字节位置（PMK8550 通用布局，`0x48` 是 NT01 `reboot_reason` / `kern.nt01_reboot_bootloader` 用的，绝对不能占用）：
  - `sdam_offset = 0x50`（占 `0x50..0x51` 两字节做一次性请求）
  - `sdam_stage_offset = 0x70`（占 `0x70..0x71` 两字节做启动阶段标记）
  - `sdam_header_offset = 0x44`，`sdam_header_value = 0x04`
  - `sdam_of_suffix = "pmic@0/nvram@7100"`
  - **上机 RAM 测试前先在 NT01 HyperOS 里只读校验一次 SDAM 头**（设备进安卓 ADB 时用 root 读 `/sys/bus/nvmem/devices/` 下 `spmi_sdam` 的 `of_node` 链接是否以 `pmic@0/nvram@7100` 结尾、`nvmem` 偏移 `0x44` 是否为 `0x04`）。若 `0x44` 不是 `0x04`（避免 Stage 0 因 SDAM 头不匹配而拒绝读写请求），把 `sdam_header_offset`/`sdam_header_value` 改成实测值，或在 Stage 0 中放宽该头校验。校验方式注意 `nvmem` 节点暴露的偏移是相对 SDAM 全片 `0x00` 还是相对 `0x40`（Linux `qcom-spmi-sdam` 有时只导出 `0x40..0x7f` 子窗口，读前先在 sysfs 查 `size` 和 `of_node` 确认）。
- 充电/Recovery 判定参数（`charger_bootargs` / `recovery_bootargs`）：
  - 先在 NT01 安卓 ADB 下只读执行 `adb shell cat /proc/cmdline` 查看本机充电/正常启动时的 `androidboot.mode` / 厂商 boot 参数 token，据此填写；若取不到可靠充电 token，保持与安卓正常启动匹配即可（充电画面需求非本次核心，核心是能正常进安卓和 macOS 菜单）。

### 2.2 必须实测推算的地址（禁止照抄 Erhai 的 `0xa8000000` 等值）
`boot-hook.py` 的 `compose_hooked` 有硬校验：`kernel_load + total_img_size <= initrd_top - dtb_window - align(ramdisk_len, PAGE)`。
- `total_img_size` 约为：原厂安卓内核约 35 MB + Stage 0（≤64 KB）+ 2 MiB 对齐 + UEFI+UNXN 约 63 MB ≈ **约 102 MiB（0x6600000 左右）**。ABL 会按 v4 header 里的 `kernel_size`（`boot-hook.py` 会写成 `total_img_size`）把这一整段从 RAM 加载到 `kernel_load`。
- 请在 NT01 进 HyperOS ADB 模式下用**只读命令**获取真实地址并据此填写：
  - `kernel_load`：参考 `adb shell cat /proc/iomem` 中 `Kernel code` 物理起始地址（以及 ABL 的 Linux 加载窗口，确认是 2 MiB 或页对齐）；
  - `initrd_top`：读取 live DTB `/chosen/linux,initrd-start` 和 `linux,initrd-end`（可用 `adb shell su -c 'hexdump -C /proc/device-tree/chosen/linux,initrd-start'`）以及 `adb shell cat /proc/cmdline`，确保 `kernel_load + total_img_size` 远低于 ABL 放的 initrd/DTB 区域、不覆盖任何活动内存结构；
  - `dtb_window`：给 live DTB 预留的空间（如 `0x200000` 或按 live DTB 大小 + 余量向上取整）。
- `mailbox_base`（4 KiB 对齐物理地址，Stage 0 -> UEFI 交接用）：
  - 必须选在 DTB `reserved-memory` 里 `no-map` 的保留 carveout 内部一页，并且**不被 macOS XNU 的 `owned_memory` 采用、也不被任何运行中的驱动（相机/CVP 等）使用**（例如 macOS 上无相机驱动的 CVP/相机 carveout 内一页）。
  - 可在 NT01 安卓下只读查看 `/proc/device-tree/reserved-memory/` 下各节点的 `reg` 与 `no-map` 属性，挑一页确认；并交叉核对它不在 XNU 的内存图采用范围内（当前 XNU 镜像 `Payloads/kernel.macho.adt` 在 FAT 里，可参考 `board.toml` 的 `owned_memory`/`owned_memory_excluded_ranges`）。若实在找不到 100% 安全的页，先读 `stage0.c` 看 `mailbox_base` 不可用时能否优雅降级（只影响跨重启到 UEFI 的增强信息，不影响主流程）。

### 2.3 显存与容量参数
- `boot_bytes = 0x6000000`（96 MiB，必须精确等于 `boot_a` 分区大小）。
- `splash_base = 0xe3940000`，`splash_size = 0x2b00000`（`splash_base`/`splash_size` 直接写在 `[boot.stage0]` 表里，`boot-hook.py` 的 `load_board_config` 读到这两个键就不会去找 `gop.toml`）。注意 Stage 0 若往这块屏幕缓冲画图，只画左上角小块状态或保持默认，别长时间挡住后面 UEFI 画面（进 UEFI 后 UEFI 会重绘）。

---

## 3. 构建步骤
### 3.1 准备 UEFI 镜像参数（本地 WSL，约 15 秒）
基于 `boot-t16b-wifi3.img`（或 `boot-t16b-perf-zh.img`）复制一份为 FAT 底包，只改 FAT 里的 `EFI/UniXNU/unixnu.toml`：
- `[boot]` 下 `default = "xnu"`、`timeout = 15`（注意 UniXNU 菜单 `timeout=0` 表示“不等待立即启动默认项”，所以**想要停在菜单等人按键就选 `timeout = 15` 或更长**，15 秒倒计时内音量+/-选择、电源键确认；用户也可直接按回车/电源键立刻进默认项）。
- 保留默认 `xnu` 项现有的已验证参数（含 `aks-screen-lock=0`、`data-persist=2`、`data-persist` 后**绝对不要再加 `data-reset`**、`cpufreq=4 thermal=1`、以及现有的 `adsp=2` 等）。
- `boot-t16b-wifi3.img` 里默认已是 `wifi=3`（会尝试真正拉起 Ath12k Wi-Fi 驱动；作者在源码里标了 `wifi=3` 尚未硬件验证）。若想优先稳妥可把默认 `xnu` 项的 `wifi=3` 换回 `wifi=2`，另加一个非默认 `xnu` 菜单项测试 `wifi=3`；由你判断，但主默认项务必保证能稳进桌面。
- 用 `_build_perf_zh.py` 这类本地增量重封脚本生成 `nt01-menu-base.img`（自校验 `tomllib.loads` 通过、文件大小仍为 `100,663,296` B、FAT 里的 `kernel.macho` sha256 与底包完全一致）。

### 3.2 编译 Stage 0 二进制 `stage0.bin`（建议上 Mac mini，几分钟搞定）
- Mac mini 连接方式（**必须在 Windows 下用 `ssh.exe`**，WSL 里连不通 `100.103.167.125`）：
  - `C:\Windows\System32\OpenSSH\ssh.exe -i <LOCAL_WORKSPACE>\macos-qvanise\private\sshtmp\id_ed25519_macmini -o StrictHostKeyChecking=no chuzu@100.103.167.125 '<命令>'`
  - Mac 租期到 **2027-01-01 15:00 GMT+8**，抓紧先把 Stage 0 编好并把 `stage0.bin` 拉回 Windows/WSL 本地。Mac 远端 Python 3.13 路径：`/Users/chuzu/.qvanise-bin/python3`。
- 在 Mac 上 `git clone --depth 1 https://github.com/yzddmr6/onepluspad-2pro-macos.git` 后，进入 `boot/stage0` 目录用 `Makefile` 编译：
  - 使用 `Makefile` 默认 clang 分支：`make OUT=/tmp/nt01-s0 CC=clang OBJCOPY=<llvm-objcopy路径> OBJDUMP=<llvm-objdump路径> TARGET_FLAGS="--target=aarch64-none-elf"`（llvm-objcopy/objdump 在 `/opt/homebrew/opt/llvm/bin/` 下，可先 `ls` 确认；`Makefile` 自带“零重定位、只有 `.text` 段、不用 FP/SIMD 寄存器”自检，编译不过说明标志不对）。
  - 产物 `stage0.bin` 必须满足：`STAGE0_META_BYTES(272) + STAGE0_STACK_BYTES(8192) < len <= 65536`，且含唯一一次 `STAGE0-META-V1\0\0` 标记（`boot-hook.py` 的 `validate_stage0_template` 会检查）。scp 拉回本地 Windows 工作目录。

### 3.3 运行 `boot-hook.py` 生成测试镜像
- 在一加仓库克隆目录（含 `tools/board.py` 依赖——`boot-hook.py` 第 30 行会 `runpy.run_path(REPO / 'tools/board.py')`，若它依赖仓库其他文件就用完整克隆，不要只拷单个 py）执行：
  ```sh
  python3 tools/boot-hook.py \
    --android <NT01原厂boot_a.img> \
    --stage0 <stage0.bin> \
    --uefi <nt01-menu-base.img> \
    --board <你写的nt01-board.toml> \
    --avbtool <一加仓库里的tools/build-support/avbtool.py> \
    -o <输出路径/nt01-stage0-test.img>
  ```
- `boot-hook.py` 会把 `nt01-menu-base.img`（v4 AVB、rsize=0）作为 `--uefi` 读入（`read_uefi_input` 走 v4 分支，`shim` = 完整 kernel 段，**内部 BootShim 自己的 `image_size` 和 UNXN 相对位置原封不动保留**，所以 UEFI 能找到里面的 FAT32 和 kernel.macho），拼在原厂安卓内核 + Stage 0 后面，继承原厂 AVB `os_version`/`security_patch` 属性并封 `AVB0`+`AVBf`。
- 产出后离线自检（写个十几行 Python）：
  1. 总长 = `100663296`，`b[0:8] == b'ANDROID!'`、`hdr_version == 4`、`ramdisk_size == 0`；
  2. `len(b) - b.rfind(b'AVBf') == 64`，`AVB0` 在 footer 指向的位置；用 `boot-hook.py` 自带的 `parse_avb_footer(b)` 解析无异常（它会校验 hash descriptor 摘要）；
  3. 解析 hook 后的 kernel 段，`STAGE0-META-V1` 元数据里 `uefi_offset + uefi_size` 范围内确实能找到 UNXN magic（用 `local_avb_repack.find_unxn` 验证 UNXN 完整可读、FAT 里的 `kernel.macho` 在）。

---

## 4. 平板测试规则（严格红线！用户非常重视刷机节奏）
1. **第一阶段只允许纯内存 `fastboot boot` 单次启动**：
   - 禁止 `fastboot flash` 任何分区、禁止写 `boot_a`、禁止切槽（`set_active`）、禁止改 GPT、禁止刷工程 ABL、禁止碰 `userdata`/HyperOS 分区。
2. 启动脚本要求：**只刷一次，刷完立即退出，不留后台监听，刷完用一句话汇报并立刻结束对话轮次**，等用户操作并回复后再做下一步（用户多次强调过此规则，违反会被批评）。
   - 可参考现成脚本：`<LOCAL_WORKSPACE>\macos-qvanise\private\_boot_once_and_exit.py`（传镜像绝对路径给它；若设备在 HyperOS ADB，它会自动 `adb reboot bootloader` 一次 -> 等 fastboot -> `fastboot boot` 一次后退出）。
   - ADB/Fastboot 路径：`<LOCAL_WORKSPACE>\.workbuddy\tools\platform-tools\`（Windows `fastboot.exe`/`adb.exe`，序列号 `PDNT010000019924`；运行前把 `TEMP`/`TMP` 设到 `macos-qvanise\private\tmpadb`）。
3. **RAM 实测验收清单（让用户逐项操作确认）**：
   - 测试 A：内存启动后观察是否经过 Stage 0 进入 **UniXNU 图形开机菜单**（倒计时 15 秒，音量+/-移动高亮，电源键确认）。若卡住/黑屏/闪退回安卓，记录最后画面或现象，长按电源 10 秒重启即可安全回原厂安卓（因为纯 RAM 启动）。
   - 测试 B：在菜单选默认 `macOS 27`（或按电源键等倒计时进）-> 确认能进入中文 macOS 桌面、触摸正常、无锁屏密码框。
   - 测试 C：在 macOS 桌面正常重启（或用工具进菜单），在菜单里找“Android”相关入口——**注意 `UniXNU` 菜单本身的条目来自 FAT 里的 `unixnu.toml`**，Stage 0 的 `ANDROID` target 在 `--android` hook 模式下是由 Stage 0 拦截/直跳原厂内核的：请仔细阅读 `boot/stage0/stage0.c` 和 `UniXNU` 菜单退出逻辑（`action = "exit"` 或特定 boot 行为），确认从 UEFI 菜单点“回安卓”怎样通知到 Stage 0（Erhai 的菜单是把一次性请求写 SDAM2 后 ResetSystem 复位，Stage 0 在下次上电读到 SDAM 请求为 `1=ANDROID` 就直跳原厂内核——若 NT01 的 `UniXNU` 菜单没有内置“写 SDAM 回安卓”项，可以先在 UEFI 菜单加一个 `action = "reset"` 项，或者用开机时按住音量下等 Stage 0 直接进安卓的约定方式测试直跳安卓路径，并在文档里写清用户怎么按）。同时验证直接给 SDAM 写一次性请求或用按键在 Stage 0 阶段触发 `ANDROID`，确认 HyperOS 能从 hook 后的原厂内核正常启动到安卓桌面。

## 5. 第二阶段：持久化固化（必须等 RAM 测试全过 + 用户再次明确授权）
- 若要把 Stage 0 固化实现“每次按电源开机自动弹菜单选系统”，由于原厂 ABL 固定拉当前活动槽的 `boot_<slot>`，Erhai 的最终形态是把 Stage 0 hook 镜像写进 **`boot_a`**（`boot_a` 里依然是完整 v4 格式 + 原厂内核 + 原厂 AVB 属性继承，所以安卓仍能正常从它启动；**注意 NT01 的 ABL 在 `boot_a` 缺少 AVB 尾时拒绝 `fastboot boot` 甚至变砖风险，绝不能擦空 `boot_a`**，只能 `fastboot flash boot_a` 一次写入完整 96 MiB 镜像）。
- 刷 `boot_a` 属于覆盖原分区的高风险动作：执行前必须先实时把设备当前 `boot_a` 用 `adb shell su -c dd` 完整备份到电脑并核对 sha256（本地 12-24 的备份可作第二备份），明确警告用户风险、给出回退办法（在 Fastboot 下 `fastboot flash boot_a` 刷回备份；若 ABL 拒刷导致进不去安卓，说明“进 Fastboot 后必须用电脑刷回”），**只有在用户明确说“同意刷入 boot_a”之后才执行**。
- 另一条备选路线是刷 `boot_b`（不动 `boot_a`）+ 活动槽设 B，但这样菜单里回安卓就要写 `misc` 切槽回 A，不如 Stage 0 在 `boot_a` 干净，建议优先按用户意愿选 Stage 0 方案。

## 6. 附加信息（非本次阻塞项）
- 一加项目 `userland/osk/` 里有现成的 macOS 屏幕软键盘 `ErhaiTouchKeyboard`（登录窗口/锁屏自动升起、通过虚拟 HID 键盘把触摸按键送进 macOS，状态栏图标可开关）。用户目前虽然已通过 `aks-screen-lock=0` 绕过锁屏进桌面，但后续如果想要软键盘输密码/敲命令，可以参考它的实现做一个简化版，**本次不用把它作为 Stage 0 启动产物的验收条件**。
- 项目安全与记录约定：操作 macOS 线只更新 `<LOCAL_WORKSPACE>\macos-qvanise\STATUS.md`（第 0 节顶部写最新进展），不要改 `HANDOVER-DeepSeek.md`（那是 iPadOS 线）。文档中不要附加任何推广或联系方式。

