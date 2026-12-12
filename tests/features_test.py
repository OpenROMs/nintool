#!/usr/bin/env python3
"""End-to-end checks for nintool's disc editing commands.

Builds a synthetic GameCube image with `nintool gen` and exercises
`dolpatch`, `skeletonize`, `gettitles` and `diff`. The fixture uses a valid
apploader header (size/trailer fields) so `extract` -> `gen` reproduces the
image byte for byte, which is the rebuild path the editing commands use.

Usage: features_test.py <path-to-nintool>
"""

import json
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

GCN_MAGIC = b"\xc2\x33\x9f\x3d"


def run(args, expect=0):
    proc = subprocess.run([str(a) for a in args], capture_output=True, text=True)
    if expect is not None and proc.returncode != expect:
        sys.exit(
            f"FAILED: {' '.join(str(a) for a in args)} (exit {proc.returncode}, "
            f"expected {expect})\nstdout:\n{proc.stdout}\nstderr:\n{proc.stderr}"
        )
    return proc


def check(condition, message):
    if not condition:
        sys.exit(f"FAILED: {message}")


def build_disc(root: Path, readme: bytes, extra: bool, drop_data: bool) -> Path:
    sys_dir = root / "disc" / "sys"
    files_dir = root / "disc" / "files"
    (files_dir / "sub").mkdir(parents=True)
    sys_dir.mkdir(parents=True)

    boot = bytearray(0x440)
    boot[0:6] = b"GTEST1"
    boot[0x1C:0x20] = GCN_MAGIC
    boot[0x20:0x31] = b"nintool feature test"
    (sys_dir / "boot.bin").write_bytes(bytes(boot))
    (sys_dir / "bi2.bin").write_bytes(bytes(0x2000))

    # Apploader header: date[16], entry point, size, trailer size, padding.
    apploader = bytearray(0x20 + 0x100)
    struct.pack_into(">I", apploader, 0x14, 0x100)
    struct.pack_into(">I", apploader, 0x18, 0)
    for i in range(0x20, len(apploader)):
        apploader[i] = (i * 7 + 3) & 0xFF
    (sys_dir / "apploader.bin").write_bytes(bytes(apploader))

    dol = bytearray(0x300)
    struct.pack_into(">I", dol, 0x00, 0x100)  # text_offs[0]
    struct.pack_into(">I", dol, 0x90, 0x200)  # text_sizes[0]
    for i in range(0x100, len(dol)):
        dol[i] = (i * 3 + 1) & 0xFF
    (sys_dir / "main.dol").write_bytes(bytes(dol))

    (files_dir / "readme.txt").write_bytes(readme)
    if not drop_data:
        (files_dir / "sub" / "data.bin").write_bytes(bytes(range(256)) * 4)
    if extra:
        (files_dir / "extra.bin").write_bytes(b"extra" * 100)
    return root / "disc"


def extract(nintool: Path, image: Path, out: Path) -> Path:
    run([nintool, "extract", "-i", image, "-o", out, "-q"])
    return out


def main() -> None:
    if len(sys.argv) != 2:
        sys.exit("usage: features_test.py <path-to-nintool>")
    nintool = Path(sys.argv[1]).resolve()

    with tempfile.TemporaryDirectory(prefix="nintool-features-") as tmp:
        work = Path(tmp)

        readme = b"hello gamecube\n" * 10
        disc = build_disc(work, readme, extra=False, drop_data=False)
        game = work / "game.iso"
        run([nintool, "gen", "-i", disc, "-o", game])
        check(game.stat().st_size > 0, "gen produced an empty image")

        # The editing commands rebuild through extract + gen; require that path
        # to be byte-identical for this fixture.
        rebuilt = work / "rebuilt.iso"
        run([nintool, "gen", "-i", extract(nintool, game, work / "ex"), "-o", rebuilt])
        check(game.read_bytes() == rebuilt.read_bytes(),
              "extract -> gen is not byte-identical")

        original = extract(nintool, game, work / "original")
        original_dol = (original / "sys" / "main.dol").read_bytes()
        original_apploader = (original / "sys" / "apploader.bin").read_bytes()

        for command in ("dolpatch", "skeletonize", "gettitles", "diff"):
            help_text = run([nintool, command, "--help"]).stdout
            check(f"Usage: nintool {command}" in help_text,
                  f"{command} --help does not show usage")

        # ---------------------------------------------------------- dolpatch
        listing = run([nintool, "dolpatch", "-i", game, "--list"])
        check("No known signatures found." in listing.stdout,
              "dolpatch --list did not report the empty signature table")

        patched = work / "patched.iso"
        run([nintool, "dolpatch", "-i", game, "-o", patched,
             "--patch-offset=0x100", "--patch-data=DEADBEEF"])
        check(patched.stat().st_size == game.stat().st_size,
              "dolpatch changed the image size")
        patched_dol = (extract(nintool, patched, work / "patched-ex") /
                       "sys" / "main.dol").read_bytes()
        check(patched_dol[0x100:0x104] == b"\xde\xad\xbe\xef",
              "dolpatch did not write the requested bytes")
        check(patched_dol[0x104:] == original_dol[0x104:],
              "dolpatch modified bytes outside the patch")

        region = work / "region.iso"
        run([nintool, "dolpatch", "-i", game, "-o", region, "--region-free"])
        region_boot = (extract(nintool, region, work / "region-ex") /
                       "sys" / "boot.bin").read_bytes()
        check(region_boot[:6] == b"GTEAT1",
              f"--region-free did not set the region code: {region_boot[:6]!r}")

        # -------------------------------------------------------- skeletonize
        skeleton = work / "skeleton.iso"
        run([nintool, "skeletonize", "-i", game, "-o", skeleton])
        check(skeleton.stat().st_size == game.stat().st_size,
              "skeletonize changed the image size")
        skeleton_ex = extract(nintool, skeleton, work / "skeleton-ex")
        for relative in ("readme.txt", "sub/data.bin"):
            data = (skeleton_ex / "files" / relative).read_bytes()
            check(not any(data), f"skeletonize left data in files/{relative}")
        skeleton_dol = (skeleton_ex / "sys" / "main.dol").read_bytes()
        check(skeleton_dol[:0x100] == original_dol[:0x100],
              "skeletonize damaged the DOL header")
        check(not any(skeleton_dol[0x100:]), "skeletonize left data in the DOL body")

        kept = work / "kept.iso"
        run([nintool, "skeletonize", "-i", game, "-o", kept,
             "--keep-system-files", "--keep=readme.txt"])
        kept_ex = extract(nintool, kept, work / "kept-ex")
        check((kept_ex / "sys" / "main.dol").read_bytes() == original_dol,
              "--keep-system-files did not preserve main.dol")
        check((kept_ex / "sys" / "apploader.bin").read_bytes() == original_apploader,
              "--keep-system-files did not preserve apploader.bin")
        check((kept_ex / "files" / "readme.txt").read_bytes() == readme,
              "--keep=readme.txt did not preserve the file")
        check(not any((kept_ex / "files" / "sub" / "data.bin").read_bytes()),
              "--keep zeroed more than it should")

        # ---------------------------------------------------------- gettitles
        db = work / "wiitdb.txt"
        db.write_text("TITLES = test\nGTEST1 = Test Game\n# comment\n")
        text = run([nintool, "gettitles", "-i", game, "--db", db])
        check("GTEST1" in text.stdout and "Test Game" in text.stdout,
              "gettitles did not resolve the image game ID")
        positional = run([nintool, "gettitles", "GTEST1", "--db", db])
        check("Test Game" in positional.stdout,
              "gettitles did not accept a positional game ID")
        payload = json.loads(run([nintool, "gettitles", "-i", game, "--db", db,
                                  "--json"]).stdout)
        check(payload["game_id"] == "GTEST1" and payload["title"] == "Test Game"
              and payload["found"] is True, f"unexpected gettitles JSON: {payload}")
        run([nintool, "gettitles", "ZZZZZZ", "--db", db], expect=1)

        # -------------------------------------------------------------- diff
        same = run([nintool, "diff", game, game])
        check("Differences: none" in same.stdout, "diff reported a difference for one image")

        changed_disc = build_disc(work / "changed", readme=bytes([readme[0] ^ 0xFF]) + readme[1:],
                                  extra=False, drop_data=False)
        changed = work / "changed.iso"
        run([nintool, "gen", "-i", changed_disc, "-o", changed])
        changed_out = run([nintool, "diff", game, changed], expect=1)
        check("changed:" in changed_out.stdout and "readme.txt" in changed_out.stdout,
              "diff did not report the changed file")
        fast_out = run([nintool, "diff", game, changed, "--fast"], expect=1)
        check("readme.txt" in fast_out.stdout, "diff --fast did not report the change")

        added_disc = build_disc(work / "added", readme=readme, extra=True, drop_data=False)
        added = work / "added.iso"
        run([nintool, "gen", "-i", added_disc, "-o", added])
        added_out = run([nintool, "diff", game, added, "--json"], expect=1)
        added_json = json.loads(added_out.stdout)
        added_files = [p for part in added_json["partitions"] for p in part["added"]]
        check("extra.bin" in added_files, f"unexpected diff JSON: {added_json}")

        removed_disc = build_disc(work / "removed", readme=readme, extra=False, drop_data=True)
        removed = work / "removed.iso"
        run([nintool, "gen", "-i", removed_disc, "-o", removed])
        removed_out = run([nintool, "diff", game, removed], expect=1)
        check("removed:" in removed_out.stdout and "sub/data.bin" in removed_out.stdout,
              "diff did not report the removed file")

        # A DOL byte change lives outside the FST; diff must still see it.
        dol_disc = build_disc(work / "dolchanged", readme=readme, extra=False, drop_data=False)
        dol_path = dol_disc / "sys" / "main.dol"
        dol_bytes = bytearray(dol_path.read_bytes())
        dol_bytes[0x100] ^= 0xFF
        dol_path.write_bytes(bytes(dol_bytes))
        dol_iso = work / "dolchanged.iso"
        run([nintool, "gen", "-i", dol_disc, "-o", dol_iso])
        dol_out = run([nintool, "diff", game, dol_iso], expect=1)
        check("sys/main.dol" in dol_out.stdout, "diff did not report the DOL change")

    print("features: all checks passed")


if __name__ == "__main__":
    main()
