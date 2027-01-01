# NT01 firmware blobs required by the reproducible kernel build

These files are read-only vendor firmware extracted from a nubia Pad Pro
(`NT01` / `PQ83P02`) by the device owner. They are committed here so that a
clean GitHub Actions `mode=kernel` run (and any Windows/Linux user following
`docs/REPRODUCE.md`) can build a behaviourally equivalent kernel **without any
secret or private archive**.

| File | Size | SHA-256 | Used by |
| --- | --- | --- | --- |
| `novatek_ts_fw.bin` | 245760 | `9d50047d32f26cf5840f398cff59402f46c8553ef310df4381fa3f002914966a` | `package/Nt01Novatek.c` / embedded by `scripts/build-nt01-drivers-27.py` (`NT01_TOUCH_FW_PATH`) |
| `gpu/gmu_gen70900.bin` | 78588 | `9685f62c42543befcaee68d25355e16bf55cdb0d573bddcc9f6633f59eec3f72` | `scripts/build-nt01-adreno750.py` (`NT01_GPU_FW_DIR`) |
| `gpu/gen70900_sqe.fw` | 85364 | `f756bafe5f69a87161c7c53385386374a791861a574c244e845baba677993842` | same |
| `gpu/gen70900_zap.mbn` | 12088 | `7f97ba5a3dcec447a301f79596c115c14f11e53b0d946e83d6cca4c2d9a3d633` | same |

The driver build scripts verify size and SHA-256 against these pins and abort
on mismatch. `scripts/build-nt01-kernel.py` points the environment variables
`NT01_TOUCH_FW_PATH` and `NT01_GPU_FW_DIR` at this directory automatically.

If you prefer to extract them from your own device instead, the blobs live in
the stock vendor images (`vendor_boot`/`vendor` for the Novatek touch firmware
and the Adreno 750v2 GPU firmware directory); replace the files here and keep
the hashes unchanged (they are identical on every NT01 unit).

The WCN7850 Bluetooth firmware (`hmtbtfw20.tlv`, `hmtnv20.bin`, ~240 KiB) is
not stored here: `scripts/build-nt01-bt.py` downloads it from the pinned
public URL and verifies the pinned SHA-256 values.
