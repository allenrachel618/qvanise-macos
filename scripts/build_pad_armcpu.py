#!/usr/bin/env python3
"""Build the QVANISE ArmCpu overlay with the existing archive recipe."""
import os
from pathlib import Path
import shutil
import subprocess
import sys


tree = Path(__file__).resolve().parents[1]
device = Path(os.environ["UNIXNU_DEVICE"])
driver = tree / "drivers/ArmCpu"
overlay = tree / "build/qvanise-armcpu"
overlay.mkdir(parents=True, exist_ok=True)
for header in driver.glob("*.h"):
    shutil.copyfile(header, overlay / header.name)
shutil.copyfile(driver / "ArmCpu.cpp", overlay / "ArmCpu.cpp")
patch = device / "patches/armcpu/qvanise-spi-ipi-routes.patch"
subprocess.run(["patch", "--batch", "--fuzz=0", "-p1", "-i", str(patch)],
               cwd=overlay, check=True)

recipe_path = tree / "scripts/build-arm-driver.py"
recipe = recipe_path.read_text()
original_source = "source = ROOT / 'drivers' / directory / filename"
if recipe.count(original_source) != 1:
    raise SystemExit("Review the ArmCpu archive recipe source selection")
recipe = recipe.replace(original_source, f"source = Path({str(overlay / 'ArmCpu.cpp')!r})")
recipe = recipe.replace(
    "'-Wno-unnecessary-virtual-specifier',",
    "'-Wno-unnecessary-virtual-specifier', '-Wno-missing-designated-field-initializers',",
)
sys.argv = [str(recipe_path), "ArmCpu"]
exec(compile(recipe, str(recipe_path), "exec"), {"__file__": str(recipe_path), "__name__": "__main__"})
