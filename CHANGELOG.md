# Changelog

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
