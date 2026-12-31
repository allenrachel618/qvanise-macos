#!/usr/bin/env python3
"""NT01 wrapper around UniXNU's build-boot-runtime.py.

Delegates the full macOS 27.3 runtime build to upstream build-boot-runtime.py and
injects a pure-shell LaunchDaemon (zero Mach-O binaries, trust cache unaffected)
that clears autoLoginUserScreenLocked, disables idle display sleep, and disables
screensaver password prompting on boot so restarts land on the unlocked desktop.
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import plistlib
import subprocess
import sys
import tempfile

SESSION_DAEMON_NAME = 'org.unixnu.nt01-session-defaults.plist'
DIAG_DAEMON_NAME = 'org.unixnu.nt01-diag-log.plist'
SESSION_SCRIPT = (
    "/usr/bin/pmset -a displaysleep 0 sleep 0 >/dev/null 2>&1 || :; "
    "/bin/launchctl enable system/com.openssh.sshd >/dev/null 2>&1 || :; "
    "/bin/launchctl bootstrap system /System/Library/LaunchDaemons/ssh.plist >/dev/null 2>&1 || :; "
    "/usr/bin/defaults write /Library/Preferences/com.apple.screensaver askForPassword -int 0 2>/dev/null || :; "
    "/usr/bin/defaults write /Library/Preferences/com.apple.loginwindow TALLogoutSavesState -bool false 2>/dev/null || :; "
    "/usr/bin/defaults write /Library/Preferences/com.apple.loginwindow LoginwindowLaunchesRelaunchApps -bool false 2>/dev/null || :; "
    "user=$(/usr/bin/defaults read /Library/Preferences/com.apple.loginwindow autoLoginUser 2>/dev/null || :); "
    "if [ -n \"$user\" ]; then "
    "/usr/bin/sudo -H -u \"$user\" /usr/bin/defaults -currentHost write com.apple.screensaver idleTime -int 0 2>/dev/null || :; "
    "fi; "
    "changed=0; "
    "locked=$(/usr/bin/defaults read /Library/Preferences/com.apple.loginwindow autoLoginUserScreenLocked 2>/dev/null || :); "
    "if [ \"$locked\" != 0 ]; then "
    "/usr/bin/defaults write /Library/Preferences/com.apple.loginwindow autoLoginUserScreenLocked -bool false 2>/dev/null || :; "
    "changed=1; "
    "fi; "
    "if [ \"$changed\" = 1 ] && [ -n \"$user\" ] && [ -f /private/etc/kcpassword ]; then "
    "/usr/bin/killall -TERM loginwindow 2>/dev/null || :; "
    "fi; "
    "exit 0"
)

DIAG_SCRIPT = (
    "out=/Users/Shared/nt01-perf.txt; tmp=$out.tmp; "
    "{ "
    "/bin/date; "
    "/usr/sbin/sysctl -n kern.nt01_perf_diag 2>/dev/null || :; "
    "/usr/sbin/sysctl -n kern.nt01_adsp_diag 2>/dev/null || :; "
    "/usr/sbin/sysctl -n kern.nt01_battery_diag 2>/dev/null || :; "
    "/usr/sbin/sysctl -n kern.nt01_wifi_diag 2>/dev/null || :; "
    "/usr/sbin/sysctl -n kern.nt01_touch_diag 2>/dev/null || :; "
    "/usr/sbin/ioreg -r -c Nt01UsbOtgStatus -d 1 2>/dev/null || :; "
    "/bin/ps -A -o pcpu,pmem,pid,comm 2>/dev/null | /usr/bin/sort -nr | /usr/bin/head -n 12 || :; "
    "} > \"$tmp\" 2>&1 && /bin/mv -f \"$tmp\" \"$out\"; "
    "exit 0"
)


def session_defaults_job() -> dict:
    return {
        'Label': 'org.unixnu.nt01-session-defaults',
        'RunAtLoad': True,
        'ProgramArguments': ['/bin/sh', '-c', SESSION_SCRIPT],
    }


def diag_log_job() -> dict:
    return {
        'Label': 'org.unixnu.nt01-diag-log',
        'RunAtLoad': True,
        'StartInterval': 15,
        'ProgramArguments': ['/bin/sh', '-c', DIAG_SCRIPT],
    }


def inject_session_daemon(tree: Path, addon_path: Path) -> None:
    with tempfile.TemporaryDirectory(prefix='nt01-runtime-') as tmp:
        work = Path(tmp)
        daemons = work / 'daemons'
        daemons.mkdir(parents=True)
        (daemons / SESSION_DAEMON_NAME).write_bytes(
            plistlib.dumps(session_defaults_job(), fmt=plistlib.FMT_XML)
        )
        (daemons / DIAG_DAEMON_NAME).write_bytes(
            plistlib.dumps(diag_log_job(), fmt=plistlib.FMT_XML)
        )
        candidate = work / 'nt01-session-addon.bin'
        subprocess.run(
            [
                sys.executable,
                str(tree / 'scripts/addon-add-dir.py'),
                str(addon_path),
                str(candidate),
                'Library/LaunchDaemons',
                str(daemons),
            ],
            check=True,
        )
        os.replace(candidate, addon_path)
    print(f'nt01-boot-runtime: merged {SESSION_DAEMON_NAME} and {DIAG_DAEMON_NAME} into {addon_path}', flush=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--request', required=True, type=Path)
    args = parser.parse_args()

    request_path = args.request.resolve()
    request = json.loads(request_path.read_text(encoding='utf-8'))
    tree = Path(request['tree']).resolve()
    out_dir = Path(request['output']).resolve()

    subprocess.run(
        [sys.executable, str(tree / 'scripts/build-boot-runtime.py'), '--request', str(request_path)],
        check=True,
    )

    generated_path = out_dir / 'generated.json'
    generated = json.loads(generated_path.read_text(encoding='utf-8'))
    if request.get('target') == 'macos27' and generated.get('gpu_addon'):
        addon_path = Path(generated['gpu_addon']).resolve()
        inject_session_daemon(tree, addon_path)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
