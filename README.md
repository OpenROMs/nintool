# nintool

> Cross-platform GameCube/Wii disc image toolkit —
> convert, verify, extract, inspect.
>
> **C++17 port** merging
> [DolphinTool](https://github.com/dolphin-emu/dolphin) features
> with [nod](https://github.com/encounter/nod) format support.
> Maintained under [OpenROMs](https://github.com/OpenROMs).
> GPL-2.0-or-later.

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

## Build

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release
```

Requirements: CMake ≥ 3.20, a C++17 compiler, OpenSSL, zlib, and a Rust
toolchain ≥ 1.85 (nod uses edition 2024). Cargo builds `libnod.a` and
`nodtool` automatically; `nodtool` is copied next to the `nintool` binary.

Without vcpkg, install `libssl-dev zlib1g-dev` (Debian/Ubuntu) or
`openssl zlib` (Homebrew) and configure normally.

## Architecture

```
nintool (C++17)
   ├── links libnod.a  ──► nod-ffi (C ABI over the nod Rust crate)
   │                        reads ISO/GCZ/WIA/RVZ/WBFS/CISO/NFS/TGC
   └── invokes nodtool ──► nod's own writer, for RVZ/WIA output
```

nod-ffi exposes a **read-only** API: it can open discs, partitions and FST
files, but has no writer. `nintool` therefore implements ISO and GCZ output
natively in C++ (GCZ uses zlib blocks with adler32 per block, matching nod's
reader) and delegates RVZ/WIA to `nodtool`, which is built from the same
vendored Rust sources and shipped alongside. No Rust code is written by this
project; the Rust in `vendor/nod` is upstream nod, unmodified.

## Usage

```sh
nintool info -i game.iso --json
nintool verify -i game.iso
nintool extract -i game.iso -o out/
nintool list -i game.iso
nintool convert -i game.iso -o game.rvz -c zstd -l 19
nintool convert -i game.rvz -o game.iso
nintool gen -i out/ -o rebuilt.iso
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

`gen` builds GameCube images only; Wii partition rebuilding is not implemented.

## Notes

- `rcHash` (RetroAchievements) is not implemented yet and reports so; it never
  returns a wrong hash.
- `--scrub` is forwarded to nodtool for RVZ/WIA; ISO and GCZ output warn that
  it is not applied.
- Input format is auto-detected; the output format comes from `-f` or the
  output file extension.
- NKit2 images are not supported: nod has no NKit reader, so nintool cannot
  open them either.

## License

GPL-2.0-or-later.
Portions from Dolphin Emulator (GPL-2.0-or-later).
nod library (MIT/Apache-2.0) linked via C FFI.
