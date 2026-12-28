# UniXNU 设备适配 · 一加平板 Pro（QVANISE / caihong）

本仓库是 UniXNU 的 `caihong` 设备适配仓库，面向一加平板 Pro（QVANISE / OP5D77L1，Qualcomm SM8650 / Adreno 750v2）。这里维护板级配置、UEFI / Project Mu 引导适配、内核侧硬件驱动、XNU 补丁以及零 Vulkan 的 Adreno 750 `NativeMetal` 构建与调优。其他机型的适配由各自的设备仓库维护，可从 UniXNU 的设备列表查找。 [UniXNU 主项目](https://github.com/UniXNU/UniXNU) · [设备列表](https://unixnu.com/devices/) · [NativeMetal 上游](https://github.com/UniXNU/NativeMetal)

## 当前主线

当前选定主线为 **macOS 27.3（26C62）· 原生 16 KiB 页 · NativeMetal Route 3（`v559`，基于上游 `UniXNU@e839161` PR #457 与 `NativeMetal@7634a87` PR #145）**，运行于 arm64e、原生 16 KiB CPU 页、8 核（2×A520 + 2×A720-low + 1×X4 + 3×A720-high）与 14.33 GiB 真实可用物理内存（`15,386,148,864` B，16 GiB LPDDR5X 扣除高通固件与 UEFI 保留区），通过直连 UFS 4.0 分区启动并完全保留 Apple 原装 System / Preboot / Cryptex 镜像（零 Apple 用户态修改）。当前主线的核心能力如下：

- **零 Vulkan 原生 Adreno 750 Metal 3 栈（NativeMetal Route 3 + Cross-Language LLVM LTO）**：基于上游 `UniXNU/NativeMetal`（PR #145）构建纯 `AIR → NIR → IR3` 与 `PM4` 渲染管线（零 Vulkan / Turnip / `metal2vulkan` 依赖，通过 arm64e PAC 审计），`ObjC++ + Rust .auth.bc + C++ pm4-a740` 全链路跨语言 LTO（内联 60+ 跨语言 FFI，零 `blr`/`xpaci`）；原生支持 Adreno 750（`0x43051401`，`system_profiler` 识别 `Qualcomm Adreno 750 (6 cores, Metal 3)`）硬件 VSC Tile Binning 与按条件启用的并发 Binning（`BV + BR`）、零拷贝 `NmCommandBatchView` + `Pm4RingArena` 直出环提交、`air-to-nir-v123-tpcap` 与并行着色器编译、ArmSmmu4K `WalkCoherent=1`（消除 99.87% 页表 `dc cvac`）+ 2 MiB L2 / 64 KiB 连续 L3 大页范围 TLB 失效（`TLBIVA`/`TLBIVAL`）与 SM8650 GPU LLCC `MAIR0=0x0000FFF4`；完整支持 Display P3 Extended **XR10（`552..555`）** 及零拷贝 `RGhA` 伴随面（`Photos.app` / Stage Manager 流畅渲染）、YCbCr→RGB GPU CSC（动态航拍壁纸 `90/90` 严格单调帧零回跳），以及外部持有者保护的 `CAMetalLayer` UBWC4 伴随面（修复 Windows App / RDP 按键闪烁）。
- **完整 SM8650 DPU 10.0 内屏与外接 DisplayPort 冷启/热插拔**：双 DSI 内屏分辨率 `3000×2120`（支持 `30/48/50/60/90/120/144 Hz` 七档原机时序与 ProMotion VRR）、4 分片 VIG/DMA 多图层合成（BGRA、10-bit `l10r`、FP16 `RGhA`、NV12、P010）、**全场景零解压错误 UBWC 4.0 扫描输出**（`UBWC_TABLE` 128 槽位零泄漏 + XNU `pmap_batch_set_cache_attributes` 批量 `WCOMB` `DC CIVAC` 刷新 + `10s` `gpuWrote` 防护 + `padBlankForSleep` 队列排空零死锁）、原厂 CSOT NT36532 QDCM 257 项 IGC + 17³ 3D Gamut LUTDMA 校准与 4×4 LUMA 自动 Dither、Display P3 / PQ / HLG `ColorElements`、非缩放 H/V/180° 硬件翻转、双路并发回写（CWB1），以及**外接 DisplayPort 冷启与热插拔直出点亮**（已实机验证 USB-C 扩展坞冷启直亮 `Mi Monitor 1920×1080@75Hz`，完整支持色彩/EOTF/双 LM 翻转与模式切换重训练）。
- **完整 Apple Metal 性能叠层（`MTL_HUD_ENABLED=1`）**：`NativeAdrenoMetalV2` 向 `FramePacing.framework` 上报命令缓冲区生命周期，内核 `IOMobileFramebuffer` 按 1:1 投递 `FrameInfo` 与 `RelbufInfo`，原生 Metal HUD 实时显示准确 `FPS`、`GPU ms` 与 `Frame Interval` 双曲线。
- **CPU / DDR / LLCC 调频、零陷阱 Timebase、PSCI C4 深睡与 S2idle 休眠**：通过 `PE_builtin_boot_args` 启用 `timebase-user=1`（`machdep.timebase_traps == 0`）并剥离 DEVELOPMENT 校验开销；SM8650 4 域 CPU EPSS + L3 DVFS（`PadCpuFreq.cpp`，P/Prime 核 2.96–3.30 GHz、L3 2.04 GHz、防 LMh 曲线与 `>=97°C/100°C` 安全封顶）配合 **DDR/LLCC 动态带宽投票**（`lvl=9/9`, `16.5 GB/s`）、真实 CCIDX 缓存上报（L1I/L1D 64 KB、L2 12 MB）、无锁每核 TEO 预测器驱动的 **PSCI C4 深度空闲**（`PadCpuIdle.cpp`）、**`deep=1` 平台 S2idle 休眠/唤醒**（MDSS 塌陷、RPMh TCS 2 / `mmcx.lvl` 重试序列化与面板冷恢复），以及 Adreno 750 GPU DCVS（稳态 903 MHz + 持久 IFPC 保活，`PreemptFaulted=0`, `RecoverHangs=0`, `IfpcActive=1`）。
- **纯整数 6 扬声器 + 双麦克风专业音频 DSP 与完整 CoreAudio HAL**：ADSP `adsp_apps` GPR + Secondary TDM 驱动 6 颗 AW88261 SmartPA 功放；端到端 32-bit Q28 多客户端零削波共享环，内置纯整数 ARM64 `SMULH` 57-bit 音频 DSP 引擎（`-142.5 dB` THD+N，单核占用 `<1%`）：实机声学标定 **`2800 Hz`** LR4 24 dB/oct 主动二分频（`1.6–4.0 kHz` 平坦度 `±1.4 dB`）、75 Hz 4 阶低切保护、5 段箱体参量 EQ、音量自适应等响度、虚拟低音、3 段 MBDRC、M/S 声场展宽与声学串扰消除、独立高/低音保护限幅、4 向屏幕旋转声道映射、5 组音效预设与双麦降噪调理；`QVANISEAudio.driver` 提供完整 CoreAudio 输出/输入音量、静音、左右平衡控制，配套 `pad-audio` CLI 实时调节。
- **直连 UFS 4.0 MCQ + ICE 零拷贝 DMA**：支持多提交队列（MCQ）、内联加密引擎（ICE）与 UCD PRDT 直接流式传输，完整支持双系统共存与在线 APFS 数据持久化。
- **WCN7850 Wi-Fi / 原生蓝牙、官方键盘双模、44 路温控与 USB-C 主机**：WCN7850 PCIe/MHI Wi-Fi（`en0` / CoreWLAN）；原装 `bluetoothd` + `BlueTool` 驱动蓝牙，`unixnu-coverd` 实现官方一加键盘磁吸 Pogo <-> 无线 BLE 约 1 秒自动双模切换（含 5 指原生 Apple MT2 触控板、电量上报与唤醒 ACK 重试）；全量 44 路 TSENS v2 传感器接入 `AppleSMCSensorDispatcher`；`PadUsbDwc3` + `ArmDTPlatform` 电源树实现 USB-C Host 双口（`ports=2`）与 PD-Source UFP `UCSI SET_UOR(DFP)`；`PadPmicGlink` 支持满电/高温充电旁路与 `PD_SDP` 扩展坞 5V 3A 兼容。
- **媒体、视频硬编解码与系统安全集成**：SM8650 `Iris33` VideoToolbox 硬件编解码（H.264/HEVC 4K 10-bit 解码与 enc v2 编码）、`music-bridge`（fMP4 FairPlay 解析、瞬态 KSM HTTP `5xx` 退避重试与会话保护，实机支持 Apple Music AAC / ALAC 无损播放）与 `NativeAES`/`FairPlayIOKit`/`AppleKeyStoreState`（软件 keybag 与 macOS 27.3 全套 selector）/`AppleCredentialManager`，预链接 `__NATIVE_RODATA` RNX 分段，保持 SIP 开启同时支持 `vm.cs_library_validation=0`。

## 实机基准与 9 项全量验收表现（当前高水位：`v554` / `v555` / `v559`）

以下为一加平板 Pro 真机 macOS 27.3（`26C62`，`144 Hz` 面板）完成全 9 项实机验收通过的**当前生效高水位基准**（`v554` 全 9 项 `239,286` GPU jobs / `53,316/53,316` 抢占 / `187,804` 次 UBWC 检查 + `v555` 3DMark 全彩复核 `30,640` 次检查 + `v559` RDP/CP2077 复核 `54,184` 次检查：全程 `hw.qvanise_gpu_fault_reset = 0`、`ContextFaultCount = 0`、`PreemptFaulted = 0`、`RecoverHangs = 0`、`IfpcActive = 1`、`WalkCoherent = 1`、`machdep.timebase_traps = 0`、`WindowServer` 0 CB 错、`UBWC_STATUS data_errors = 0, meta_errors = 0`、`UBWC_TABLE` 零泄漏）：

| 验收项 | 当前高水位实测结果 | 备注 / 核验条件 |
| --- | --- | --- |
| **1. 桌面与高负载稳定性** | Desktop / Finder / Safari / Mission Control / Photos / 动态壁纸 / Windows App (RDP) 全清晰流畅 | `WindowServer` 0 CB 错、`gpu_fault_reset=0`、航拍壁纸 `90/90` 唯一递增帧、RDP 3.5s 静置零黑闪、`UBWC data_errors=0` |
| **2. 《赛博朋克 2077》`-benchmark`** | 未插电冷机 **`44.57 / 31.89 / 63.98 FPS`**（`v546` @ `batt 20→24°C`）；插电 9V QC **`44.56 / 31.70 / 63.37 FPS`**（`v559` @ `batt 19→22°C`，`2,864` 帧） | `1024×724`，FSR2 Q3，Custom/Low；`NM-PROF=2` GPU **`2.281 ms`**（Q2 `2.421` / Q3 `2.331` / Q4 **`2.076 ms`**），CPU 驱动 **`1,133.8 µs`**（`ser=0.0 µs`, `emit 316.8 µs`） |
| **3. 3DMark（SNL 1440p & WLE 4K）** | SNL 冷机 **`12.4728 FPS`** / 紧接 CP2077 暖态 **`11.9008 FPS`**（`v554`；`v555` 含实景截屏 `11.8982 FPS`）；WLE 冷机 **`26.6282 FPS`** / 连续热态 **`21.2388 FPS`**（`v554`） | 全彩实景截屏核验通过，全程 `UBWC data_errors=0` |
| **4. Geekbench 6.7.1** | Metal GPU **8/8**（**`85s`** `v546` / `86s` `v554`）；CPU **32/32**（**`325s`** `v536` / `330s` `v554`） | `0 failed validation`，全核满载零抢占挂起 |
| **5. `llama.cpp`（Qwen2.5-1.5B Q4_K_M）** | Metal `fa=0`: **`15.00 / 9.00 t/s`**；`fa=1`: **`15.52 / 8.57 t/s`**；CPU `1T/4T/6T/8T`: **`12.14 / 29.50 / 31.47 / 17.92 t/s`** | `v554` 实测 `fa=0 15.00/8.98`、`fa=1 15.38/8.52`、`llama-cli -t 4 29.58 t/s` 语义精确，长计算期间 `IfpcActive=1` 且 `UBWC data_errors=0` |
| **6. 7-Zip 26.06 & 系统态** | 1T **`7,657 MIPS`**（`v546`）/ 8T **`38,881 MIPS`**（利用率 **`769%`**，`v554`） | `machdep.timebase_traps=0`、DDR/LLCC `lvl=9/9 16.5 GB/s fail=0` |
| **7. P0-1 桌面 144 Hz 动效与全屏** | `S14 Finder Scroll` **`144.8 fps`**、`S7 Opaque` **`145.0 fps`**、`S12 Cold-Wake 24L` **`142.4 fps`**、`S2b MC` **`136.9 fps`**、`S3 Genie` **`132.5 fps`**、`S6 Apps` **`119.6 fps`** | `PadFsProbe` `--light` **`606.5 / 566.7 ms`**、`--heavy` **`687.3 / 629.8 ms`**（`v554` 双项最快） |
| **8. P0-2 Safari / WebKit 基准** | **Speedometer 3.1 `21.6 ± 1.5`**（`v554`）；**MotionMark 1.3 `2,103.09 @ 60fps`**（`v536`；`v554` `2,058.23 ± 1.67%`） | 原生 `WKWebView` + `WebKit.GPU` Metal |
| **9. P0-3 DPU 扫描与 UBWC 完整性** | `PadDisplayBench scaled` `720/720` `errors=0`（**`110.63 Hz`** @ `144 Hz` / **`119.66 Hz`** @ `120 Hz`） | `v554` `187,804` 次 + `v555` `30,640` 次 + `v559` `54,184` 次检查 `UBWC data_errors=0`、`PANEL errors=0 rollback=0/0`、`underrun=(0,0,0)` |

## 板载硬件适配状态

以下状态限于一加平板 Pro（QVANISE / `caihong`）的 macOS 27.3（`26C62`）原生 16 KiB 页适配。

| 硬件 | 当前状态 | 待验证 / 限制 |
| --- | --- | --- |
| 启动、CPU、空闲与休眠 | 主线实机直启 macOS 桌面并可正常重启回 Android。原生 16 KiB 页（`hw.pagesize=16384`），`machdep.timebase_traps=0`，8 核 4 域 EPSS + L3 DVFS（2.96–3.30 GHz）+ DDR/LLCC 动态投票（`16.5 GB/s`），真实 CCIDX 缓存上报，可用物理内存 14.33 GiB；PSCI C4 TEO 深空闲与 `deep=1` S2idle 休眠/唤醒均已实机验证。 | 长时间极端低电待机与所有外设组合休眠边角场景。 |
| UFS 4.0 与 APFS | 直连 UFS LUN 0 启用 MCQ + ICE 零拷贝 DMA 与 UCD PRDT 直接流式传输（1 GiB Boot FAT + 17 GiB Verified System + 可写 APFS Data，无 RAM disk），双系统共存与在线持久化已验证。 | 极端意外断电长期持久性。 |
| 屏幕、DPU、外接 DP 与 Adreno 750 | 双 DSI `3000×2120` 30–144 Hz 七档时序/ProMotion、多图层（BGRA/10-bit/FP16/NV12/P010）、原厂 QDCM IGC + 17³ Gamut + 自动 Dither、Display P3/PQ/HLG、Extended XR10（`552..555`）、YCbCr→RGB 动态壁纸 CSC、非缩放硬件翻转、双路并发回写、双 KTZ8866 11-bit 背光与**全场景 0 错误 UBWC 4.0** 均已实机验证；**外接 DisplayPort 冷启与热插拔**已实机验证 `Mi Monitor 1920×1080@75Hz` 扩展双屏直出；零 Vulkan `NativeMetal V2`（Cross-LTO）通过全 9 项验收。 | 更高分辨率（4K/HDR）外接 DP 显示器组合测试；`scaled/yuv + flip` 依硬件边界安全回退 GPU 合成。 |
| 触摸、手写笔、键盘与按键 | Novatek 触控与手写笔、Hall 磁吸盖板防抖、SPMI 电源键/音量键、官方磁吸 Pogo 键盘（含亮度键、原生 Apple MT2 触控板手势与唤醒 ACK 重试）均已实机验证。 | 极端多指与更多第三方应用手势细节。 |
| WCN7850 Wi-Fi | PCIe0 + 128 MiB DMA + MHI mission mode 及异常重训练/看门狗加固就绪，`en0` 支持 WPA2-PSK/CCMP 联网、DHCP、SSH 与双向传输。 | 系统设置图形界面切网、热点与部分休眠后重连场景。 |
| 蓝牙与键盘双模 | 原装 `bluetoothd` + `BlueTool` 驱动 WCN7850 UART 蓝牙，Classic BR/EDR 与 BLE SMP 绑定可跨重启保持；`unixnu-coverd` 实现官方键盘有线 Pogo <-> 无线 BLE 自动双模切换。 | 蓝牙音频（A2DP/HFP）与更多 BLE 外设。 |
| 音频（6 扬声器 + 双麦克风） | ADSP `adsp_apps` GPR + Secondary TDM + 6×AW88261 功放、32-bit Q28 零削波共享环、纯整数 57-bit 专业 DSP（`2800 Hz` LR4 分频 / EQ / 3 段 MBDRC / M/S / 声学串扰消除 / 4 向旋转 / 双麦降噪）与 `QVANISEAudio.driver` 完整 CoreAudio HAL 音量/静音/平衡/输入控制、Apple Music AAC/ALAC 播放均已实机验证。 | USB-C 音频配件与更多会议通话回声消除调优。 |
| 视频硬编解码（Iris33） | SM8650 `Iris33` VPU 已接入 macOS VideoToolbox，实机验证 H.264/HEVC 解码（最高 4K 10-bit）、enc v2 硬件编码、动态壁纸 P3 零拷贝刷新及 MVS0C 自动挂起/恢复。 | VP9 / AV1 硬解与 4K 10-bit 硬编。 |
| 相机（前后双摄） | 前摄 SC820CS（`0xd154`）与后摄 SC1320CS（`0xc658`）已通过 Apps SMMU bypass + 双 10 MiB ping-pong DMA 实机验证连续前后切换采帧。 | 桌面端 TCC 授权后的完整 AVFoundation / UVCAssistant 端到端录像。 |
| 温控、电池与充电 | 44 路 SM8650 TSENS v2 传感器接入 `AppleSMCSensorDispatcher`；电量计、充电遥测、配件电量、`PD_SDP` 扩展坞 5V 3A 兼容以及满电/高负载高温充电旁路已接入。 | 控制中心电池 UI 细节完善。 |
| USB（DWC31） | DWC31 控制器、QMP PHY、`ArmDTPlatform` USB 电源树、PD-Source UFP `UCSI SET_UOR(DFP)`、DP AltMode 协同保护与 USB-C Host 双口（`ports=2`）均已实机验证。 | 桌面端 USB Device 模式与更多高带宽扩展坞组合测试。 |

## 仓库目录结构

- [board.toml](board.toml)、[feeds.toml](feeds.toml)：板级配置（Format 2）与上游组件源定义；本地机器路径通过被忽略的 `local.toml` 覆盖（模板见 [local.toml.example](local.toml.example)）。
- [configs/](configs/)、[dts/](dts/)：macOS 27.3 原生 16 KiB 内核配置（`qvanise_macos_defconfig`）与板级设备树（`qvanise.dts`）。
- [firmware/](firmware/)：Project Mu / UEFI `caihongPkg` 引导平台源码与 DarwinBoot / 内存窗口补丁。
- [package/](package/)：纯内核侧板级驱动源码与检入的板级硬件头文件，涵盖 Adreno 750 KMD / DCVS / Coherence / SlabPool（`PadA750*.inc`、`PadA750*Source.h`、`QvaniseGmu*Source.h`）、CPU 4 域 EPSS + L3 + DDR/LLCC 调频与 PSCI C4 TEO 空闲（`PadCpuFreq.cpp`、`PadCpuIdle.cpp`）、DPU 10.0 全特性扫描输出/QDCM/LUTDMA/色彩/翻转/回写（`PadDpu*`、`PadDpuPanelData.h`、`PadExternalDisplay.cpp`、`PadDp.*`）、6 扬声器 + 双麦纯整数 DSP（`PadAudio.cpp`、`PadAudioDsp.{h,c}`、`PadAudioAbi.h`）、`Iris33`（`PadIrisInputs.h`）、`AppleKeyStoreState` 软件 keybag（`package/keystore/`）、`music-bridge`（`package/music-bridge/`）、USB DWC3 + `ArmDTPowerTree.h`、PMIC GLINK 充电与旁路、直连 UFS 4.0 存储、WCN7850 Wi-Fi/蓝牙（`PadWifiProfile.inc`、`PadBluetoothFirmware.inc`）、44 路 TSENS 温控、KTZ8866 背光、触控/手写笔与 Pogo 键盘触控板。
- [patches/](patches/)：面向 XNU 内核（`patches/xnu/series` 与 `patches/xnu/edge-series`，含 `qvanise-builtin-boot-args.patch`、`qvanise-pmap-batch-wimg-flush.patch` 等）与 Mesa `ir3`（`patches/mesa/`）的增量补丁序列。
- [drivers/](drivers/)：原生 CoreAudio HAL 插件（[drivers/PadAudioHal/](drivers/PadAudioHal/)）；零 Vulkan 原生 Adreno 750 Metal V2 前端插件基于上游 [UniXNU/NativeMetal](https://github.com/UniXNU/NativeMetal) 构建并以独立只读 GPU addon 挂载加载。
- [scripts/](scripts/)、[toolchain/](toolchain/)、[tools/](tools/)：Linux 跨平台 arm64e 内核/驱动构建脚本、跨语言 LLVM LTO Rust PAC 包装器（`toolchain/pad_rust_arm64e.cpp`）、预链接工具（`tools/xnuprelink/`）、音频实时控制 CLI（`scripts/pad-audio`）、实机性能/流畅度/WebKit/DPU 验收工具（`tools/PadDesktopAnimAudit.m`、`tools/PadFsProbe.m`、`tools/PadWebBench.m`、`tools/PadDisplayBench.m`）以及双模启动打包与远端部署脚本（`build_pad_storage_kernel.py`、`build_pad_native_metal_r3.py`、`stage_pad_dualmode.py`、`pad_remote_boot.py`）。
- 许可证见 [LICENSE](LICENSE)（**源码可见协议 `NC-NR-MITNC-1.0`：仅限个人非商业学习与测试，禁止商用、禁止分发/再发布、禁止 Anthropic / Claude 及相关抓取/训练/服务使用**）及 [LICENSES/](LICENSES/)（保留上游 `UniXNU` `BSD-2-Clause-Patent` 原许可声明）。各源码文件保留其 SPDX 标记。

完整重建需要匹配的 Linux arm64e 工具链、上游 UniXNU 源码以及自行准备的 Apple 系统输入与本机厂商固件。Apple 系统镜像、XNU 原厂源码、编译产物、本地构建记录（`evidence/`）、固件二进制与设备私有密钥均保存在 Git 之外（见 [.gitignore](.gitignore)）。

## 主线构建产物与本地核对

当前选定主线（**`v559`**）的关键构建与校验摘要：

- **内核（`kernel.macho`）**：SHA-256 `94c72f795f4888be764b8908a2a0871f377caeab992214e4939aa5683b3758a0`
- **Metal 前端（`NativeAdrenoMetal.bundle`）**：`CDHash 6aa72a58bf93c237dca3a5c0dec8c1c2b47d3062`（`16,427,024` B，SHA-256 `a6352d02915f66e7b4939c12061a13f9de4b8f9683331e2f7d5b74dd955c22fa`，Cross-Language LLVM LTO + PAC 审计通过，零 Vulkan）
- **GPU Addon（`addon.bin`）**：SHA-256 `abb478918b73004d632398310f8f23d1ed5f66868b969420ef457c36f3fdacf6`
- **Boot FAT（`out/power-caihong/v559/boot.fat`）**：SHA-256 `6178e8c5403a833fb1750b37d301551d767c429107c72c5e5658fd1ce5b08aec`

本地典型构建与部署流程（Linux 主机）：

```sh
# 1. 编译原生 16 KiB arm64e 内核（使用隔离的 pad-toolchain）
UNIXNU_TOOLCHAIN=.cache/pad-toolchain python3 scripts/build_pad_storage_kernel.py \
  --direct-ufs --edge-scheduler --gop-display --dpu-commit-active \
  --backlight-pm --dpu-fence-gate --a750-graphics --a750-cp-timestamps \
  --a750-upstream .cache/pad-metal-linux/qvanise-adreno740-pr39 \
  --wifi-stack --bluetooth --iris33

# 2. 编译零 Vulkan 原生 Adreno 750 Metal V2 插件（含 Cross-LTO、PAC 审计与签名）
python3 scripts/build_pad_native_metal_r3.py

# 3. 打包双模启动镜像（Boot FAT + TrustCache + GPU addon）
python3 scripts/stage_pad_dualmode.py \
  --parent out/power-caihong/v558 \
  --kernel-build evidence/direct-ufs-edge-kernel-build.json \
  --music-bridge out/power-caihong/music-bridge \
  --gpu-bundle out/gpu-a750-inputs/linux-native-metal-r3 \
  --output out/power-caihong/v559

# 4. 刷入 Boot 分区并启动 macOS（USB 或 Android 无线调试）
python3 scripts/pad_remote_boot.py --boot-build out/power-caihong/v559
```
