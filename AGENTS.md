# AGENTS.md — UniXNU-nt01

- Device: nubia Pad Pro (`NT01` / `PQ83P02` / `qvanise`, Qualcomm SM8650 `LanaiPkg`).
- Target OS: `macos-27.3-26C5035r` (`arm64e`, hybrid 16 KiB CPU + 4 KiB GPU default).
- Never fabricate hardware values (`userdata` LBAs, `splash_region`, reserved-memory descriptors, panel orientation, `SOC_TYPE`, or vendor DXE hashes). Collect them read-only with `scripts/collect-device-inputs.sh` and import them with `scripts/apply-device-inputs.py`.
- Never edit `scripts/package.sh`; it must stay an exact copy of `UniXNU/templates/package.sh`.
- Never commit `*.img`, `*.fd`, `*.dtb`, `*.dbr`, `*.ipsw`, `*.efi`, `*.depex`, or `local.toml`.
- Keep `porting.toml` in sync with code changes and validate with `UniXNU/scripts/porting-record.py check --device .`.
- Run `python3 scripts/check-repository.py` and `python3 -m unittest scripts/test_check_memory_map.py -v` before pushing.
- **Hard rule (privacy):** before every commit or push run `bash scripts/check-privacy.sh`; it must exit 0 with 0 findings (the only allowed contact e-mail is `1017014456@qq.com`). Do not commit or push while any hit remains. Put the checker result line (`PRIVACY_OK findings=0 ...`) in the commit message and PR description (see `.github/commit-template.txt` and `.github/pull_request_template.md`).
- Never commit real credentials, tokens, device serials/ECIDs/MACs, intranet addresses, local absolute paths, cloud-drive accounts/links, or timestamped photo filenames; read `SECURITY.md` for the exact policy.
