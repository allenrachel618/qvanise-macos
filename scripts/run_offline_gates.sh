#!/usr/bin/env bash
# Run exactly the CI offline gates locally, plus a CI-tree naming simulation.
# Prevents paying for a macOS runner build on an offline-detectable failure.
set -euo pipefail
# Mirror the CI checkout exactly: .gitignore drops all *.md except README.md,
# plus private/sources/build caches. Local handover docs must not skew gates.
python3 - <<'PY'
import shutil
from pathlib import Path
src = Path('/home/rog/projects/macos-qvanise/qvanise-macos')
tmp = Path('/tmp/qvanise-ci-gates')
if tmp.exists(): shutil.rmtree(tmp)
shutil.copytree(src, tmp, symlinks=True, ignore=shutil.ignore_patterns('.git','__pycache__'))
for md in list(tmp.rglob('*.md')):
    if md.name != 'README.md':
        md.unlink()
PY
cd /tmp/qvanise-ci-gates
python3 scripts/verify_qvanise_stage1.py >/dev/null
python3 scripts/verify_input_gaps.py >/dev/null
python3 scripts/qvanise_adt_dram.py >/dev/null
python3 scripts/prepare_qvanise_ufs_gpt.py --output logs/qvanise_ufs_gpt_plan.json >/dev/null
python3 scripts/build_pad_kernel_support.py --check >/dev/null
python3 scripts/build_qvanise_kernel.py --dry-run >/dev/null
python3 scripts/verify_ci_preflight.py
# The runner checks out the private UniXNU mirror; ensure its build scripts match
# the local working tree modifications (only checkable where the local token exists).
if [ -f /mnt/c/Users/10170/Desktop/ipados27/macos-qvanise/private/gh-token.txt ]; then
  python3 scripts/push_unixnu_script_sync.py --check
fi
# Simulate CI's restored donor files to catch naming-gate regressions on them.
python3 - <<'PY'
import shutil, subprocess, tarfile
from pathlib import Path
tmp = Path('/tmp/qvanise-ci-device-sim')
if tmp.exists(): shutil.rmtree(tmp)
shutil.copytree('/tmp/qvanise-ci-gates', tmp, symlinks=True)
d = tmp/'sources/UniXNU-qvanise/package'; d.mkdir(parents=True, exist_ok=True)
(d/'QcomRpmh.c').write_text('// stub\n'); (d/'QcomRpmh.h').write_text('// stub\n')
(d/'GpuPowerBoard.h').write_text('// stub\n')
(tmp/'sources/UniXNU-qvanise/scripts').mkdir(parents=True, exist_ok=True)
with tarfile.open('/home/rog/projects/macos-qvanise/private/private-inputs.tar.gz') as t:
    t.extractall(tmp)
r = subprocess.run(['python3', str(tmp/'scripts/verify_qvanise_stage1.py')], capture_output=True, text=True)
if r.returncode:
    print(r.stdout)
    raise SystemExit('CI-tree naming gate FAILED')
PY
echo OFFLINE_GATES_ALL_PASS
