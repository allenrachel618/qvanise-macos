# NT01 显示管线（横屏零拷贝直出，v9c）

## 目标

面板原生时序为竖屏 `1800×2880 @120Hz`。要求最终桌面为横屏 `1440×900 pt @ 2880×1800 px`（2x HiDPI），
同时由 DPU 直接扫描输出（不经内核 CPU 拷贝/旋转）。

## 架构（v9c）

1. **驱动声明无硬件旋转**（GopFramebuffer `9c23b508`，`drivers/GopFramebuffer/`）：
   `IOMFBSupportsRotation=false`、`SupportsRotation=false`、`IOMFBDisableFlip=true`、
   `IOMFBNumLayers={"FullFrameRequired"=1}`。面板保持 1800×2880 原生时序。
2. **WindowServer 侧软件旋转 90°**：通过 MonitorPanel 私有 API
   `[MPDisplayMgr sharedMgr] → -displayWithID: → -setOrientation:90`（`tools/nt01-rot.m` 封装为 `nt01-rot rotate 90`），
   然后用 `CGConfigureDisplayWithDisplayMode` 选择横屏 HiDPI 模式
   `1440×900 pt @ 2880×1800 px` 并 `kCGConfigurePermanently` 持久化（`/Library/Preferences/com.apple.windowserver.displays` 中
   `Rotation=90, Wide=900, High=1440, Scale=2`）。
3. **内核 staging 适配**（`scripts/build-nt01-drivers-27.py`，在 `NativeLegacyDisplay.cpp` 的 9c23b508 新结构上打锚点补丁）：
   - `fb-ignore-dst`：`kickOnce` 的 `nativeFull` 只要求 `srcRect` 全幅 + surface ≥ 显示尺寸，
     忽略旋转 swap 的 dstRect 子矩形（95.625%：`G=(39,116,1722,2754)`），使 WindowServer 旋转后的
     全幅 surface 直接走 DPU 直出，不走 `native_legacy_blit_scaled`（CPU 逐像素缩放，约 16–19 ms/帧）。
   - `fb-full-only`（默认 0，实验开关）：`validateSwap` 遇非全幅 dstRect 直接拒绝。实测 WindowServer 只会
     以 ~390 次/秒重试同一 swap 而不回退 GPU 合成，因此默认关闭，仅保留作诊断。
   - `fb-rotate=0`：v9c 不做内核侧 CPU 旋转（旧的 `fb-rotate=1/3` 内核 tile 旋转路径保留作回退）。
   - `dpu=2 dpu-scanout=2`：启用 DPU 直出。
4. **交换遥测**（`package/Nt01DisplayProbe.cpp`）：`native_legacy_swap_validation_observed` 记录最近一次 swap 的
   接受/拒绝、尺寸、src/dst 矩形、旋转与序号，`kern.nt01_perf_diag` 缓冲从 448 扩到 768 字节并在末尾输出：
   `SW=<acc>/<rej>/<reason> D=<W>x<H> S=<sx>,<sy>,<sw>,<sh> G=<dx>,<dy>,<dw>,<dh> R=<rot> sq=<seq>`；
   同行的 `direct_flips`、`COPYN`、`XFER`、`FL/CP` 等来自 `kern.nt01_dpu_diag` / `kern.nt01_perf_diag`。

## 判定标准

| 指标 | v9c 正常值 |
| --- | --- |
| `kern.nt01_dpu_diag` | `DPU state=0x80000003 ... DIRECT direct_flips=<持续递增> maps=3 map_fail=0 copy_path_swaps=0` |
| `kern.nt01_perf_diag` | `FL=0us CP=0us KB=0 FMT=0 XFER=0 COPYN=0`，`SW=<N>/0/0 D=1800x2880 S=0,0,1800,2880 G=39,116,1722,2754 R=0` |
| `nt01-rot status` | `rot=90 bounds=1440x900 mode=1440x900 pt (2880x1800 px @ 120.0 Hz)`，`[ns] mainScreen=1440x900 backing=2.00` |

## 源码与补丁位置

- `drivers/GopFramebuffer/`（上游 `9c23b508` 快照，29 文件）
- `patches/gopframebuffer/0001..0007-*.patch`（`c24022f → 9c23b508` 的 7 个上游补丁，逐补丁 `.patch`）
- `scripts/build-nt01-drivers-27.py`（staging：锚点补丁 + touch 固件嵌入 + 驱动归档）
- `package/Nt01DisplayProbe.cpp`（遥测）
- `tools/nt01-rot.m`（旋转/HiDPI 模式工具，编译命令见 `docs/REPRODUCE.md` 或 `tools/build-userland.sh`）
