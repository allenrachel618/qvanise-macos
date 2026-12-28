#!/usr/bin/env python3
"""Build QVANISE ArmCpu overlay (with SPI-IPI + Layer 1 per-CPU timer watchdog) for iPadOS 27."""
import os
from pathlib import Path
import shutil
import subprocess
import sys

tree = Path(__file__).resolve().parents[1]
device = Path(os.environ["UNIXNU_DEVICE"]).resolve()
pad = device.parent
driver = tree / "drivers/ArmCpu"
overlay = tree / "build/qvanise-armcpu"
overlay.mkdir(parents=True, exist_ok=True)
for name in ("ArmCpu.cpp", "ArmCpuSleep.h"):
    shutil.copyfile(driver / name, overlay / name)
patch = pad / "patches/armcpu/qvanise-spi-ipi-routes.patch"
subprocess.run(["patch", "--batch", "--fuzz=0", "-p1", "-i", str(patch)], cwd=overlay, check=True)

recipe_path = tree / "scripts/build-arm-driver.py"
recipe = recipe_path.read_text()
original_source = "source = ROOT / 'drivers' / directory / filename"
assert recipe.count(original_source) == 1
recipe = recipe.replace(original_source, f"source = Path({str(overlay / 'ArmCpu.cpp')!r})")
sys.argv = [str(recipe_path), "ArmCpu"]
exec(compile(recipe, str(recipe_path), "exec"), {"__file__": str(recipe_path), "__name__": "__main__"})
