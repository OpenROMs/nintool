# Changelog

## 1.0.0

First release with a stable CLI. `nintool` no longer shells out to `nodtool`:
every writer is implemented in C++.

- **Native RVZ/WIA writer.** Group compression for zstd, bzip2, LZMA and LZMA2,
  per-group deduplication, RVZ packing of Wii partition data, WIA/RVZ exception
  lists and the WIA purge-free layout. Output is verified against upstream
  `nod` in both directions (nod reads nintool's containers, nintool reads
  nod's) for GameCube and Wii, with every compression method.
- **Native GCZ writer** with zlib blocks and per-block adler32, matching nod's
  reader.
- `convert` is a drop-in replacement for `nodtool convert`: same positional
  `<input> <output>` arguments, output container inferred from the extension
  when `-f/--format` is omitted, and `-c/--compression` as `name` or
  `name:level` with nodtool's aliases (`zst`/`zstd`/`zstandard`, `bz2`/`bzip2`,
  `lzma2`/`xz`, `deflate`/`gz`). WIA defaults to LZMA, RVZ to zstd, as in nod.
- Reads WBFS, CISO, NFS and TGC as well as ISO, GCZ, WIA and RVZ.
- `tests/compat_test.py` round-trips synthetic GameCube and Wii images through
  every writable container and cross-checks against a reference `nodtool`;
  `ctest` runs the same suite.
- Release archives are self-contained on macOS (bundled dylibs) and Windows
  (static OpenSSL/CRT) and are built for Linux x86_64/arm64, macOS x86_64/arm64
  and Windows x86_64.

## 0.1.0

Initial release.

- `convert`: ISO and GCZ written natively; RVZ/WIA via the bundled `nodtool`.
- `verify`: CRC32, MD5 and SHA1 over the reconstructed disc, compared against
  hashes stored in the container; optional Redump DAT name lookup.
- `extract`: sys/ + files/ layout, partition selection, single-path extraction.
- `info`: text and JSON output (game ID, title, region, format, compression).
- `list`: FST tree with size and offset, batch input.
- `gen`: builds GameCube ISOs from an extracted directory.
- Reads ISO, GCZ, WIA, RVZ, WBFS, CISO, NFS and TGC through nod's C FFI.
- rcHash is stubbed (reports "not yet implemented").
