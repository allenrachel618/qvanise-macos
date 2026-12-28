#!/usr/bin/env python3
"""Build QVANISE A750 DMA/GMU/SMMU/Adreno740 objects + iPadOS 27 (24A446) IOAccelerator."""
import os
from pathlib import Path
import sys
import types

tree = Path(__file__).resolve().parents[1]
device = Path(os.environ["UNIXNU_DEVICE"]).resolve()
pad = device.parent

# Run caihong's proven build_pad_a750_dma.py with DEVICE pointed at /root/unixnuPad
# and the accelerator step redirected to ipados27's build_ipados27_a750_accelerator.py.
src_path = pad / "scripts/build_pad_a750_dma.py"
source = src_path.read_text()
old_dev = 'device = Path(os.environ["UNIXNU_DEVICE"])'
assert source.count(old_dev) == 1
source = source.replace(old_dev, f'device = Path({str(pad)!r})', 1)

old_acc = 'device / "scripts/build_pad_a750_accelerator.py"'
assert source.count(old_acc) == 1
source = source.replace(old_acc, f'Path({str(device / "scripts/build_ipados27_a750_accelerator.py")!r})', 1)

mod = types.ModuleType("ipados27_a750_dma")
mod.__file__ = str(tree / "scripts/build_ipados27_a750_dma.py")
exec(compile(source, str(src_path), "exec"), mod.__dict__)
