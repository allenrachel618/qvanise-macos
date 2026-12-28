#!/usr/bin/env python3
"""Decode QVANISE 1 MiB boot-trace.bin (PADBTR01 / PADBTPAN / PADBTGPU / PADBTFB1 / PADBTFB2)."""

import argparse
import json
from pathlib import Path
import struct
import subprocess
import sys


def decode_rgb565_to_png(raw_pixels, width, height, out_png):
    # Convert little-endian RGB565 -> RGB888 PPM -> PNG via ImageMagick or Pillow
    rgb = bytearray(width * height * 3)
    for i in range(width * height):
        px = raw_pixels[2 * i] | (raw_pixels[2 * i + 1] << 8)
        r = ((px >> 11) & 0x1F) * 255 // 31
        g = ((px >> 5) & 0x3F) * 255 // 63
        b = (px & 0x1F) * 255 // 31
        rgb[3 * i] = r
        rgb[3 * i + 1] = g
        rgb[3 * i + 2] = b
    ppm = out_png.with_suffix(".ppm")
    with ppm.open("wb") as f:
        f.write(f"P6\n{width} {height}\n255\n".encode())
        f.write(rgb)
    # Try magick / convert / PIL to produce PNG for easy viewing
    for tool in ("magick", "convert"):
        try:
            subprocess.run([tool, str(ppm), str(out_png)], check=True, capture_output=True)
            return out_png
        except Exception:
            pass
    try:
        from PIL import Image
        Image.frombytes("RGB", (width, height), bytes(rgb)).save(out_png)
        return out_png
    except Exception:
        return ppm


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace_dir", type=Path)
    parser.add_argument("--manifest", type=Path, default=None)
    args = parser.parse_args()

    trace_bin = args.trace_dir / "boot-trace.bin"
    raw = trace_bin.read_bytes()
    if len(raw) != 1 << 20:
        raise SystemExit(f"Expected 1 MiB boot-trace.bin, got {len(raw)}")

    init_magic, init_token = struct.unpack_from("<8sQ", raw, 0)
    token = init_token
    if args.manifest and args.manifest.is_file():
        m = json.loads(args.manifest.read_text())
        token = int(m["boot_trace"]["token"], 16)
    print(f"Init magic={init_magic!r} token={token:016x}")

    records = []
    panics = []
    gpu_hangs = []
    other_sectors = []

    for sec in range(1, 256):
        off = sec * 4096
        magic = raw[off:off + 8]
        if magic == b"\x00" * 8:
            continue
        if magic == b"PADBTR01":
            _, tok, seq, size = struct.unpack_from("<8sQII", raw, off)
            if tok == token and size <= 4096 - 24:
                txt = raw[off + 24:off + 24 + size].decode("utf-8", errors="replace")
                records.append((seq, sec, txt))
        elif magic == b"PADBTPAN":
            _, tok, seq, size = struct.unpack_from("<8sQII", raw, off)
            if tok == token:
                txt = raw[off + 24:off + 24 + min(size, 4096 - 24)].decode("utf-8", errors="replace")
                panics.append((seq, sec, txt))
        elif magic == b"PADBTGPU":
            _, tok, seq, size, disp, ufs = struct.unpack_from("<8sQIIII", raw, off)
            if tok == token:
                txt = raw[off + 32:off + 32 + min(size, 4096 - 32)].decode("utf-8", errors="replace")
                gpu_hangs.append((seq, sec, txt))
        elif magic in (b"PADBTFB1", b"PADBTFB2"):
            hdr = struct.Struct("<8sQIHHHHIQII" if magic == b"PADBTFB2" else "<8sQIHHHHI")
            _, tok, gen, idx, cnt, w, h, frame, *meta = hdr.unpack_from(raw, off)
            if idx == 0:
                other_sectors.append((sec, magic.decode(), f"tok_match={tok==token} gen={gen} {w}x{h} frame={frame} cnt={cnt} meta={meta}"))
                if tok == token and w > 0 and h > 0 and cnt > 0 and sec + cnt <= 256:
                    needed = w * h * 2
                    block_bytes = 4096 - hdr.size
                    pixels = bytearray()
                    ok = True
                    for c in range(cnt):
                        coff = (sec + c) * 4096
                        cmagic, ctok, cgen, cidx, ccnt, cw, ch, cframe, *_ = hdr.unpack_from(raw, coff)
                        if (cmagic, ctok, cgen, cidx, ccnt, cw, ch, cframe) != (magic, tok, gen, c, cnt, w, h, frame):
                            ok = False
                            break
                        pixels.extend(raw[coff + hdr.size : coff + 4096])
                    if ok and len(pixels) >= needed:
                        name = f"scanout_sec{sec}_f{frame}.png"
                        saved = decode_rgb565_to_png(bytes(pixels[:needed]), w, h, args.trace_dir / name)
                        print(f"Decoded {magic.decode()} at sec {sec} ({w}x{h}, frame={frame}, cnt={cnt}, meta={meta}) -> {saved}")
        else:
            # Skip continuation sectors of framebuffer
            if sec < 207:
                other_sectors.append((sec, repr(magic), ""))

    records.sort(key=lambda x: x[0])
    print(f"PADBTR01 samples: {len(records)} (seq {records[0][0] if records else '-'}..{records[-1][0] if records else '-'})")
    print(f"PADBTPAN panics: {len(panics)}")
    print(f"PADBTGPU hangs: {len(gpu_hangs)}")
    for item in other_sectors:
        print("  Special sector:", item)

    # Write full combined console log
    log_path = args.trace_dir / "samples.txt"
    with log_path.open("w") as f:
        for seq, sec, txt in records:
            f.write(f"=== SAMPLE seq={seq} sec={sec} ===\n{txt}\n")
    if panics:
        p_path = args.trace_dir / "panic.txt"
        with p_path.open("w") as f:
            for seq, sec, txt in panics:
                f.write(f"=== PANIC seq={seq} sec={sec} ===\n{txt}\n")
        print(f"Wrote {p_path}")
    print(f"Wrote {log_path} ({log_path.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
