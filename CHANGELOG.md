# Changelog

## 1.0.0

First release with a stable CLI.

- `convert` is now a drop-in replacement for `nodtool convert`: it accepts the
  same positional `<input> <output>` arguments, infers the output container
  from the extension when `-f/--format` is omitted, and accepts
  `-c/--compression` as `name` or `name:level` with nodtool's aliases
  (`zst`/`zstd`/`zstandard`, `bz2`/`bzip2`, `lzma2`/`xz`, `deflate`/`gz`).
  Output is byte-identical to nodtool for RVZ and WIA.
- Fixed RVZ/WIA to ISO conversion, which previously failed because the
  compression flag was forwarded to nodtool even for uncompressed targets.
- Fixed `-c` defaulting to zstd for WIA, which produced different (and larger)
  archives than nodtool's lzma default.
- `nodtool` is located next to the executable on macOS and Windows as well as
  Linux.
- Release archives are self-contained on macOS (bundled dylibs) and Windows
  (static OpenSSL/CRT).
- Added `tests/compat_test.py`, which round-trips a generated disc through every
  writable container and compares against nodtool.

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
