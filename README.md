# 努比亚平板 Pro（NT01 / qvanise）macOS 27.3 移植 —— UniXNU 设备仓库

面向 **努比亚平板 Pro（nubia Pad Pro，内部代号 `NT01` / 型号 `PQ83P02` / 代号 `qvanise`；高通骁龙 8 Gen 3 `SM8650` + Adreno 750，16 GiB LPDDR5X + 512 GiB UFS 4.0）** 的 **UniXNU** 设备适配仓库，目标系统为 **macOS 27.3（`26C5035r`，arm64e，16 KiB 页）**。

**联系方式：1017014456@qq.com**（问题、数据补充、实机测试结果欢迎邮件联系；也可以在 Issues 留言）

> 最后更新：2026-12-31（真机逐日调试记录见本目录 `STATUS.md` 与 `CONTINUITY.md`）

---

## 一句话进度

截至 2026-12-31：NT01 真机已通过**纯内存 `fastboot boot`** 完整启动 macOS 27.3，进入**中文桌面**并可正常交互；**内屏显示、触控、Wi-Fi、GPU Metal 加速、CPU 调频/温控、ADSP 与电池、USB Host、UCSI/AltMode 遥测** 已在真机验证。当前集中攻 **蓝牙（WCN7850）** 与 **扬声器（4×AW88261）**；拓展坞 DP 外接显示与 iCloud 登录已定位根因、待修复。

---

## 当前状态（2026-12-31）

| 模块 | 状态 | 真机验证情况与说明 |
| --- | --- | --- |
| 启动链 | ✅ 已通 | 原厂 AVB 解锁 ABL → `uefi-nt01`（Mu-Silicium）→ `DarwinBoot` → XNU → macOS 27.3；全程单次 `fastboot boot`，不写分区 |
| 内屏显示 | ✅ 可用 | `GopFramebuffer` 帧缓冲 + CPU 拷贝 + 软件旋转，中文界面正常；DPU 硬件零拷贝直出（`dpu=2 dpu-scanout=2`）仍在调 |
| 触控 | ✅ 可用 | `Nt01TouchProbe` + 内嵌 `novatek_ts_fw.bin`；`kern.nt01_touch_diag` 显示 `frames/contacts/hid` 正常增长；曾有偶发“完全点不动”，该次启动后无法复现，保留基线继续观察 |
| GPU | ✅ 工作 | `NativeAdrenoMetal`（Adreno 750）已加载，HFI DCVS 231–720 MHz；当前卡顿主因是内屏仍走 CPU 拷贝路径 |
| Wi-Fi | ✅ 真机确认可用 | 上游 `4a80fa9` 修复 + `wifi=3` + 4 个 ath12k 固件；含 SMMU/DMA 映射、`weak_import` 固件读取、WLAN MAC 合成、HUD 支持（2026-12-31 18:34 用户确认可用） |
| 蓝牙（WCN7850） | 🚧 调试中 | 完整驱动已移植并链入内核（QcaBluetooth + btqca + qbt_tty + 固件 blob），真机 `bluetooth=1` 会挂死；已修两处内核线程 `thread_terminate` 自终止 panic，正用 `btstage=1..8` 分段定位，并对齐一加平板 Pro 的启动顺序 |
| 扬声器 | 🚧 未移植 | 已确认 4 颗 **AW88261**、提取原厂 `aw882xx_acf.bin`、核对 I2C0（`0x0098c000`，地址 `0x34..0x37`）与 AudioReach 端口（RX `0x1006` / TX `0x1007`）；待移植 AW882xx + AudioReach + CoreAudio HAL |
| CPU 调频 / 温控 | ✅ 工作 | `cpufreq=4`、`thermal=1`；实测 2265/2956/3302/3148 MHz，高负载温度约 86°C |
| ADSP / 电池 | ✅ 工作 | `adsp=2`，与 ADSP 的 GLINK 通道已打通；电量 100%、充电电流 1496 mA 读数正常 |
| USB Host | ✅ 控制器已起 | `usb=2`（AppleUSBXHCI Host）已起来，内核含 HID/存储类驱动；暂未枚举到外设 |
| 拓展坞 / DP AltMode | 🚧 部分 | UCSI `stat=0x202b0000 conn=1 usb=1` 可读到插拔；AltMode `PAN_EN/ACK` 有收发，但 `svid=0`（未协商出 `0xff01` DP）、DP 未训练、`hpd=0`；OTG 5V VBUS 升压未打开；`PadDp` TPG 测试画面路径已编入 |
| iCloud / Apple 账户 | ❌ 未验证 | 已定位缺失项：802.11 介质下未调用 `ifnet_set_link_quality` → configd 的 LinkQuality 为 off → apsd 不连，登录走不完（参考一加平板 2 Pro v0.9.1 #190）；待移植 |
| 屏幕软键盘 | ❌ 不可用 | Accessibility Keyboard 弹不出，需虚拟 HID 键盘或外接键盘/拓展坞 |
| Stage 0 双系统菜单 | ⏳ 离线产物已有 | `stage0.bin`、`nt01-stage0-test.img` 等已生成，尚未上机；注意测试镜像为旧内核且缺 ath12k 固件 |

**当前启动参数要点**：`aks-screen-lock=0`（解 AKS 软锁屏，直接自动登录桌面）、`data-persist=2`（禁用 `data-reset=1`）、`root-partition=unixnu-root`、`data-partition=unixnu-data`、`wifi=3 wifi-aj=2`、`usb=2`、`adsp=2`、`cpufreq=4 thermal=1`、`gpu-metal=1 gpu-power=9`、`bluetooth=1`（仅蓝牙调试项）。

---

## 真机调试里程碑（2026-12-28 → 12-31）

- **12-28**：真机只读采集（`/proc/iomem`、GPT、sysfs、live DTB），确定 SM8650 板级参数、16 GiB 内存图（低 2 GiB + 空洞 30 GiB + 高 14 GiB）与 306 GiB 直连 UFS 方案（`unixnu-boot` / `unixnu-root` / `unixnu-data`）。
- **12-29**：16 KiB 页 XNU 与板级组件离线构建通过；定位早期无法启动的根因是 **DarwinBoot 块大小 2 MiB**，16 KiB 页 TTBR1 块映射要求 32 MiB 对齐（上游 gitlink `28bf7ae` 已改），更新后内核接管并点亮屏幕。
- **12-30**：进入 8 核 XNU 用户态，launchd boot tasks 全过（mount / enable-swap / MobileAsset / fips 等）；定位 AMFI/launchConstraints 需跳过 `AppleMobileFileIntegrity` policy（C39 路线）；确认 16 GiB 高内存窗口与 `data-persist=2` 持久化。
- **12-31 上午**：**首次进入中文 macOS 桌面**，触摸正常。关键不是触摸驱动，而是没有外接键盘触发了 **AKS 软锁屏**；加 `aks-screen-lock=0` 后直接进桌面。同期打通 WSL 本地 8–20 秒增量重封 AVB 镜像。
- **12-31 下午**：合入上游 Wi-Fi 修复 `4a80fa9`（配合 `wifi=3`），**Wi-Fi 真机确认可用**；接入 USB Host、UCSI/AltMode 遥测、PadDp 外接 TPG、DPU 直出诊断；对照一加平板 Pro（同为 SM8650）确认 NT01 音频为 4×AW88261 + I2C0 拓扑，提取 ACF。
- **12-31 晚（进行中）**：蓝牙完整驱动编入内核，真机开启即挂死。已定位并修复两处**内核线程自终止**（`thread_terminate(current_thread())` 在 `kernel_task` 线程上必 panic：`cutHere()` 停驻、`qbt_tty` 建节点线程与 driver 错误分支）；用 `btstage=1..8` 分段继续定位挂点。对照一加平板 Pro 发现 **启动顺序相反**（caihong 先给 WCN 7 路 RPMh rail 投票、等 rails 就绪后才起蓝牙；NT01 目前在 display late probe 里与 WiFi 并行起蓝牙）——待验证。
- **iCloud 调研**：参考一加平板 2 Pro 修复记录，定位 NT01 同样缺 Wi-Fi LinkQuality 上报。

---

## 已定位的关键技术问题

1. **32 MiB 块对齐**：16 KiB 页下 DarwinBoot 的 TTBR1 块映射要求 32 MiB 对齐，旧 revision `980cb3c`（2 MiB）会导致早期启动卡死；必须用 `28bf7ae`。
2. **AKS 软锁屏**：无外接键盘时系统进软锁屏而非自动登录；`aks-screen-lock=0` 直接进桌面。
3. **Wi-Fi 不可用**：旧内核缺 `4a80fa9` 的 SMMU/DMA 映射与固件读取修复；合并并加 `wifi=3` 后真机可用。
4. **蓝牙挂死（一）**：分段停驻函数误用 `thread_terminate(current_thread())`，XNU 对 `kernel_task` 线程自终止直接 `panic("thread_terminate")`（`thread_act.c:355`），配合 `-no_panic_reset` 表现为整机卡死。
5. **蓝牙挂死（二）**：`qbt_tty` 负责建 `/dev/cu.BLTH` 的重试线程在 devfs 就绪建完节点后自终止；driver 错误分支同理——均改为永久停驻，不再自终止。
6. **iCloud 登录走不完**：`IOEthernetInterface` + 802.11 介质（NT01 的 `en0` 正是 `kIOMediumIEEE80211Auto`）缺少 `ifnet_set_link_quality()` 调用，configd LinkQuality 恒为 off，apsd 不连；移植分档上报（未授权 -2；RSSI ≥ -75 → 100；≥ -82 → 50；否则 20）即可。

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

## 仓库结构

| 路径 | 说明 |
| --- | --- |
| `board.toml` / `configs/` | NT01 的 UniXNU Format 2 板级配置与 defconfig |
| `package/` | 设备适配 C/C++ 源码（触摸、Wi-Fi、电池/UCSI、显示、诊断探针等） |
| `patches/` | XNU 与设备补丁序列 |
| `dts/` | SM8650 / NT01 设备树 |
| `scripts/` | 采集、构建、校验与打包脚本 |
| `docs/` | 设备输入、固件与流程说明 |
| `STATUS.md` / `CONTINUITY.md` | 真机逐日调试记录与跨会话接续文档（源头是本地工作区） |
| `ci-workflows-disabled/` | 已停用的 GitHub Actions 工作流（当前不在云端构建） |

## 参考与致谢

- [`UniXNU/UniXNU`](https://github.com/UniXNU/UniXNU) —— UniXNU 框架与构建体系
- [`kaoyu726-alt/UniXNU-nt01`](https://github.com/kaoyu726-alt/UniXNU-nt01) —— NT01 上游设备适配基础（`b9b5773`）
- [`aeasy88/UniXNU-nt01`](https://github.com/aeasy88/UniXNU-nt01) —— 16 GiB DRAM 内存图修正（`c177aed`）
- [`breezeczz/UniXNU-caihong`](https://github.com/breezeczz/UniXNU-caihong) —— 一加平板 Pro（OPD2404，同为 SM8650）蓝牙 / DP / AudioReach 实机参考
- [`yzddmr6/onepluspad-2pro-macos`](https://github.com/yzddmr6/onepluspad-2pro-macos) —— 一加平板 2 Pro（erhai）Stage 0 启动模式与 iCloud/LinkQuality 修复参考
- [`UniXNU/QcaBluetooth`](https://github.com/UniXNU/QcaBluetooth) —— 高通蓝牙框架（`qbt_tty` → `/dev/cu.BLTH`）

## 联系方式

- 邮箱：**1017014456@qq.com**
- 也可以在 GitHub Issues 留言。
