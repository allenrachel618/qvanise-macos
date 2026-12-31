# NT01 蓝牙内核驱动（QcaBluetooth + 板级适配 + H4 VSC shim）

WCN7850（`/arm-io/bluetooth`，GENI UART）的 macOS 内核侧蓝牙驱动与苹果原栈兼容层。移植自同 SoC（SM8650）一加平板 Pro（caihong/OPD2404）已实机验证的 `PadBluetooth` 路线，板级差异（I2C/UART 实例、MAC 来源、固件内嵌、WCN rail 投票时机）按 NT01 适配。

## 目录

| 路径 | 说明 |
| --- | --- |
| `Nt01BtDriver.cpp` | NT01 板级蓝牙驱动（移植自 caihong `package/PadBluetooth.cpp` 并做 NT01 适配：`btmac=` 参数 / FNV 派生公钥地址、`getFirmware()` 剥 `qca/` 前缀、`/dev/cu.BLTH` 板级 tty、WCN rail 投票、发布 IOService `bluetooth` 并写 `/chosen` 的 `mac-address-bluetooth0`） |
| `inc/PadBluetoothHci.h` / `inc/PadBluetoothHciShim.inc` | 内核态 H4 兼容 shim：拦截 Broadcom/Apple 厂商命令（OGF 0x3f，0xfc00..0xffff）本地合成 Command Complete、patch `Read_Local_Supported_Commands (0x1002)` 位图（0x0c5a/0x0c5b）、sanitize LE 扫描参数（0x200b/0x200c/0x2006/0x200d/0x2041/0x2043 的 Own_Address_Type），使未修改的原生 macOS `bluetoothd` 可驱动 WCN7850 |
| `inc/PadQupSerialVote.h` / `../package/PadQupSerialVote.cpp` | QUP 串口电源投票（与 Wi-Fi 共用 QUP 引擎时防止串口被休眠） |
| `inc/Nt01BtStockTable.inc` | 内嵌固件表（文件名 / 指针 / 长度 / sha256）；实际 blob 数组由构建脚本生成 |
| `qbt/` | 上游 [UniXNU/QcaBluetooth](https://github.com/UniXNU/QcaBluetooth) 源码快照（pin `f61266ce4e54bafd0986f967201b0fcc77406f6f`；`src/qbt_core.c` / `qbt_transport.c` / `qbt_tty.c` / `qbt_geni.c`、Linux `btqca` 由 `tools/source-lock.json` 锁定哈希） |
| `h4-pac-guard.patch` | arm64e 下 `printf` 地址做 slide 计算被编译器生成 `paciza` 导致 slide 错误的修复（改用 `vm_kernel_slide`，参考 C29/C37 探针定位记录） |

## 构建流程（Mac mini）

1. `scripts/build_nt01_bt_objects.py`（自包含）：下载 QcaBluetooth pin、caihong `PadBluetooth` 源、Linux `btqca`（sha256 锁定）、蓝牙固件 `hmtbtfw20.tlv` / `hmtnv20.bin`（公开镜像，sha256 锁定），生成固件 blob 头 `Nt01BtFwBlob.h`，用 XNU 编译记录编译出 `libNt01Bt.a`。
   > 注意：该脚本会**删除并重建** `~/nt01-ref-work/bt-port` 工作目录。
2. `scripts/build_nt01_kernel_bt.py`：常规 NT01 内核构建（`scripts/build-nt01-drivers-27.py`）+ `XNU_EXTRA_LD_ARCHIVES` 强链 `libNt01Bt.a`。
3. 启动参数：`bluetooth=1`（完整栈）；`btstage=1..8` 为历史二分调试参数（当前默认不再使用）。

## 状态（2026-12-31 真机）

- 固件下载全段成功：`BTFW.HAMILTON.2.0.0-00613-PATCHZ-1.35836.5.36233.6`，`segments=991 acks=39 state=2`；SOC 版本读取、3 Mbps 切换正常。
- `/dev/cu.BLTH`（板级 tty，0600 root:wheel）正常创建；驱动 IOService `bluetooth` 发布，带 `transport-encoding`（1=H4 / 3=H4BC，均走 POSIX UART 分支）、`transport-speed`、`local-mac-address`。
- 待真机复验：`bluetoothd` 上电（`vmm-hide` 修复后不再走 VM 跳过分支）与 shim 的 VSC 拦截计数（`kern.nt01_bt_diag` 的 `opens/cmd/replies`）。
