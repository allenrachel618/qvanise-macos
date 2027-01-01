# NT01（努比亚平板 Pro / PQ83P02）macOS 27.3 复现指南（无需本地 Mac、无需作者私有文件）

本指南的目标：任何拥有同型号设备的人，只要有一个 GitHub 账号、一台 Windows 或 Linux 电脑，
就能从本仓库源码编译出行为等价的 NT01 macOS 27.3 内核与 boot 镜像、以单次纯内存
`fastboot boot` 启动真机，并读到与 `v9c` 发布一致的诊断数据。

内核在 GitHub Actions 的 `macos-26` runner 上用公开的 Xcode 26 SDK 编译（这一步不需要你拥有 Mac，
也不需要任何 Secret）；打包、签名、刷机、旋转屏幕、诊断全部是普通 Python/shell/adb/fastboot，
Windows、Linux、macOS 命令等价。

---

## 硬前提（缺一不可）

| 项目 | 要求 |
| --- | --- |
| 设备 | 努比亚平板 Pro，内部型号 `NT01` / `PQ83P02`（SM8650 / Adreno 750，16 GiB + 512 GiB） |
| Bootloader | 已解锁 ABL（`fastboot flashing unlock` 完成，未解锁设备会拒绝 `fastboot boot`） |
| boot 分区 | 96 MiB（`0x6000000` 字节）；所有镜像恰好 `100,663,296` 字节 / SHA-256 见 Release |
| UFS 分区 | 已按 306 GiB 直连 UFS 方案准备好 `unixnu-root` / `unixnu-data` 等分区（见 `docs/DUAL-BOOT.md`） |
| 电脑 | Windows 10/11 或 Linux x86_64；Python 3.11+；`adb` + `fastboot`（Android platform-tools）；`git` |
| 账号 | 一个 GitHub 账号（用于在 fork 中运行 Actions；公开仓库 macOS runner 不需要付费额度） |
| 网络 | 能访问 `github.com`、Apple IPSW CDN（`updates.cdn-apple.com`）与 Homebrew（执行在 Actions runner 上） |

> 不需要：本地 Mac、Xcode、本地私有工作区（未公开）、任何 Secrets（`check` 与 `kernel` 模式）。
> 只有 `firmware` / `full` 模式需要你自己的原厂镜像 URL（见步骤 19）。

---

## 20 个步骤

### Step 1. 准备电脑环境（Windows / Linux）

Linux：
```bash
sudo apt-get update && sudo apt-get install -y git python3 python3-pip curl unzip android-tools-adb android-tools-fastboot
python3 -m pip install --user cryptography   # AVB 签名（可选；没有时脚本回退到 openssl CLI）
sudo usermod -aG plugdev "$USER"   # 重新登录，使 udev 规则对普通用户生效
```
Windows PowerShell（推荐装 platform-tools 并用其自带 adb/fastboot）：
```powershell
winget install --id Git.Git -e
winget install --id Python.Python.3.12 -e
# 下载 https://dl.google.com/android/repository/platform-tools-latest-windows.zip 并解压到 C:\platform-tools
$env:Path += ";C:\platform-tools"
python -m pip install cryptography   # AVB 签名（可选；没有时脚本回退到 openssl CLI）
adb version; fastboot --version; python --version
```
**期望输出**：`adb`/`fastboot` 打印版本，`python --version` ≥ 3.11。
**失败排查**：Windows 设备管理器里出现未知 ADB/Fastboot 接口时，用 Android 官方 USB 驱动或
Zadig 将接口绑定为 WinUSB；Linux 需要 udev 规则（`adb devices` 不再显示 `no permissions`）。

### Step 2. 获取仓库并检出 v9c 源码标签

```bash
git clone https://github.com/allenrachel618/qvanise-macos.git
cd qvanise-macos
git fetch --tags
git checkout v9c          # 或 main（包含 v9c 之后的文档/工具更新，行为一致）
```
Windows PowerShell 命令相同（Git for Windows）。
**期望输出**：`git describe --tags` 输出 `v9c`（或在 `main` 上 `git log --oneline -1` 显示提交）。
**失败排查**：`git: command not found` 回 Step 1；公司网络拦截 GitHub 时改走 ssh 或镜像。

### Step 3. 本地离线自检（不需要 Xcode / Mac）

```bash
python3 scripts/check-repro.py
python3 -m unittest scripts/test_nt01_drivers.py -v
python3 -m py_compile scripts/*.py tools/*.py
```
Windows PowerShell 把 `python3` 换成 `python` 即可。
**期望输出**：一串 `PASS ...`，最后 `CHECK_REPRO_OK`；单元测试 `OK`。
**失败排查**：若提示缺少 `drivers/GopFramebuffer` 等，说明没有完整检出仓库（检查 `git status` / 是否 shallow 漏文件）；
若 `board.toml kernel_args equals v9c baseline` 失败，确认你检出的是 `v9c` 或更新标签而不是旧提交。

### Step 4. 在 GitHub 上启用工作流并运行 `mode=check`

1. 在 GitHub 上 fork `allenrachel618/qvanise-macos`（或把仓库推到你自己的公开仓库）。
2. 打开 **Actions → NT01 macOS 27.3 Build → Run workflow**，`mode` 选 `check`，点击运行。
3. 等 `Offline check (no secrets)` 变绿。

**期望输出**：工作流成功；日志末尾出现 `CHECK_REPRO_OK` 与 `OK`（unittest）。
**失败排查**：Actions 被 fork 默认禁用时，在 Actions 页点 “I understand my workflows, go ahead and enable them”；
`dts`/脚本错误会直接给出文件名与行号。

### Step 5. 运行 `mode=kernel`（零 Secret 云编译内核）

在 **Actions → NT01 macOS 27.3 Build → Run workflow** 中把 `mode` 选为 `kernel`、`runner` 保持 `macos-26`。
该任务会：检出 pin 住的 `UniXNU/UniXNU` core（commit 见 `configs/companion-pins.toml`）→ 覆盖本仓库
`drivers/` 里的 GopFramebuffer `9c23b508`、AppleKeyStoreState `25b0619f` 等快照 → 安装 Homebrew 工具 →
运行 `scripts/build-nt01-kernel.py`（bootstrap XNU → 11 个静态库 → `libNt01Bt.a` → 最终链接含
`-force_load libNt01Bt.a` → XnuPrelink 对照 Apple 26C5035r kernelcache 预链）→ 编译用户态工具。

**期望输出**（日志与 artifact `nt01-kernel-<run_id>`）：
```
KERNEL_RAW 143589376 <sha256>      # 具体 sha 可因编译路径/时间戳不同，但与发布版行为等价
KERNEL_GZ  <bytes> <sha256>
CI_KERNEL_OK
USERLAND_OK out/userland
```
**失败排查**：
- `No usable Xcode found`：runner 镜像里没有 Xcode 26，换 `runner=macos-26` 重跑；
- Homebrew 安装失败：重跑 workflow（runner 缓存/网络抖动）；
- IPSW range 请求失败：重跑即可（脚本对 408/429/5xx 有重试，第二次运行会命中缓存）；
- 首次冷构建约 40–90 分钟；`timeout-minutes: 350` 足够。

### Step 6. 取回并解压内核 artifact

在 workflow run 页面底部下载 `nt01-kernel-<run_id>.zip` 并解压到 `out/`：
```bash
# Linux / macOS（Windows 用 Expand-Archive）
unzip nt01-kernel-*.zip -d out
gunzip -c out/kernel.macho.gz > out/kernel.macho   # 或保留 .gz
sha256sum out/kernel.macho                          # Windows: certutil -hashfile out\kernel.macho SHA256
```
**期望输出**：`out/kernel.macho` 是约 143 MB 的 `MH_EXECUTE` arm64e Mach-O（文件头 `cf fa ed fe`）。
**失败排查**：`out/kernel.macho` 很小/是文本 → 下错 artifact，确认下载的是 `nt01-kernel-*`。

### Step 7. 没有本地 Mac 时如何本地重编（仅在拥有 Mac 时使用）

Windows/Linux 用户可跳过本步：内核编译只在 Actions 上完成。Mac 等价命令：
```bash
git clone https://github.com/UniXNU/UniXNU.git UniXNU
git -C UniXNU checkout "$(grep -A2 '\[companion.unixnu\]' configs/companion-pins.toml | grep commit | cut -d'"' -f2)"
git -C UniXNU submodule update --init --recursive
python3 scripts/prepare-unixnu-tree.py --unixnu UniXNU --device .
brew install llvm lld mtools dtc cmake ninja pkgconf bison zstd openssl@3 unifdef lzfse
python3 scripts/build-nt01-kernel.py --unixnu UniXNU --device . --out out
bash tools/build-userland.sh out/userland
```
**期望输出**：与 Step 5 相同（`KERNEL_RAW ...` / `CI_KERNEL_OK`）。
**失败排查**：必须 `xcode-select -p` 指向 Xcode 26（含 iPhoneOS SDK）。

### Step 8. 下载并校验 v9c Release 基准镜像

```bash
# Linux / macOS；Windows PowerShell 可用 Invoke-WebRequest + certutil
curl -fL -o boot-t16b-next-full-v9c-ignoredst.img \
  https://github.com/allenrachel618/qvanise-macos/releases/download/v9c/boot-t16b-next-full-v9c-ignoredst.img
sha256sum boot-t16b-next-full-v9c-ignoredst.img
```
**期望输出**：
```
641d62d384bc253c009dfeea47054506cf0cd144f6e5a5108ead25166723051d  boot-t16b-next-full-v9c-ignoredst.img
```
大小 `100663296` 字节（96 MiB）。Windows：`certutil -hashfile boot-t16b-next-full-v9c-ignoredst.img SHA256`。
**失败排查**：sha 不匹配或 404 → 重新下载；不要用第三方转存的镜像。

### Step 9. 直接用 v9c 镜像单次纯内存启动（不刷入任何分区）

先让平板进入 fastboot：HyperOS 里 `adb devices` 确认在线后 `adb reboot bootloader`（或关机后按住
音量下 + 电源）。`fastboot devices` 应列出一个序列号。
```bash
python3 tools/single_ram_boot.py --image boot-t16b-next-full-v9c-ignoredst.img \
  --sha256 641d62d384bc253c009dfeea47054506cf0cd144f6e5a5108ead25166723051d
```
Windows 若 adb/fastboot 不在 PATH：追加 `--tools-dir C:\platform-tools`。
**期望输出**：
```
[ram-boot] fastboot boot accepted; waiting 45s ...
[ram-boot] done (single RAM boot; nothing was flashed).
```
约 40 秒后平板进入中文 macOS 桌面。脚本只执行一次 `fastboot boot`，**永不执行 `fastboot flash/erase`**。
**失败排查**：
- `no fastboot or adb device found`：驱动/线材问题，或设备未进 bootloader；
- `FAILED (remote: 'Permission denied')`：ABL 未解锁；
- `FAILED (remote: 'unknown command')`：进错了模式（例如在 fastbootd 而不是 bootloader）；
- 黑屏/重启：确认镜像是 96 MiB 且 sha 正确，换更短的 USB 线直连电脑。

### Step 10. 用自己编的内核重建等价的 boot 镜像

把 Step 6 得到的 `out/kernel.macho` 替换进 v9c 基准镜像并重新做 UNXNFAT1 + AVB 签名（Windows、Linux、macOS 通用）：
```bash
python3 tools/local_avb_pack.py \
  --base boot-t16b-next-full-v9c-ignoredst.img \
  --kernel out/kernel.macho \
  --out boot-nt01-repro.img \
  --verify-avb
sha256sum boot-nt01-repro.img
```
**期望输出**：`LOCAL_PACK_OK out=boot-nt01-repro.img size=100663296 sha256=... elapsed=...`。
**失败排查**：
- `TianoCompress not found`：Windows/Linux 使用仓库自带的 `tools/tiano/bin/...`；若你的平台没有预编二进制，
  运行 `sh tools/tiano/build.sh`（需 `gcc`/`cc`）；
- `FAT full`/`readback mismatch`：base 镜像不是 v9c 或已被改坏，重新执行 Step 8；
- `verify-avb` 失败：打包脚本内部已严格验签，失败说明 `--base` 被截断。

### Step 11. （可选，iCloud 兼容层）ADT 身份与 trustcache 追加

v10a 起为 Apple 账户登录加入 BAA 兼容 dylib 与设备身份。没有本地 Mac 时用 Actions artifact 的
`out/userland/libunixnu_baa_compat.dylib`（Step 5/13 产出）。打开镜像中的 ADT/trustcache：
```bash
python3 - <<'PY'
import sys; sys.path.insert(0, "tools")
import local_avb_pack as P
base = "boot-t16b-next-full-v9c-ignoredst.img"
open("adt.bin", "wb").write(P.read_from_image(base, "EFI/UniXNU/Payloads/kernel.macho.adt"))
open("trustcache.bin", "wb").write(P.read_from_image(base, "EFI/UniXNU/Payloads/kernel.macho.trustcache"))
PY
python3 tools/adt_add_identity.py adt.bin adt-v10a.bin <SERIAL> <MLB>
# <SERIAL>/<MLB> 由你自己的设备 ECID 派生（切勿使用他人设备的值）
# CDHash 来自 codesign -dvvv out/userland/libunixnu_baa_compat.dylib 的 CDHash=
python3 tools/trustcache_append_module.py trustcache.bin trustcache-v10a.bin <CDHASH_HEX40>
python3 tools/local_avb_pack.py --base boot-t16b-next-full-v9c-ignoredst.img \
  --kernel out/kernel.macho \
  --file EFI/UniXNU/Payloads/kernel.macho.adt=adt-v10a.bin \
  --file EFI/UniXNU/Payloads/kernel.macho.trustcache=trustcache-v10a.bin \
  --out boot-nt01-v10a.img --verify-avb
```
**期望输出**：`WROTE adt-v10a.bin ...`、`WROTE trustcache-v10a.bin ... modules N+1`、`LOCAL_PACK_OK ...`。
**失败排查**：`adt_add_identity.py` 报 `KeyError ('device-tree',)` 说明输入不是 NT01 payload ADT；
trustcache 追加要求源文件是 Apple module-list 容器（v9c 的 `kernel.macho.trustcache` 即符合）。

### Step 12. 启动自建镜像并核对显示直出诊断

```bash
python3 tools/single_ram_boot.py --image boot-nt01-repro.img
```
约 40 秒进桌面后，在平板的“终端”或通过 Wi-Fi SSH（用户名 `<USER>`，密码是你安装 Data 时设置的，
见 `docs/FLASHING.md`；`ssh <USER>@<DEVICE_IP>`）执行：
```bash
sysctl kern.nt01_dpu_diag kern.nt01_perf_diag kern.nt01_touch_diag kern.nt01_bt_diag
```
**期望输出**（与 v9c 真机一致）：
```
kern.nt01_dpu_diag: DPU state=0x80000003 ... DIRECT direct_flips=<递增> maps=3 map_fail=0 ... copy_path_swaps=0 blank=0
kern.nt01_perf_diag: ... MA=44 FL=0us CP=0us KB=0 FMT=0 XFER=0 COPYN=0 ... SW=.../0/0 D=1800x2880 ... G=39,116,1722,2754 ... R=0
```
`direct_flips` 每次刷新递增、`COPYN=0`、`XFER=0` 表示 DPU 零拷贝直出在跑（不是 CPU 拷贝）。
**失败排查**：
- `COPYN` 持续增长 / `direct_flips` 冻结 → 内核不含 `fb-ignore-dst=1`（检查 `board.toml` 与 `unixnu.toml` args）；
- `DPU state` 不显示 `DIRECT` → 检查 args 是否包含 `dpu=2 dpu-scanout=2` 与 `offline-legacy-*`；
- 命令不存在 → 启动的是旧内核/旧镜像，核对镜像 sha 与内核 `strings` 中的 `nt01_dpu_diag`。

### Step 13. 横屏 + HiDPI（解决“字太小”）

v9c 默认面板保持 1800×2880 原生时序 + WindowServer 软件旋转 90°。若桌面仍是竖屏或字体过小：
```bash
# 把 Actions artifact 的 out/userland/nt01-rot 传到平板（或直接下载 Release v9c 附件 nt01-rot）
scp out/userland/nt01-rot <USER>@<DEVICE_IP>:/tmp/nt01-rot
ssh <USER>@<DEVICE_IP> 'chmod +x /tmp/nt01-rot && /tmp/nt01-rot status && /tmp/nt01-rot rotate 90'
ssh <USER>@<DEVICE_IP> '/tmp/nt01-rot setmode 1440 900 2880 1800 permanent && /tmp/nt01-rot status'
```
**期望输出**：
```
[status] id=0x1 builtin=1 rot=90 bounds=1440x900 mode=1440x900 pt (2880x1800 px @ 120.0 Hz)
[mp] canChange=1 orientation=90 hasRotationSensor=0
[ns] mainScreen=1440x900 backing=2.00
```
设置是持久的（写入 `/Library/Preferences/com.apple.windowserver.displays`）。
**失败排查**：
- `mode ... not found`：先 `rotate 90` 再 `setmode`，或 `nt01-rot modes` 找到 2880×1800 px 的 HiDPI 模式；
- 旋转后字体变小但已是横屏 → 你选到了 1x 逻辑模式，重新执行 `setmode 1440 900 2880 1800 permanent`；
- MonitorPanel 不可用（`no MPDisplay`）→ 用 `nt01-rot rotate 90 sls`，仍失败说明系统不是 26C5035r。

### Step 14. 三套启动参数 profile（desktop / bluetooth / audio）

`board.toml [payload] kernel_args` 是 v9c 基线（64 个 token：`fb-rotate=0`、`fb-ignore-dst=1`、
`fb-full-only=0`、`dpu=2 dpu-scanout=2`、`bluetooth=1 audio=2`，**没有** `window-auto=0`）。
另外拆出三套 overlay（`configs/profiles/`）：
- `desktop.toml`：去掉 `bluetooth=1`、`audio=2`；
- `bluetooth.toml`：保留蓝牙、去掉 `audio=2`；
- `audio.toml`：保留 `audio=2`、去掉 `bluetooth=1`。

用法：先从任意镜像取出运行时菜单 `unixnu.toml`，套用 profile 后再打包：
```bash
python3 - <<'PY'
import sys; sys.path.insert(0, "tools")
import local_avb_pack as P
open("unixnu.toml", "wb").write(P.read_from_image("boot-t16b-next-full-v9c-ignoredst.img", "EFI/UniXNU/unixnu.toml"))
PY
python3 tools/apply-profile.py --toml unixnu.toml --profile configs/profiles/desktop.toml --out unixnu-desktop.toml
python3 tools/local_avb_pack.py --base boot-t16b-next-full-v9c-ignoredst.img --kernel out/kernel.macho \
  --toml unixnu-desktop.toml --out boot-nt01-desktop.img --verify-avb
```
**期望输出**：`profile=desktop entry=(default) args=...`（不再含 `bluetooth=1`/`audio=2`），随后 `LOCAL_PACK_OK ...`。
**失败排查**：`no xnu entry with args found` → 该 toml 的默认 entry 不是带 `args` 的 `xnu` 类型，传 `--entry <id>`。

### Step 15. 构建并部署用户态工具（nt01-rot / BAA dylib / AudioHAL）

- 无 Mac：直接使用 Step 5 `mode=kernel` 上传的 artifact `out/userland/`（`nt01-rot`、
  `libunixnu_baa_compat.dylib`、`NT01AudioHAL.driver`、`AudioHALProbe`）。
- 有 Mac（等价命令）：
```bash
bash tools/build-userland.sh out/userland
```
**期望输出**：`USERLAND_OK out/userland`，并打印各二进制 `CDHash=`。
**失败排查**：`xcrun: error` → 装 Xcode 命令行工具；BaaCompat 链接报 `DeviceIdentity` → 需要 `-weak_framework DeviceIdentity`（脚本已带）。

### Step 16. 部署 AudioHAL 并验证扬声器通路

在平板上（经 SSH，`sudo` 密码为安装密码）：
```bash
sudo mkdir -p /Library/Audio/Plug-Ins/HAL
sudo cp -R NT01AudioHAL.driver /Library/Audio/Plug-Ins/HAL/
sudo cp AudioHALProbe /tmp/AudioHALProbe
sudo launchctl kickstart -k system/com.apple.audio.coreaudiod || sudo killall coreaudiod
/tmp/AudioHALProbe
sysctl kern.nt01_audio_diag
```
**期望输出**：`AudioHALProbe` **12/12** 通过；`kern.nt01_audio_diag` 显示 4 颗 AW88261
`id0-3=2113`、`adSt=13 spf=1 go=1`、`snt=541 dn=541` 零错误。系统设置/控制中心可见
“NT01 SmartPA Speakers”。出声目前仍受 TDM BCLK 待解项限制（与上游一致）。
**失败排查**：HAL 未被 CoreAudio 加载 → 检查 ad-hoc 签名与 CDHash 已写入 trustcache（Step 11）；
`AudioHALProbe` 缺权限 → 用 `sudo` 运行或确认 bundle 在 `/Library/Audio/Plug-Ins/HAL/` 且重启了 coreaudiod。

### Step 17. 蓝牙与 Apple 账户（iCloud）兼容层

在平板上：
```bash
sudo mkdir -p /usr/local/lib
sudo cp libunixnu_baa_compat.dylib /usr/local/lib/
# 把它的 CDHash 追加进镜像 trustcache（步骤 11），并确保 ADT 有 serial-number / mlb-serial-number
sysctl kern.nt01_bt_diag
log show --last 3m --predicate 'subsystem == "org.unixnu.baa-compat"' | tail
```
**期望输出**：`kern.nt01_bt_diag` 显示固件下载 `state=2 segments=991 acks=39`、`/dev/cu.BLTH` 存在、
`bluetoothd` 初始化完成（系统设置 Bluetooth 可开关/配对）；BAA 日志显示
`accountsd/FeatureAccessAgent/akd/appleaccountd/amsaccountsd installed BAA fallback hooks`。
**失败排查**：进程日志没有 hooks → 0008 补丁未编入内核或 dylib 路径不是
`/usr/local/lib/libunixnu_baa_compat.dylib`；`akd` 仍报 SEP 错误 → 缺少 trustcache 里的 CDHash 或
ADT 身份属性。Apple 账户端到端登录需在“系统设置 → Apple 账户”实测，本仓库只保证 BAA 兼容层与身份注入生效。

### Step 18. Windows 原生打包 / 签名 / 日志命令（Mac 等价替代）

Windows PowerShell（全部原生命令，无需 WSL/Mac）：
```powershell
# 打包（工具自带 windows-x86_64\TianoCompress.exe 与纯 Python AVB 签名）
python tools\local_avb_pack.py --base boot-t16b-next-full-v9c-ignoredst.img --kernel out\kernel.macho --out boot-nt01-repro.img --verify-avb

# 单次 RAM 启动
python tools\single_ram_boot.py --image boot-nt01-repro.img --tools-dir C:\platform-tools

# 抓日志（平板已启动 macOS 且 Wi-Fi 可达，OpenSSH 为 Windows 内置）
ssh <USER>@<DEVICE_IP> "sysctl kern.nt01_dpu_diag kern.nt01_perf_diag kern.nt01_touch_diag"
```
Mac 等价命令：把 `python` 换成 `python3`、`\` 换成 `/`，其余相同；
如果要用 Mac 自带的 `openssl` 做 AVB 签名，脚本会自动探测（无 `cryptography` 模块时）。
**期望输出**：与 Step 10/12 相同（`LOCAL_PACK_OK`、`DIRECT direct_flips=...`）。
**失败排查**：PowerShell 报执行策略阻止脚本 → `Set-ExecutionPolicy -Scope Process Bypass`；
`ssh: command not found` → 启用 Windows 可选功能 OpenSSH Client。

### Step 19. `firmware` / `full` 模式与 Secrets（仅这两个模式需要）

`check`、`kernel`、`package` 为**零 Secret**。只有需要重建 UEFI 固件（`firmware`/`full`）时才需要
**你自己的原厂镜像**（不可再分发，所以不入库）：

| Secret 名称 | 用途 | 从你的 NT01 导出（HyperOS，需 root/adb） |
| --- | --- | --- |
| `NT01_UEFI_IMG_URL` | `firmware`/`full` 提取原厂 DXE 驱动（`extract-uefi-drivers.py --layout uefi-nt01`） | `adb shell su -c "dd if=/dev/block/by-name/uefi of=/sdcard/uefi.img bs=1M"` 然后 `adb pull /sdcard/uefi.img`，上传到你自己的私有存储并生成带过期时间的下载 URL |
| `NT01_VENDOR_BOOT_IMG_URL` | `firmware`/`full` 提取设备树 DTB（`extract-firmware-dtb.py`） | `adb shell su -c "dd if=/dev/block/by-name/vendor_boot of=/sdcard/vendor_boot.img bs=1M"` 然后 `adb pull /sdcard/vendor_boot.img`，同样生成 URL |
| `UNIXNU_UNIQUE_CHIP_ID` | `full` 生成 ADT/设备身份（8 位十六进制） | `adb shell su -c "od -An -tx1 /proc/device-tree/soc/qcom,unique-chip-id \| tr -d ' \n'"`，取前 8 个 hex 字符 |

配置：仓库 Settings → Secrets and variables → Actions → New repository secret，名称严格如上。
然后 **Run workflow → `mode=firmware` 或 `mode=full`**。
**期望输出**：`check-nt01-firmware.py` 通过、`unixnu build firmware` 产出 `out/release/SILICIUM_UEFI.fd`；
`package`/`full` 还应产出 `out/boot-nt01.img` 与 `.sha256`。
**失败排查**：提示 `secret ... is required` → 未配置对应 Secret；`extract-uefi-drivers.py --require` 失败 →
`uefi.img` 型号不对（必须是 NT01/PQ83P02 的完整原厂固件）；DTB 提取失败 → `vendor_boot.img` 不完整。

### Step 20. 最终验收与故障速查

对照表（任何一项不符即未通过复现）：

| 检查项 | 命令/位置 | 期望 |
| --- | --- | --- |
| 离线门禁 | `python3 scripts/check-repro.py` | `CHECK_REPRO_OK` |
| 云编译 | Actions `mode=kernel` | `CI_KERNEL_OK` 且产出 artifact |
| 镜像 | `sha256sum boot-t16b-next-full-v9c-ignoredst.img` | `641d62d3...`（100663296 B） |
| 自建镜像 | `tools/local_avb_pack.py --verify-avb` | `LOCAL_PACK_OK` 且 `--verify-avb` 通过 |
| 启动 | `tools/single_ram_boot.py --image ...` | `fastboot boot accepted`，约 40 s 到桌面 |
| DPU 直出 | `sysctl kern.nt01_dpu_diag` | `DIRECT direct_flips` 递增，`copy_path_swaps=0` |
| 零拷贝 | `sysctl kern.nt01_perf_diag` | `COPYN=0 XFER=0`，`SW=.../0/0 D=1800x2880` |
| 横屏 | `/tmp/nt01-rot status` | `rot=90 bounds=1440x900 ... backing=2.00` |
| 触摸 | `sysctl kern.nt01_touch_diag` | 触摸时 `frames/contacts/hid` 增长 |
| 音频 | `/tmp/AudioHALProbe` | 12/12，`kern.nt01_audio_diag` `snt=541 dn=541` |
| 蓝牙 | `sysctl kern.nt01_bt_diag` | `state=2 segments=991 acks=39 opens=1` |

常见故障：
1. **设备不进 fastboot**：换线/换 USB 口，Windows 用 libusb/WinUSB 驱动；Linux 检查 udev 权限。
2. **`fastboot boot` 被拒**：ABL 未解锁或 bootloader 已回锁（`fastboot getvar unlocked` 应为 `yes`）。
3. **启动卡在 UEFI/黑屏**：镜像不是 96 MiB AVB 签名版，或 `vbmeta` 被改动；用 Step 8 镜像对照。
4. **进桌面但很卡 / 字小**：`COPYN` 增长说明你用的是旧 CPU 旋转参数（`fb-rotate=1`）；按 Step 13 切 HiDPI。
5. **`SW=` 显示 `rej` 很大**：WindowServer 提交的帧被拒，检查 `fb-full-only=0` 且 `fb-ignore-dst=1`。
6. **SSH 连不上**：平板需先连上 Wi-Fi（`wifi=3`）；在平板终端用 `ifconfig en0` 查 IP；首次登录密码为安装时设置的密码。

---

## 关键文件索引（全部在本仓库内）

| 内容 | 路径 |
| --- | --- |
| 显示驱动快照（GopFramebuffer `9c23b508`）与 7 个上游补丁 | `drivers/GopFramebuffer/`、`patches/gopframebuffer/` |
| KeyStore 驱动快照（`25b0619f`）与 3 个上游补丁 | `drivers/AppleKeyStoreState/`、`patches/applekeystorestate/` |
| 驱动 staging（`fb-ignore-dst`/`fb-full-only`、旋转/休眠修补、touch 固件嵌入） | `scripts/build-nt01-drivers-27.py` |
| 显示交换遥测（`SW=acc/rej/... D= S= G= R=`，768 字节缓冲） | `package/Nt01DisplayProbe.cpp` |
| 音频 HAL（CoreAudio 插件 + 探针 + Info.plist + build.sh） | `userland/audio-hal/` |
| trustcache 追加 / ADT 身份注入 | `tools/trustcache_append_module.py`、`tools/adt_add_identity.py` |
| 显示旋转与 HiDPI 工具 | `tools/nt01-rot.m`（编译命令：`clang -arch arm64 -O2 -fobjc-arc -framework Cocoa -framework CoreGraphics tools/nt01-rot.m -o out/nt01-rot`） |
| 增量 AVB 重封 / 跨平台打包 / TianoCompress | `tools/local_avb_repack.py`、`tools/local_avb_pack.py`、`tools/tiano/` |
| 单次 RAM 启动脚本 | `tools/single_ram_boot.py` |
| 三套启动 profile | `configs/profiles/{desktop,bluetooth,audio}.toml`、`tools/apply-profile.py` |
| 内核云编译 / 用户态编译 | `.github/workflows/build-macos.yml`、`scripts/build-nt01-kernel.py`、`scripts/build-nt01-bt.py`、`tools/build-userland.sh` |
| 必须的固件输入（已提交，零 Secret） | `firmware/nt01/` |
| 上游版本锁定 | `configs/companion-pins.toml` |
