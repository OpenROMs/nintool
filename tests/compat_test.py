#!/usr/bin/env python3
"""End-to-end round-trip checks for nintool's native WIA/RVZ writers.

Builds a synthetic GameCube disc (with `nintool gen`) and a synthetic encrypted
Wii disc (with `make_wii_fixture.py`), converts each one into every supported
container/compression combination, converts it back to ISO and requires the
result to be byte-identical to the source image.

When a reference `nodtool` binary is passed as the second argument, its output
is cross-checked as well: nintool must read nodtool's files and nodtool must
read nintool's files back to the same ISO.

Usage: compat_test.py <path-to-nintool> [<path-to-nodtool>]
"""

import hashlib
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

GCN_MAGIC = b"\xc2\x33\x9f\x3d"

# (extension, compression argument) pairs. None means "format default".
CASES = [
    ("rvz", None),
    ("rvz", "zstd:1"),
    ("rvz", "none"),
    ("rvz", "bzip2"),
    ("rvz", "lzma"),
    ("rvz", "lzma2"),
    ("wia", None),
    ("wia", "none"),
    ("wia", "bzip2:5"),
    ("wia", "lzma2"),
    ("wia", "zstd"),
]


def run(cmd):
    proc = subprocess.run([str(c) for c in cmd], capture_output=True, text=True)
    if proc.returncode != 0:
        sys.exit(
            f"FAILED: {' '.join(str(c) for c in cmd)} (exit {proc.returncode})\n"
            f"stdout:\n{proc.stdout}\nstderr:\n{proc.stderr}"
        )
    return proc


def digest(path: Path) -> str:
    sha = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            sha.update(chunk)
    return sha.hexdigest()


def build_gamecube_fixture(root: Path) -> Path:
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


def roundtrip(nintool: Path, work: Path, source: Path, label: str) -> None:
    reference = digest(source)
    for extension, compression in CASES:
        tag = f"{label}-{extension}-{(compression or 'default').replace(':', '-')}"
        packed = work / f"{tag}.{extension}"
        unpacked = work / f"{tag}-back.iso"
        cmd = [nintool, "convert"]
        if compression is not None:
            cmd += ["-c", compression]
        run(cmd + [source, packed])
        if packed.stat().st_size == 0:
            sys.exit(f"FAILED: {tag} produced an empty file")
        run([nintool, "convert", packed, unpacked])
        if digest(unpacked) != reference:
            sys.exit(f"FAILED: {tag} round-trip is not lossless")

    # Explicit -i/-o and a non-default block size must work as well.
    explicit = work / f"{label}-explicit.rvz"
    run([nintool, "convert", "-i", source, "-o", explicit, "-b", "65536"])
    run([nintool, "convert", explicit, work / f"{label}-explicit.iso"])
    if digest(work / f"{label}-explicit.iso") != reference:
        sys.exit(f"FAILED: {label} -b 65536 round-trip is not lossless")


def cross_check(nintool: Path, nodtool: Path, work: Path, source: Path, label: str) -> None:
    """nintool and nodtool must read each other's containers."""
    reference = digest(source)
    for extension in ("rvz", "wia"):
        ours = work / f"{label}-ours.{extension}"
        theirs = work / f"{label}-theirs.{extension}"
        run([nintool, "convert", source, ours])
        run([nodtool, "convert", source, theirs])
        run([nodtool, "convert", ours, work / f"{label}-ours-by-nod.iso"])
        run([nintool, "convert", theirs, work / f"{label}-theirs-by-nintool.iso"])
        for produced in ("ours-by-nod", "theirs-by-nintool"):
            path = work / f"{label}-{produced}.iso"
            if digest(path) != reference:
                sys.exit(f"FAILED: {label} {extension} cross-read ({produced}) differs")


def read_only_containers(nintool: Path, nodtool: Path, work: Path, source: Path, label: str) -> None:
    """OpenROM converts WBFS/GCZ back to ISO, so nintool must read both."""
    reference = digest(source)
    for extension in ("wbfs", "gcz"):
        packed = work / f"{label}-ref.{extension}"
        run([nodtool, "convert", source, packed])
        unpacked = work / f"{label}-{extension}-back.iso"
        run([nintool, "convert", packed, unpacked])
        if digest(unpacked) != reference:
            sys.exit(f"FAILED: {label} {extension} -> ISO is not lossless")

    ours = work / f"{label}-ours.gcz"
    run([nintool, "convert", source, ours])
    run([nodtool, "convert", ours, work / f"{label}-ours-gcz.iso"])
    if digest(work / f"{label}-ours-gcz.iso") != reference:
        sys.exit(f"FAILED: {label} nintool GCZ is not readable by nodtool")


def main() -> int:
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    nintool = Path(sys.argv[1]).resolve()
    nodtool = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else None

    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)

        gc_dir = build_gamecube_fixture(work)
        gc_iso = work / "game.iso"
        run([nintool, "gen", "-i", gc_dir, "-o", gc_iso])
        roundtrip(nintool, work, gc_iso, "gc")
        if nodtool is not None and nodtool.exists():
            cross_check(nintool, nodtool, work, gc_iso, "gc")
            read_only_containers(nintool, nodtool, work, gc_iso, "gc")

        wii_iso = work / "wii.iso"
        run([sys.executable, Path(__file__).with_name("make_wii_fixture.py"), wii_iso])
        roundtrip(nintool, work, wii_iso, "wii")
        if nodtool is not None and nodtool.exists():
            cross_check(nintool, nodtool, work, wii_iso, "wii")
            read_only_containers(nintool, nodtool, work, wii_iso, "wii")

    print("compat_test: all WIA/RVZ round-trips are lossless")
    return 0


if __name__ == "__main__":
    sys.exit(main())
