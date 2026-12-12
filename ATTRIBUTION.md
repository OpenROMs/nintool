# Attribution

nintool is licensed GPL-2.0-or-later. It builds on the following projects.

## Dolphin Emulator

Portions of nintool are derived from Dolphin Emulator's disc tooling
(`DolphinTool`).

- License: GPL-2.0-or-later
- Source: https://github.com/dolphin-emu/dolphin

## nod

Disc image reading (ISO, GCZ, WIA, RVZ, WBFS, CISO, NFS, TGC) is provided by
the `nod` Rust library, linked through its C FFI. `vendor/nod` is upstream nod,
unmodified.

- License: MIT OR Apache-2.0
- Source: https://github.com/encounter/nod

## CLI11

Command-line parsing uses the vendored CLI11 single-header library.

- License: BSD-3-Clause
- Source: https://github.com/CLIUtils/CLI11

## Wiimm's ISO Tools (wit)

The `dolpatch`, `skeletonize`, `gettitles` and `diff` commands were inspired by
the feature set of Wiimm's ISO Tools (`wit`). The behaviour was studied from
wit's `patch.c`, `cmd_skeletonize()`, `cmd_diff()` and `cmd_gettitles()`, and
reimplemented independently against nintool's own API.

**No wit source code was copied.** wit is GPL-2.0; nintool is
GPL-2.0-or-later, so the licences are compatible, but the implementation here
is original.

- License: GPL-2.0
- Source: https://github.com/Wiimm/wiimms-iso-tools
