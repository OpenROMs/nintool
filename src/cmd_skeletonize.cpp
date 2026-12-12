#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "nintool/cli.h"
#include "nintool/common.h"
#include "nintool/disc.h"

namespace fs = std::filesystem;

namespace nintool {
namespace {

// Iterative glob supporting '*' and '?'. Case-sensitive.
bool glob_match(const char* pattern, const char* text) {
  const char* star = nullptr;
  const char* resume = nullptr;
  while (*text != '\0') {
    if (*pattern == '?' || *pattern == *text) {
      ++pattern;
      ++text;
    } else if (*pattern == '*') {
      star = pattern++;
      resume = text;
    } else if (star != nullptr) {
      pattern = star + 1;
      text = ++resume;
    } else {
      return false;
    }
  }
  while (*pattern == '*') ++pattern;
  return *pattern == '\0';
}

bool keep_matches(const std::string& path, const std::vector<std::string>& patterns) {
  const std::string base = fs::path(path).filename().string();
  for (const std::string& pattern : patterns) {
    if (pattern.find('/') != std::string::npos) {
      if (glob_match(pattern.c_str(), path.c_str()) ||
          glob_match(pattern.c_str(), ("files/" + path).c_str())) {
        return true;
      }
    } else if (glob_match(pattern.c_str(), base.c_str()) ||
               glob_match(pattern.c_str(), path.c_str())) {
      return true;
    }
  }
  return false;
}

void zero_file(const fs::path& path, uint64_t size) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) fail("cannot open '" + path.string() + "'");
  const std::vector<uint8_t> zeros(1u << 20, 0);
  uint64_t remaining = size;
  while (remaining > 0) {
    const size_t chunk = static_cast<size_t>(std::min<uint64_t>(remaining, zeros.size()));
    out.write(reinterpret_cast<const char*>(zeros.data()), static_cast<std::streamsize>(chunk));
    remaining -= chunk;
  }
  if (!out) fail("cannot write '" + path.string() + "'");
}

// Zeroes everything after `header_size` so the disc keeps a valid DOL/apploader
// header (nod uses those headers to size the blobs) while the code is gone.
uint64_t zero_body(const fs::path& path, uint64_t header_size) {
  const uint64_t size = file_size(path.string());
  if (size <= header_size) return 0;
  std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
  if (!file) fail("cannot open '" + path.string() + "'");
  file.seekp(static_cast<std::streamoff>(header_size));
  const std::vector<uint8_t> zeros(1u << 20, 0);
  uint64_t remaining = size - header_size;
  while (remaining > 0) {
    const size_t chunk = static_cast<size_t>(std::min<uint64_t>(remaining, zeros.size()));
    file.write(reinterpret_cast<const char*>(zeros.data()), static_cast<std::streamsize>(chunk));
    remaining -= chunk;
  }
  if (!file) fail("cannot write '" + path.string() + "'");
  return size - header_size;
}

}  // namespace

CLI::App* make_skeletonize_cmd(CLI::App& parent, SkeletonizeOptions& opts) {
  CLI::App* cmd =
      parent.add_subcommand("skeletonize", "Replace file contents with zeros, keeping the disc layout");
  cmd->add_option("-i,--input", opts.input, "Input disc image")
      ->required()
      ->check(CLI::ExistingFile);
  cmd->add_option("-o,--output", opts.output, "Output disc image")->required();
  cmd->add_flag("--keep-system-files", opts.keep_system_files,
                "Keep main.dol and apploader intact; zero only game data files");
  cmd->add_option("--keep", opts.keep,
                  "Glob of files to keep intact (repeatable, e.g. --keep=*.dol)");
  cmd->footer(
      "Skeletonizing rebuilds the image via extract + gen and currently supports\n"
      "GameCube images only. Kept files stay byte-identical; all other game data is\n"
      "replaced with zeros of the same length.");
  return cmd;
}

int run_skeletonize(const SkeletonizeOptions& opts) {
  Disc disc(opts.input);
  if (disc.is_wii()) {
    fail(
        "skeletonize currently supports GameCube images only: nod is read-only and "
        "'gen' rebuilds GameCube ISOs only");
  }

  Partition part = disc.open_partition_kind(NOD_PARTITION_KIND_DATA);
  const FstTable fst = part.fst();

  TempDir tmp("nintool-skeleton-");
  extract_data_partition(opts.input, tmp.path, true);

  uint64_t zeroed = 0;
  uint64_t kept = 0;
  size_t zeroed_files = 0;
  for (const FstFile& file : fst.files) {
    if (keep_matches(file.path, opts.keep)) {
      kept += file.size;
      continue;
    }
    zero_file(fs::path(tmp.path) / "files" / file.path, file.size);
    zeroed += file.size;
    ++zeroed_files;
  }

  uint64_t system_zeroed = 0;
  if (!opts.keep_system_files) {
    const fs::path dol = fs::path(tmp.path) / "sys" / "main.dol";
    const fs::path apploader = fs::path(tmp.path) / "sys" / "apploader.bin";
    if (fs::exists(dol)) system_zeroed += zero_body(dol, 0x100);        // DOL header
    if (fs::exists(apploader)) system_zeroed += zero_body(apploader, 0x20);  // apploader header
  }

  build_gamecube_iso(tmp.path, opts.output);

  std::printf("Skeletonized %zu file(s): %s zeroed, %s kept", zeroed_files,
              human_size(zeroed).c_str(), human_size(kept).c_str());
  if (system_zeroed != 0) {
    std::printf(", %s of system code zeroed", human_size(system_zeroed).c_str());
  }
  std::printf("\n");
  return 0;
}

}  // namespace nintool
