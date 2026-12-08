#!/usr/bin/env python3
"""End-to-end check that `nintool convert` accepts nodtool's command line.

OpenROM shells out to `nodtool convert <in> <out>` and relies on the output
extension to pick the container. This builds a synthetic GameCube disc with
`nintool gen`, then round-trips it through every container nintool can write
using only positional arguments, and finally compares against `nodtool` when a
copy sits next to the binaries.

Usage: compat_test.py <path-to-nintool> [<path-to-nodtool>]
"""

import struct
import subprocess
import sys
import tempfile
from pathlib import Path

GCN_MAGIC = b"\xc2\x33\x9f\x3d"


def run(cmd):
    proc = subprocess.run([str(c) for c in cmd], capture_output=True, text=True)
    if proc.returncode != 0:
        sys.exit(
            f"FAILED: {' '.join(str(c) for c in cmd)} (exit {proc.returncode})\n"
            f"stdout:\n{proc.stdout}\nstderr:\n{proc.stderr}"
        )
    return proc


def build_fixture(root: Path) -> Path:
    sys_dir = root / "disc" / "sys"
    files_dir = root / "disc" / "files" / "sub"
    sys_dir.mkdir(parents=True)
    files_dir.mkdir(parents=True)

    boot = bytearray(0x440)
    boot[0:6] = b"GTEST1"
    boot[0x1C:0x20] = GCN_MAGIC
    boot[0x20:0x31] = b"nintool test disc"
    (sys_dir / "boot.bin").write_bytes(bytes(boot))
    (sys_dir / "bi2.bin").write_bytes(bytes(0x2000))
    (sys_dir / "apploader.bin").write_bytes(bytes(0x120))

    # A DOL header whose section table is all zeroes makes nod compute a zero
    # sized DOL, so give it one text section.
    dol = bytearray(0x300)
    struct.pack_into(">I", dol, 0x00, 0x100)  # text_offs[0]
    struct.pack_into(">I", dol, 0x90, 0x200)  # text_sizes[0]
    (sys_dir / "main.dol").write_bytes(bytes(dol))

    (root / "disc" / "files" / "readme.txt").write_bytes(b"hello gamecube\n" * 10)
    (files_dir / "data.bin").write_bytes(bytes(range(256)) * 4)
    return root / "disc"


def main() -> int:
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    nintool = Path(sys.argv[1]).resolve()
    nodtool = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else None

    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        disc = build_fixture(work)
        source_iso = work / "game.iso"
        run([nintool, "gen", "-i", disc, "-o", source_iso])
        reference = source_iso.read_bytes()

        # Positional in/out plus extension sniffing: the exact nodtool shape.
        for ext in ("rvz", "gcz", "wia"):
            packed = work / f"packed.{ext}"
            unpacked = work / f"unpacked-{ext}.iso"
            run([nintool, "convert", source_iso, packed])
            run([nintool, "convert", packed, unpacked])
            if unpacked.read_bytes() != reference:
                sys.exit(f"FAILED: {ext} round-trip is not lossless")

        # The -i/-o form must keep working too.
        explicit = work / "explicit.rvz"
        run([nintool, "convert", "-i", source_iso, "-o", explicit])
        if explicit.stat().st_size == 0:
            sys.exit("FAILED: -i/-o produced an empty file")

        # "name:level" compression, as nodtool accepts it.
        run([nintool, "convert", "-c", "zstd:19", source_iso, work / "leveled.rvz"])

        if nodtool is not None and nodtool.exists():
            for ext in ("rvz", "wia"):
                theirs = work / f"nod-{ext}.{ext}"
                ours = work / f"nintool-{ext}.{ext}"
                run([nodtool, "convert", source_iso, theirs])
                run([nintool, "convert", source_iso, ours])
                if theirs.read_bytes() != ours.read_bytes():
                    sys.exit(f"FAILED: {ext} output differs from nodtool's")
            theirs_iso = work / "nod-back.iso"
            ours_iso = work / "nintool-back.iso"
            run([nodtool, "convert", work / "nod-rvz.rvz", theirs_iso])
            run([nintool, "convert", work / "nod-rvz.rvz", ours_iso])
            if theirs_iso.read_bytes() != ours_iso.read_bytes():
                sys.exit("FAILED: RVZ -> ISO output differs from nodtool's")

    print("compat_test: all nodtool-compatible convert paths OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
