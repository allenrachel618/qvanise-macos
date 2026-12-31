# NT01 staged UEFI platform package (uefi-nt01)

These files overlay onto a checkout of `UniXNU/uefi-sheng` (pinned commit
`f8cd5789f33614fabee0901fbb512b050efbaa58` in `configs/companion-pins.toml`),
which ships Mu-Silicium's `Silicon/Qualcomm/LanaiPkg` for Qualcomm SM8650.

Vendor DXE binaries (`Binaries/nt01/`) and the firmware DTB
(`Resources/DTBs/nt01.dtb`) are **not** stored in Git. Extract them from your
own NT01 stock dump (9008 package or rooted read-only partition backup):

```sh
python3 scripts/extract-uefi-drivers.py --image uefi.img --layout ../uefi-nt01
python3 scripts/extract-firmware-dtb.py --vendor-boot vendor_boot.img --output ../uefi-nt01/Resources/DTBs/nt01.dtb
python3 scripts/check-memory-map.py --dtb ../uefi-nt01/Resources/DTBs/nt01.dtb -v
python3 scripts/check-nt01-firmware.py --uefi ../uefi-nt01 --require-vendors
```

See `docs/UEFI-FIRMWARE.md` for full derivation notes and open hardware items.
