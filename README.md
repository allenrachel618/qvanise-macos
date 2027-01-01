# 努比亚平板 Pro（NT01 / qvanise）macOS 27.3 移植 —— UniXNU 设备仓库

面向 **努比亚平板 Pro（nubia Pad Pro，内部代号 `NT01` / 型号 `PQ83P02` / 代号 `qvanise`；高通骁龙 8 Gen 3 `SM8650` + Adreno 750，16 GiB LPDDR5X + 512 GiB UFS 4.0）** 的 **UniXNU** 设备适配仓库，目标系统为 **macOS 27.3（`26C5035r`，arm64e，16 KiB 页）**。


> 最后更新：2027-01-01（完整逐日记录见 `STATUS.md`；**从零复现请看 [`docs/REPRODUCE.md`](docs/REPRODUCE.md)**）

---

## 一句话进度

截至 2027-01-01：NT01 真机已通过**纯内存 `fastboot boot`** 完整启动 macOS 27.3，进入**中文桌面**并可正常交互；**内屏显示（DPU 零拷贝直出 + WindowServer 90° 软件旋转 + HiDPI 1440×900 pt @ 2880×1800 px 横屏）、触控、Wi-Fi、GPU Metal 加速、CPU 调频/温控、ADSP 与电池、USB Host、UCSI/AltMode 遥测** 已在真机验证。**蓝牙（WCN7850）真机修复成功**（含双向连接：入方向 page 扫描已由内核 shim 强制打开）；**系统内存从 6.47 GiB 修到 14.35 GiB**（DarwinBoot `window-auto` 动态窗口）；**扬声器 M1 引擎已并入**（4×AW88261 全识别、ADSP 音频图零错误、CoreAudio HAL 插件 12/12 探针通过，出声只差 TDM BCLK 到功放——与上游同一个待解问题）；**Apple 账户登录的 BAA 兼容层与设备身份（serial/MLB）已注入生效**（端到端登录仍待实测）。**复现方式**：`docs/REPRODUCE.md`（无需本地 Mac、无需私有文件；GitHub Actions `mode=check` / `mode=kernel` 零 Secret 可跑）。

---

## 当前状态（2027-01-01）

| 模块 | 状态 | 真机验证情况与说明 |
| --- | --- | --- |
| 启动链 | ✅ 已通 | 原厂 AVB 解锁 ABL → `uefi-nt01`（Mu-Silicium）→ `DarwinBoot` → XNU → macOS 27.3；全程单次 `fastboot boot`，不写分区 |
| 内屏显示 | ✅ 零拷贝直出 | `GopFramebuffer` 9c23b508：`fb-rotate=0` 面板原生竖屏时序 + WindowServer 90° 软件旋转得到横屏 1440×900 pt @ 2880×1800 px（2x HiDPI）；`fb-ignore-dst=1 dpu=2 dpu-scanout=2` 下旋转后的 full-frame swap 直接 DPU 直出（`direct_flips` 增长、`COPYN=0`、`XFER=0`）；内核/镜像见 `v9c` Release |
| 触控 | ✅ 可用 | `Nt01TouchProbe` + 内嵌 `novatek_ts_fw.bin`；`kern.nt01_touch_diag` 显示 `frames/contacts/hid` 正常增长；曾有偶发“完全点不动”，该次启动后无法复现，保留基线继续观察 |
| GPU | ✅ 工作 | `NativeAdrenoMetal`（Adreno 750）已加载，HFI DCVS 231–720 MHz；显示已切到 DPU 零拷贝直出，不再走 CPU 拷贝/旋转路径 |
| Wi-Fi | ✅ 真机确认可用 | 上游 `4a80fa9` 修复 + `wifi=3` + 4 个 ath12k 固件；含 SMMU/DMA 映射、`weak_import` 固件读取、WLAN MAC 合成、HUD 支持（2026-12-31 18:34 用户确认可用） |
| 蓝牙（WCN7850） | ✅ 真机修复 | 全链路真机验证通过：GENI UART 起来 → 固件 `qca/hmtbtfw20.tlv` 下载成功（`BTFW.HAMILTON.2.0.0-00613`，`segments=991 acks=39 state=2`）→ 切 3 Mbps → `/dev/cu.BLTH` 建好 → 驱动 IOService `bluetooth` 发布（含 `transport-encoding` / `local-mac-address`）。内核态 H4 Broadcom/Apple **VSC 兼容 shim** 真机拦截 68 条 VSC（fc79/fc2e/fc4c/fc4e/ff5e，零标准错误）。`bluetoothd` VM 跳过根因用 XNU `hvg_sysctl.c` 的 `vmm-hide=bluetoothd,BlueTool,bluetoothuserd` 修复。2027-01-01 真机复验：bluetoothd 走完芯片初始化（`Stack initialization complete` → `StackStarted`），`system_profiler` **`State: On`**、Chipset BCM_4355、MAC `<REDACTED>`、Firmware v33 c0、HFP/AVRCP/A2DP/HID/LEA/AACP/GATT/SerialPort/SCO 全注册。01-01 已实测配对：平板→手机（MEIZU 22）SSP 数字比较配对+ACL/GATT 连接成功、手机保存绑定。**入方向修复**：栈从不写 `Write_Scan_Enable` 的 page 位，shim 在 `0x0c1a` 上强制置位（真机 `scan_en=2`），手机/键盘现在可寻呼平板。完整修复方案见下文「蓝牙修复全解」。 |
| 扬声器 | 🚧 已并入（出声待上游） | **M1 扬声器引擎已并入**：4×AW88261 全识别（PID 0x2113）、ADSP 音频图 `snt=541 dn=541` 零错误、CoreAudio HAL 插件 `NT01AudioHAL.driver` 12/12 探针通过、Control Center 可见 “NT01 SmartPA Speakers”；`audio=2`。出声仅剩 TDM BCLK 到功放（与上游同一待解项） |
| CPU 调频 / 温控 | ✅ 工作 | `cpufreq=4`、`thermal=1`；实测 2265/2956/3302/3148 MHz，高负载温度约 86°C |
| ADSP / 电池 | ✅ 工作 | `adsp=2`，与 ADSP 的 GLINK 通道已打通；电量 100%、充电电流 1496 mA 读数正常 |
| USB Host | ✅ 控制器已起 | `usb=2`（AppleUSBXHCI Host）已起来，内核含 HID/存储类驱动；暂未枚举到外设 |
| 拓展坞 / DP AltMode | 🚧 部分 | UCSI `stat=0x202b0000 conn=1 usb=1` 可读到插拔；AltMode `PAN_EN/ACK` 有收发，但 `svid=0`（未协商出 `0xff01` DP）、DP 未训练、`hpd=0`；OTG 5V VBUS 升压未打开；`PadDp` TPG 测试画面路径已编入 |
| iCloud / Apple 账户 | 🚧 兼容层已生效 | Wi-Fi LinkQuality 分档上报已编入 `WifiNet.cpp::nt01_wifi_sync_lqm()`；`akd/apsd/accountsd/amsaccountsd/appstored/appleaccountd/FeatureAccessAgent` 已通过 0008 补丁 exec 注入 `libunixnu_baa_compat.dylib`（无 SEP 时 BAA 降级、剥离 `x-apple-baa-*` 头），ADT 已补 `serial-number`/`mlb-serial-number`，trustcache 已追加 dylib CDHash；真机日志确认各进程安装 hooks，**端到端登录仍待实测**。参考 `docs/REPRODUCE.md` 步骤 11/17 |
| 屏幕软键盘 | ❌ 不可用 | Accessibility Keyboard 弹不出，需虚拟 HID 键盘或外接键盘/拓展坞 |
| Stage 0 双系统菜单 | ⏳ 离线产物已有 | `stage0.bin`、`nt01-stage0-test.img` 等已生成，尚未上机；注意测试镜像为旧内核且缺 ath12k 固件 |

**当前启动参数要点（v9c 基线，与 `board.toml` 一致；`configs/profiles/` 提供 desktop/bluetooth/audio 三套 overlay）**：`fb-rotate=0 fb-ignore-dst=1 fb-full-only=0 dpu=2 dpu-scanout=2`（横屏零拷贝直出）、`aks-screen-lock=0`（解 AKS 软锁屏，直接自动登录桌面）、`data-persist=2`（禁用 `data-reset=1`）、`root-partition=unixnu-root`、`data-partition=unixnu-data`、`wifi=3 wifi-aj=2`、`usb=2`、`adsp=2`、`cpufreq=4 thermal=1`、`gpu-metal=1 gpu-power=9`、`bluetooth=1 audio=2`；**不包含** `window-auto=0`（保持动态高内存窗口 14.35 GiB）。

---

## 从零复现（无需本地 Mac / 私有文件）

- 教程：[`docs/REPRODUCE.md`](docs/REPRODUCE.md)（硬前提、20 步命令、期望输出、故障排查、Secrets 表）
- 发布：[`v9c` Release](../../releases/tag/v9c)（`boot-t16b-next-full-v9c-ignoredst.img` + SHA-256 + 源码 tag `v9c`）
- 云编译：`.github/workflows/build-macos.yml` —— `mode=check`（ubuntu，离线门禁）与 `mode=kernel`（macos-26，零 Secret 编内核 + 用户态工具）；`package` 零 Secret 重封镜像；`firmware`/`full` 需 `NT01_UEFI_IMG_URL`、`NT01_VENDOR_BOOT_IMG_URL`、`UNIXNU_UNIQUE_CHIP_ID`（用途与导出命令见 REPRODUCE 步骤 19）
- 驱动源码/补丁已全部入库：`drivers/GopFramebuffer`（9c23b508）+ `patches/gopframebuffer/`（7 个 .patch）、`drivers/AppleKeyStoreState`（25b0619f）+ `patches/applekeystorestate/`（3 个 .patch）、`drivers/ArmCpu|ArmDTPlatform|DarwinBoot|ShengUfs|NativeMetal`、`kits/XnuPrelink|Sm8550Platform`、`drivers/BaaCompat`、`userland/audio-hal`、`tools/`、`firmware/nt01/`
- 版本锁定：`configs/companion-pins.toml`（UniXNU core、uefi、sm8550、GopFramebuffer 9c23b508、AppleKeyStoreState 25b0619f）

---

## 真机调试里程碑（2026-12-28 → 2027-01-01）

- **12-28**：真机只读采集（`/proc/iomem`、GPT、sysfs、live DTB），确定 SM8650 板级参数、16 GiB 内存图（低 2 GiB + 空洞 30 GiB + 高 14 GiB）与 306 GiB 直连 UFS 方案（`unixnu-boot` / `unixnu-root` / `unixnu-data`）。
- **12-29**：16 KiB 页 XNU 与板级组件离线构建通过；定位早期无法启动的根因是 **DarwinBoot 块大小 2 MiB**，16 KiB 页 TTBR1 块映射要求 32 MiB 对齐（上游 gitlink `28bf7ae` 已改），更新后内核接管并点亮屏幕。
- **12-30**：进入 8 核 XNU 用户态，launchd boot tasks 全过（mount / enable-swap / MobileAsset / fips 等）；定位 AMFI/launchConstraints 需跳过 `AppleMobileFileIntegrity` policy（C39 路线）；确认 16 GiB 高内存窗口与 `data-persist=2` 持久化。
- **12-31 上午**：**首次进入中文 macOS 桌面**，触摸正常。关键不是触摸驱动，而是没有外接键盘触发了 **AKS 软锁屏**；加 `aks-screen-lock=0` 后直接进桌面。同期打通 WSL 本地 8–20 秒增量重封 AVB 镜像。
- **12-31 下午**：合入上游 Wi-Fi 修复 `4a80fa9`（配合 `wifi=3`），**Wi-Fi 真机确认可用**；接入 USB Host、UCSI/AltMode 遥测、PadDp 外接 TPG、DPU 直出诊断；对照一加平板 Pro（同为 SM8650）确认 NT01 音频为 4×AW88261 + I2C0 拓扑，提取 ACF。
- **12-31 晚**：蓝牙逐段二分完成：修两处**内核线程自终止**（`thread_terminate(current_thread())` 在 `kernel_task` 线程上必 panic：`cutHere()` 停驻、`qbt_tty` 建节点线程与 driver 错误分支）；对齐一加平板 Pro 的 **WCN 7 路 RPMh rail 投票 + rails 就绪后再起蓝牙** 顺序；修 MAC 地址读取的 `fromPath("/chosen")` 挂点（改 `btmac=` 参数 / FNV 派生）；修固件路径 `qca/` 前缀（`getFirmware()` 剥前缀后下载成功）。真机确认固件下载全段成功、`/dev/cu.BLTH` 建好。
- **12-31 深夜**：下载平板原装 `bluetoothd`（37.7 MB fat，arm64e 切片）做全量反汇编，定位 `bluetoothd` 在 `StackManager` 初始化时经 `sysctlbyname("kern.hv_vmm_present")` 读到 1（ADT `/defaults/vmm-present=1`）后打印 "Bluetooth is running inside a Virtual Machine, so skipping chip initialization" 并跳过芯片初始化 → 栈永久 Unsupported/PoweredOff → 上电报 `BT_ERROR_NOT_IMPLEMENTED 'Power on failed'`。对照 caihong 的两种解法（二进制 patch `bluetoothd` 的 VM 判断；XNU `hvg_sysctl.c` 的 `vmm-hide=<procs>` 按进程名对 `kern.hv_vmm_present` 返回 0），采用后者：`vmm-hide` 列表追加 `bluetoothd,BlueTool,bluetoothuserd`，重编内核。同批确认内核态 H4 VSC shim（`PadBluetoothHciShim.inc`）已接入 TX/RX 主路径。新内核 `46c6039f…` 已编译，真机复验待设备回线。
- **iCloud 调研**：参考一加平板 2 Pro 修复记录，定位 NT01 同样缺 Wi-Fi LinkQuality 上报；分档上报补丁已编入内核，待桌面登录端到端验证。
- **01-01（入方向 + 内存修复）**：shim 强制 page 扫描（`scan_en=2`，手机可连平板）；`hvg_sysctl.c` 内置硬编码 `kAppleAuthVmmHide` 列表；**内存 6.47GiB→14.35GiB**（去掉 `window-auto=0`，DarwinBoot 动态高窗口 `0x880000000..0xC0000000` 全上线，41s 进桌面零回退）；扬声器 M1 引擎并入（4×AW88261 全识别、ADSP `snt=541 dn=541` 零错误、CoreAudio HAL 插件 ad-hoc 签名 + trustcache 真机 **12/12 探针通过**、ControlCenter 已设 "NT01 SmartPA Speakers" 为输出设备；出声只差 TDM BCLK 到功放，与上游同卡点）。
- **01-01（蓝牙修复成功）**：平板 fastboot 在线后单次纯内存启动 `boot-t16b-next-btfull-vmmhide.img`（内核 `46c6039f…`），36 秒进桌面。bluetoothd 日志确认：无 "Virtual Machine, so skipping" → `HCI Transport is set to H4BC` → `UART open(/dev/cu.BLTH) took 0 milliseconds` → 完整命令支持位图 → **`Stack initialization complete`** → `Chipset changed to BCM_4355`（shim 伪造的 Broadcom ID 生效）→ `STACK_READY/StackStarted`。`system_profiler`：**`State: On`**、Address `<REDACTED>`、Firmware v33 c0、HFP/AVRCP/A2DP/HID/GATT/SCO 全注册。shim 拦截 68 条 VSC（5 种 opcode，零标准错误）。
- **01-01（横屏显示打通 / v9c）**：GopFramebuffer 升到 9c23b508（声明无硬件旋转、`IOMFBDisableFlip`、`FullFrameRequired=1`）；WindowServer 用 MonitorPanel `setOrientation:90` 做软件旋转，逻辑模式选 1440×900 pt @ 2880×1800 px（2x HiDPI）；旋转后提交的 swap 带 95.6% dstRect，staging 新增 `fb-ignore-dst=1` 让 DPU 直出全幅 surface（`COPYN=0`，零 CPU 拷贝），并加 `fb-full-only`（实验，默认 0）、交换遥测 `SW=acc/rej/reason D= S= G= R=`（`Nt01DisplayProbe.cpp` 缓冲 448→768）。镜像 `boot-t16b-next-full-v9c-ignoredst.img`（sha256 `641d62d3…`）已作为 `v9c` Release 发布。
- **01-01（iCloud 兼容层 / v10a）**：AppleKeyStoreState 升到 25b0619f（3 补丁）、`acm_fastsim=1`；新增 XNU 0008 补丁把 `libunixnu_baa_compat.dylib` 注入 7 个账户相关进程；ADT 补 `serial-number`/`mlb-serial-number`；trustcache 追加 dylib CDHash。真机日志确认注入生效，端到端登录待实测。

---

## 蓝牙修复全解（WCN7850，macOS 原生未修改 bluetoothd）

真机从"开启即挂死"到"双向可配对"共四步，每步根因与修法：

### 第 1 步：内核驱动全链路起来（驱动侧）
- 移植 QcaBluetooth（`qbt_tty` 建 `/dev/cu.BLTH`）+ `btqca` 固件下载到板级驱动 `Nt01BtDriver`；对齐一加平板 Pro 的 **WCN 7 路 RPMh rail 投票 + rails 就绪后再起蓝牙** 顺序。
- 修三处挂死：① 分段停驻函数误用 `thread_terminate(current_thread())`（XNU 对 `kernel_task` 线程自终止必 panic）；② `qbt_tty` 建节点线程自终止——均改永久停驻；③ MAC 读取 `IORegistryEntry::fromPath("/chosen")` 在启动早期挂死——改 `btmac=` 启动参数 / FNV 派生。
- 修固件路径：`btqca` 请求 `qca/hmtbtfw20.tlv`，而内嵌 stock 表无目录前缀——`getFirmware()` 剥 `qca/` 前缀后固件下载成功（`segments=991 acks=39 state=2`）。

### 第 2 步：让 bluetoothd 走芯片初始化（vmm-hide）
- **根因**：板级 ADT 带 `/defaults/vmm-present=1`，macOS 原生 `bluetoothd` 在 StackManager 初始化时调 `sysctlbyname("kern.hv_vmm_present")`，拿到 1 后打印 "Bluetooth is running inside a Virtual Machine, so skipping chip initialization" 直接跳过芯片初始化，栈永远 Unsupported/PoweredOff。
- **修法**：不改 `bluetoothd` 二进制——XNU `hvg_sysctl.c` 的 `vmm-hide=<进程列表>` boot-arg 机制按 `proc_best_name` 匹配后对该进程返回 0。`package/Nt01BootPolicy.c` 内置 boot-args 追加 `bluetoothd,BlueTool,bluetoothuserd`。
- 进一步采用 xin1104 方案：在 `hvg_sysctl.c` 里内置硬编码 `kAppleAuthVmmHide` 列表（Apple 账户全家 + 蓝牙音频 `bluetoothaudiod/coreaudiod/audiomxd/audioaccessoryd` + AirDrop/接力），不受 256 字节 boot-arg 限制，一次覆盖账户/蓝牙音频/扬声器。

### 第 3 步：H4 Broadcom/Apple VSC 兼容 shim（内核态）
- bluetoothd 默认 chipset 是 Broadcom（探测后识别为 BCM_4355），会发 Apple 专有厂商命令（OGF 0x3f：fc79/fc2e/fc4c/fc4e/ff5e、0x0c5a/0x0c5b 等），WCN7850 不认。
- 内核 shim（`drivers/QcaBluetooth/inc/PadBluetoothHciShim.inc`）挂在 H4 收发主路径：拦截 VSC 并伪造 Broadcom 语义响应（含 `0x1002 Read_Local_Supported_Commands` 位图修补、LE 扫描参数 sanitize、芯片 ID 伪装）。真机单轮拦截 153 条 VSC、11 种 opcode、零标准错误，bluetoothd 无感走完初始化。

### 第 4 步：配对打通 + 入方向 page 扫描
- **配对**：SSP 数字比较配对后栈发的确认命令是传统 `HCI_PIN_Code_Request_Reply`（0x040d），被控制器以 0x0C Command Disallowed 拒绝（SSP 模式下非法）→ 30s 超时报认证失败。重启 `bluetoothd` 后重试即成功（部分链路密钥已存）——平板→手机配对 + ACL/GATT 连接成功。
- **入方向（手机连平板）**：栈从不写 `Write_Scan_Enable`（0x0c1a）的 page 位（只写 0x01/0x00），`BTPageScanDisabled` 偏好等入口均无效——设备被当作 iPad 类"不可被连接"。**修法**：shim 在 `0x0c1a` 处理点强制 `params[0] |= 0x02`（inquiry 位仍由栈自控），真机 `scan_en=2` 实锤，手机从此可寻呼平板。

### 修复结果（2027-01-01 真机）
- `system_profiler`：`State: On`、Chipset `BCM_4355`、Address `<REDACTED>`、Firmware v33 c0、HFP/AVRCP/A2DP/HID/LEA/AACP/GATT/SerialPort/SCO 全注册。
- 平板→手机：SSP 数字比较 + ACL/GATT 连接成功、手机保存绑定；手机→平板：page 扫描已开、可被寻呼。
- 已知残留：设置页蓝牙开关无法关闭（电源 XPC 未达 daemon，低优先级）；一条 Apple VSC 返回 status 701（shim 已回错误码，bluetoothd 容忍）。

## 已定位的关键技术问题

1. **32 MiB 块对齐**：16 KiB 页下 DarwinBoot 的 TTBR1 块映射要求 32 MiB 对齐，旧 revision `980cb3c`（2 MiB）会导致早期启动卡死；必须用 `28bf7ae`。
2. **AKS 软锁屏**：无外接键盘时系统进软锁屏而非自动登录；`aks-screen-lock=0` 直接进桌面。
3. **Wi-Fi 不可用**：旧内核缺 `4a80fa9` 的 SMMU/DMA 映射与固件读取修复；合并并加 `wifi=3` 后真机可用。
4. **蓝牙挂死（一）**：分段停驻函数误用 `thread_terminate(current_thread())`，XNU 对 `kernel_task` 线程自终止直接 `panic("thread_terminate")`（`thread_act.c:355`），配合 `-no_panic_reset` 表现为整机卡死。
5. **蓝牙挂死（二）**：`qbt_tty` 负责建 `/dev/cu.BLTH` 的重试线程在 devfs 就绪建完节点后自终止；driver 错误分支同理——均改为永久停驻，不再自终止。
6. **iCloud 登录走不完**：`IOEthernetInterface` + 802.11 介质（NT01 的 `en0` 正是 `kIOMediumIEEE80211Auto`）缺少 `ifnet_set_link_quality()` 调用，configd LinkQuality 恒为 off，apsd 不连；分档上报补丁（未授权 -2；RSSI ≥ -75 → 100；≥ -82 → 50；否则 20）已编入内核 `WifiNet.cpp::nt01_wifi_sync_lqm()`，待桌面登录验证。
7. **bluetoothd 跳过芯片初始化（已修复，01-01 真机验证通过）**：macOS 原生 `bluetoothd` 在 `StackManager` 初始化时调 `sysctlbyname("kern.hv_vmm_present")`；NT01 的 ADT 带 `/defaults/vmm-present=1`，返回 1 后打印 "Bluetooth is running inside a Virtual Machine, so skipping chip initialization" 并直接跳到 Unsupported 栈，导致 `SetPowerState: PoweredOn` 失败（`BT_ERROR_NOT_IMPLEMENTED 'Power on failed'`）。修复：XNU `hvg_sysctl.c` 已有 `vmm-hide=<进程列表>` boot-arg（按 `proc_best_name` 匹配后对该进程返回 0），把 `bluetoothd,BlueTool,bluetoothuserd` 加入 `package/Nt01BootPolicy.c` 的内置 boot-args，无需修改 `bluetoothd` 二进制。01-01 真机复验通过（见里程碑）。
8. **bluetoothd 的 Broadcom/Apple 厂商命令假设**：原生 `bluetoothd` 初始化会发 OGF 0x3f VSC（0x0c5a/0x0c5b 等）并依赖 `Read_Local_Supported_Commands (0x1002)` 位图中相应比特；WCN7850 不支持这些 Broadcom 私有命令。内核态 shim（`drivers/QcaBluetooth/inc/PadBluetoothHciShim.inc`）在 H4 收发路径上拦截 VSC 并本地合成 Command Complete、patch 0x1002 位图、sanitize LE 扫描参数（0x200b/0x200c/0x2006/0x200d/0x2041/0x2043 的 Own_Address_Type），使未修改的原生 `bluetoothd` 可直接驱动 WCN7850。

---

## 启动方式与安全边界

- **只做经授权的单次纯内存 `fastboot boot`**：不写 `boot_a`/`boot_b`、`fastboot erase`、不切槽（`--set-active`）、不改 GPT、不刷工程 ABL；平板断电重启即自动回到原厂 **HyperOS**（原厂系统与 `boot_a` 完整保留）。
- 已授权写入的分区仅 `unixnu-root`（`sda14`，SHNGROOT 根卷，写入后整块读回 sha256 双验）与 `unixnu-data`（Data 首次初始化）；日常启动固定 `data-persist=2`，禁止 `data-reset=1`。
- **本仓库与 Release 不包含任何 Apple 版权 IPSW / DMG / 系统卷镜像，也不包含厂商专有固件二进制**；仅发布自编译启动镜像、补丁与脚本文本。

## Release

- [`nt01-16g-desktop-20261231`](https://github.com/allenrachel618/qvanise-macos/releases/tag/nt01-16g-desktop-20261231)：
  - `boot-t16b-perf-zh.img` —— 首个中文桌面基线（96 MiB，`aks-screen-lock=0`、`data-persist=2`、`wifi=2`）
  - `boot-fixed32m-t16b.img` —— 32 MiB 对齐修复后的干净基线（含 `data-reset=1`，仅作对照，勿日常使用）
  - `boot-t16b-wifi3.img` —— `wifi=3` 实验镜像
  - `nt01-16g-verified-desktop.patch` —— 相对上游 `b9b5773` 的完整补丁
  - `PROMPT-NT01-STAGE0-DUALBOOT.md` —— Stage 0 双系统说明
  - 说明：以上镜像为 **Wi-Fi 修复（`4a80fa9`）与蓝牙/拓展坞模块合入之前** 的版本；Wi-Fi 可用需使用 `4a80fa9` 内核镜像（后续更新）。
- 蓝牙修复版（`vmm-hide` + VSC shim 内核 `46c6039f…`，镜像 `boot-t16b-next-btfull-vmmhide.img`）：01-01 真机验证通过（`State: On`）。**待配对实测后随下一次 Release 发布**；验证前的内核/镜像二进制不入库。

## 仓库结构

| 路径 | 说明 |
| --- | --- |
| `board.toml` / `configs/` | NT01 的 UniXNU Format 2 板级配置与 defconfig |
| `package/` | 设备适配 C/C++ 源码（触摸、Wi-Fi、电池/UCSI、显示、蓝牙板级 `Nt01BootPolicy.c`、Dock/DP、诊断探针等） |
| `drivers/QcaBluetooth/` | WCN7850 蓝牙内核驱动：`Nt01BtDriver.cpp`（NT01 板级适配，移植自 caihong `PadBluetooth.cpp`）、H4 VSC 兼容 shim、QcaBluetooth 上游源码（`f61266ce` pin）、`h4-pac-guard.patch`；固件 blob 头（`Nt01BtFwBlob.h`）由 `scripts/build_nt01_bt_objects.py` 从公开镜像下载固件后生成，**不入库** |
| `patches/` | XNU 与设备补丁序列（含 `vmm-present` 进程过滤等） |
| `dts/` | SM8650 / NT01 设备树 |
| `scripts/` | 采集、构建、校验与打包脚本（含 `build_nt01_bt_objects.py` 蓝牙对象库构建、`build_nt01_kernel_bt.py` 蓝牙内核构建） |
| `docs/` | 设备输入、固件与流程说明 |
| `STATUS.md` / `CONTINUITY.md` | 真机逐日调试记录与跨会话接续文档（源头是本地工作区） |
| `ci-workflows-disabled/` | 已停用的 GitHub Actions 工作流（当前不在云端构建） |

## 参考与致谢

- [`UniXNU/UniXNU`](https://github.com/UniXNU/UniXNU) —— UniXNU 框架与构建体系
- [`kaoyu726-alt/UniXNU-nt01`](https://github.com/kaoyu726-alt/UniXNU-nt01) —— NT01 上游设备适配基础（`b9b5773`）
- [`aeasy88/UniXNU-nt01`](https://github.com/aeasy88/UniXNU-nt01) —— 16 GiB DRAM 内存图修正（`c177aed`）
- [`breezeczz/UniXNU-caihong`](https://github.com/breezeczz/UniXNU-caihong) —— 一加平板 Pro（OPD2404，同为 SM8650）蓝牙 / DP / AudioReach 实机参考
- [`yzddmr6/onepluspad-2pro-macos`](https://github.com/yzddmr6/onepluspad-2pro-macos) —— 一加平板 2 Pro（erhai）Stage 0 启动模式与 iCloud/LinkQuality 修复参考
- [`UniXNU/QcaBluetooth`](https://github.com/UniXNU/QcaBluetooth) —— 高通蓝牙框架（`qbt_tty` → `/dev/cu.BLTH`，pin `f61266ce`）
- [`ianchb/sheng-firmware`](https://github.com/ianchb/sheng-firmware) —— WCN7850 蓝牙固件公开镜像（`hmtbtfw20.tlv` / `hmtnv20.bin`，构建脚本按 sha256 锁定校验后内嵌）

---

## 安全、隐私与联系方式

- 个人信息与内网信息处理规范、历史说明：见 [`SECURITY.md`](SECURITY.md)。
- 联系方式（唯一公开邮箱）：`1017014456@qq.com`。
