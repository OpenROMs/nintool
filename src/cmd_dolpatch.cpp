#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "nintool/cli.h"
#include "nintool/common.h"
#include "nintool/disc.h"

namespace fs = std::filesystem;

namespace nintool {
namespace {

// A signature is a literal byte pattern in main.dol and its equal-length
// replacement. Region/video patches are inherently per-game, so the built-in
// table is the extension point rather than a claim of universal support.
struct Signature {
  std::string name;
  std::string description;
  std::vector<uint8_t> find;
  std::vector<uint8_t> replace;
};

const std::vector<Signature>& signature_db() {
  // There is no single byte pattern that makes every disc region-free or
  // switches its video mode: both live in game code. The table is deliberately
  // empty so the tool never applies an unverified patch. Add verified
  // {find, replace} pairs here; --list reports which are present.
  static const std::vector<Signature> db;
  return db;
}

int hex_digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

std::string strip_0x(std::string s) {
  if (s.size() >= 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s.erase(0, 2);
  return s;
}

uint64_t parse_hex_offset(const std::string& text) {
  const std::string s = strip_0x(text);
  if (s.empty()) fail("empty --patch-offset");
  uint64_t value = 0;
  for (char c : s) {
    const int d = hex_digit(c);
    if (d < 0) fail("invalid hex offset: '" + text + "'");
    value = (value << 4) | static_cast<uint64_t>(d);
  }
  return value;
}

std::vector<uint8_t> parse_hex_bytes(const std::string& text) {
  const std::string s = strip_0x(text);
  if (s.size() % 2 != 0) fail("--patch-data needs an even number of hex digits: '" + text + "'");
  std::vector<uint8_t> out;
  out.reserve(s.size() / 2);
  for (size_t i = 0; i < s.size(); i += 2) {
    const int hi = hex_digit(s[i]);
    const int lo = hex_digit(s[i + 1]);
    if (hi < 0 || lo < 0) fail("invalid hex byte in --patch-data: '" + text + "'");
    out.push_back(static_cast<uint8_t>((hi << 4) | lo));
  }
  return out;
}

void apply_generic_patches(std::vector<uint8_t>& dol, const DolPatchOptions& opts) {
  if (opts.patch_offsets.size() != opts.patch_data.size()) {
    fail("--patch-offset and --patch-data must be supplied in pairs");
  }
  for (size_t i = 0; i < opts.patch_offsets.size(); ++i) {
    const uint64_t offset = parse_hex_offset(opts.patch_offsets[i]);
    const std::vector<uint8_t> data = parse_hex_bytes(opts.patch_data[i]);
    if (offset + data.size() > dol.size()) {
      fail("patch at 0x" + opts.patch_offsets[i] + " (" + std::to_string(data.size()) +
           " bytes) exceeds main.dol size " + std::to_string(dol.size()));
    }
    std::memcpy(dol.data() + offset, data.data(), data.size());
  }
}

// Replaces every occurrence of sig.find with sig.replace (same length).
size_t apply_signature(std::vector<uint8_t>& dol, const Signature& sig, bool replace) {
  if (sig.find.empty()) return 0;
  if (replace && sig.find.size() != sig.replace.size()) return 0;
  size_t count = 0;
  for (size_t i = 0; i + sig.find.size() <= dol.size();) {
    if (std::memcmp(dol.data() + i, sig.find.data(), sig.find.size()) == 0) {
      ++count;
      if (replace) std::memcpy(dol.data() + i, sig.replace.data(), sig.replace.size());
      i += sig.find.size();
    } else {
      ++i;
    }
  }
  return count;
}

}  // namespace

CLI::App* make_dolpatch_cmd(CLI::App& parent, DolPatchOptions& opts) {
  CLI::App* cmd = parent.add_subcommand("dolpatch", "Patch a disc's main DOL (boot executable)");
  cmd->add_option("-i,--input", opts.input, "Input disc image")
      ->required()
      ->check(CLI::ExistingFile);
  cmd->add_option("-o,--output", opts.output, "Output disc image (required unless --list)");
  cmd->add_flag("--region-free", opts.region_free,
                "Set the boot-sector region code to 'A' (All) and apply known DOL signatures");
  cmd->add_option("--vidtv", opts.vidtv, "Video mode: NTSC|PAL|AUTO")
      ->check(CLI::IsMember({"NTSC", "PAL", "AUTO"}));
  cmd->add_option("--patch-offset", opts.patch_offsets,
                  "Hex byte offset into main.dol (repeatable, paired with --patch-data)");
  cmd->add_option("--patch-data", opts.patch_data,
                  "Hex bytes to write (repeatable, paired with --patch-offset)");
  cmd->add_flag("--list", opts.list, "List known signatures present in main.dol; do not modify");
  cmd->footer(
      "main.dol-level region/video patches are per-game. The built-in signature table is\n"
      "conservative; use --patch-offset/--patch-data for a manual patch. Write operations\n"
      "rebuild the image via extract + gen and currently support GameCube images only.");
  return cmd;
}

int run_dolpatch(const DolPatchOptions& opts) {
  Disc disc(opts.input);
  Partition part = disc.open_partition_kind(NOD_PARTITION_KIND_DATA);
  const PartitionBlobs blobs = part.blobs();
  if (blobs.dol.empty()) fail("the DATA partition has no main.dol");

  std::vector<uint8_t> dol = blobs.dol;

  if (opts.list) {
    std::printf("main.dol: %zu bytes\n", dol.size());
    size_t found = 0;
    for (const Signature& sig : signature_db()) {
      const size_t hits = apply_signature(dol, sig, false);
      if (hits != 0) {
        ++found;
        std::printf("  %-20s %s (%zu match%s)\n", sig.name.c_str(), sig.description.c_str(),
                    hits, hits == 1 ? "" : "es");
      }
    }
    if (found == 0) std::printf("No known signatures found.\n");
    return 0;
  }

  if (opts.output.empty()) fail("-o/--output is required unless --list is used");

  apply_generic_patches(dol, opts);

  bool region_signature = false;
  if (opts.region_free) {
    for (const Signature& sig : signature_db()) {
      if (sig.name != "region-free") continue;
      if (apply_signature(dol, sig, true) != 0) region_signature = true;
    }
  }

  bool video_signature = false;
  if (opts.vidtv != "AUTO") {
    for (const Signature& sig : signature_db()) {
      if (sig.name != "vidtv") continue;
      if (apply_signature(dol, sig, true) != 0) video_signature = true;
    }
    if (!video_signature) {
      std::fprintf(stderr,
                   "nintool: note: no known --vidtv signature matched main.dol; "
                   "the DOL is unchanged for this option\n");
    }
  }

  if (disc.is_wii()) {
    fail(
        "dolpatch write operations currently support GameCube images only: nod is "
        "read-only and 'gen' rebuilds GameCube ISOs only (use --list for Wii discs)");
  }

  TempDir tmp("nintool-dolpatch-");
  extract_data_partition(opts.input, tmp.path, true);
  write_file((fs::path(tmp.path) / "sys" / "main.dol").string(), dol);

  if (opts.region_free) {
    const fs::path boot_path = fs::path(tmp.path) / "sys" / "boot.bin";
    std::vector<uint8_t> boot = read_file(boot_path.string());
    if (boot.size() < 4) fail("sys/boot.bin is too small to hold a game ID");
    boot[3] = 'A';  // region code: A = All / region-free
    write_file(boot_path.string(), boot);
    std::printf("region-free: boot-sector region code set to 'A'%s\n",
                region_signature ? " (DOL signature applied)" : "");
  }

  build_gamecube_iso(tmp.path, opts.output);
  std::printf("Patched main.dol (%zu bytes) -> %s\n", dol.size(), opts.output.c_str());
  return 0;
}

}  // namespace nintool
