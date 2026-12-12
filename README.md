# nintool

> Cross-platform GameCube/Wii disc image toolkit —
> convert, verify, extract, inspect.
>
> **C++17 port** merging
> [DolphinTool](https://github.com/dolphin-emu/dolphin) features
> with [nod](https://github.com/encounter/nod) format support.
> Maintained under [OpenROMs](https://github.com/OpenROMs).
> GPL-2.0-or-later.

## Download

Prebuilt binaries are attached to every [release](https://github.com/OpenROMs/nintool/releases):

| Archive | Platform |
| --- | --- |
| `nintool-linux-x86_64.tar.gz` | Linux x86_64 |
| `nintool-linux-arm64.tar.gz` | Linux arm64 |
| `nintool-macos-arm64.tar.gz` | macOS Apple Silicon |
| `nintool-macos-x86_64.tar.gz` | macOS Intel |
| `nintool-windows-x86_64.zip` | Windows x86_64 |

Every archive holds a single self-contained binary: OpenSSL, zlib, bzip2,
zstd and liblzma are linked statically on macOS and Windows, so nothing has to
be installed alongside it. The Linux builds use the distribution's libraries
(`libssl`, `zlib`, `libbz2`, `libzstd`, `liblzma`).

## Supported formats

| Format | Read | Write |
|--------|------|-------|
| ISO    | ✅   | ✅    |
| RVZ    | ✅   | ✅    |
| WIA    | ✅   | ✅    |
| GCZ    | ✅   | ✅    |
| WBFS   | ✅   | —     |
| CISO   | ✅   | —     |
| NFS    | ✅   | —     |
| TGC    | ✅   | —     |
| NKit2  | ❌   | —     |

## Commands

- `convert` — convert between formats
- `verify`  — hash + integrity check (CRC32/MD5/SHA1/rcHash)
- `extract` — extract files from disc image
- `info`    — display disc metadata (JSON supported)
- `list`    — list FST file tree
- `gen`     — build ISO from directory
- `dolpatch` — patch a disc's main DOL (manual byte patches, region flag)
- `skeletonize` — zero game data while keeping the disc layout
- `gettitles` — look up a title from a wiitdb database
- `diff`    — compare two images file by file (FST files and system blobs)

## Build

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release
```

Requirements: CMake ≥ 3.20, a C++17 compiler, OpenSSL, zlib, bzip2, zstd,
liblzma, and a Rust toolchain ≥ 1.85 (nod uses edition 2024). Cargo builds
`libnod.a` automatically.

Without vcpkg, install `libssl-dev zlib1g-dev libbz2-dev libzstd-dev
liblzma-dev` (Debian/Ubuntu) or `openssl zlib bzip2 zstd xz` (Homebrew) and
configure normally.

## Architecture

```
nintool (C++17)
   └── links libnod.a  ──► nod-ffi (C ABI over the nod Rust crate)
                            reads ISO/GCZ/WIA/RVZ/WBFS/CISO/NFS/TGC
```

nod-ffi exposes a **read-only** API: it can open discs, partitions and FST
files, but has no writer. `nintool` therefore implements every writer itself in
C++ — ISO, GCZ (zlib blocks with adler32), and RVZ/WIA (zstd, bzip2, LZMA and
LZMA2 group compression, exception lists, deduplication and RVZ packing). No
external `nodtool` process is spawned. No Rust code is written by this project;
the Rust in `vendor/nod` is upstream nod, unmodified.

## Usage

```sh
nintool info -i game.iso --json
nintool verify -i game.iso
nintool extract -i game.iso -o out/
nintool list -i game.iso
nintool convert -i game.iso -o game.rvz -c zstd -l 19
nintool convert -i game.rvz -o game.iso
nintool gen -i out/ -o rebuilt.iso
nintool dolpatch -i game.iso -o patched.iso --patch-offset=0x1234 --patch-data=DEADBEEF
nintool skeletonize -i game.iso -o skeleton.iso --keep-system-files
nintool gettitles game.iso --db ~/.nintool/wiitdb.txt
nintool diff a.iso b.iso --fast
```

`convert` also accepts nodtool's positional form and infers the output format
from the file extension, so existing nodtool call sites keep working:

```sh
nintool convert game.iso game.rvz      # same as: -i game.iso -o game.rvz -f rvz
nintool convert game.rvz game.iso      # same as: -i game.rvz -o game.iso -f iso
nintool convert -c zstd:19 game.iso game.rvz
```

`-f/--format` is only needed when the output name has no recognised extension
(`.iso`, `.gcm`, `.gcz`, `.wia`, `.rvz`).

Compression defaults follow the format: RVZ/WIA uses zstd level 5, LZMA and
LZMA2 level 6, bzip2 level 9, and GCZ deflate level 6. Pass `-l 19` for the
smallest (and much slower) RVZ.

`gen` builds GameCube images only; Wii partition rebuilding is not implemented.

## Tests

```sh
python3 tests/make_wii_fixture.py /tmp/wii.iso   # synthetic, nod-valid Wii image
python3 tests/compat_test.py build/nintool [path/to/nodtool]
python3 tests/features_test.py build/nintool     # dolpatch/skeletonize/gettitles/diff
```

`compat_test.py` round-trips synthetic GameCube and Wii images through RVZ and
WIA with every compression method, checks the ISO is byte-identical, and — when
a reference `nodtool` is passed — verifies that nod reads nintool's containers
and that nintool reads nod's, including WBFS and GCZ. `ctest` runs the same
suite.

## Notes

- `rcHash` (RetroAchievements) is not implemented yet and reports so; it never
  returns a wrong hash.
- `--scrub` applies to WBFS and CISO only, matching nodtool; other output
  formats warn that it is not applied.
- Input format is auto-detected; the output format comes from `-f` or the
  output file extension.
- NKit2 images are not supported: nod has no NKit reader, so nintool cannot
  open them either.
- `dolpatch` and `skeletonize` write GameCube images only. nod exposes a
  read-only API, so both rebuild through `extract` + `gen`; Wii images can be
  read (`--list`, `diff`, `gettitles`) but not rewritten.
- `dolpatch --region-free` sets the boot-sector region code to `A` (All).
  main.dol region/video patches are per-game, so the built-in signature table
  is intentionally empty; use `--patch-offset`/`--patch-data` for a verified
  patch. `--list` reports which signatures match.
- `gettitles` reads the public GameTDB `wiitdb.txt` format. `--download` shells
  out to `curl` and skips gracefully when it is unavailable.
- `skeletonize` keeps the boot block, BI2, FST and the DOL/apploader headers so
  the output still parses; game data becomes zeros of the same length.

## License

GPL-2.0-or-later.
Portions from Dolphin Emulator (GPL-2.0-or-later).
nod library (MIT/Apache-2.0) linked via C FFI.
