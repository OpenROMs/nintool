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

void write_blob(const fs::path& path, const std::vector<uint8_t>& data) {
  if (data.empty()) return;
  fs::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary);
  out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
  if (!out) fail("cannot write '" + path.string() + "'");
}

void write_sys_blobs(const fs::path& root, const PartitionBlobs& blobs) {
  write_blob(root / "sys" / "boot.bin", blobs.boot);
  write_blob(root / "sys" / "bi2.bin", blobs.bi2);
  write_blob(root / "sys" / "apploader.bin", blobs.apploader);
  write_blob(root / "sys" / "main.dol", blobs.dol);
  write_blob(root / "sys" / "fst.bin", blobs.fst);
  write_blob(root / "sys" / "ticket.bin", blobs.ticket);
  write_blob(root / "sys" / "tmd.bin", blobs.tmd);
  write_blob(root / "sys" / "cert.bin", blobs.cert_chain);
  write_blob(root / "sys" / "h3.bin", blobs.h3_table);
}

void extract_file(Partition& part, const FstFile& file, const fs::path& dest) {
  Handle handle = part.open_file(file.index);
  fs::create_directories(dest.parent_path());
  std::ofstream out(dest, std::ios::binary);
  if (!out) fail("cannot write '" + dest.string() + "'");
  std::vector<uint8_t> buffer(1u << 20);
  for (;;) {
    const int64_t n = nod_read(handle.get(), buffer.data(), buffer.size());
    if (n < 0) fail("read failed for '" + file.path + "': " + nod_error());
    if (n == 0) break;
    out.write(reinterpret_cast<const char*>(buffer.data()), n);
    if (!out) fail("write failed for '" + dest.string() + "'");
  }
}

bool matches_single(const std::string& path, const std::string& single) {
  if (path == single) return true;
  const std::string prefixed = "files/" + single;
  if (path == prefixed) return true;
  return path.compare(0, single.size() + 1, single + "/") == 0;
}

}  // namespace

CLI::App* make_extract_cmd(CLI::App& parent, ExtractOptions& opts) {
  CLI::App* cmd = parent.add_subcommand("extract", "Extract files from a disc image");
  cmd->add_option("-i,--input", opts.input, "Input disc image")
      ->required()
      ->check(CLI::ExistingFile);
  cmd->add_option("-o,--output", opts.output_dir, "Output directory");
  cmd->add_option("-p,--partition", opts.partition, "Partition: DATA|UPDATE|CHANNEL|ALL")
      ->check(CLI::IsMember({"DATA", "UPDATE", "CHANNEL", "ALL"}));
  cmd->add_option("-s,--single", opts.single, "Extract a single file or directory path");
  cmd->add_flag("-l,--list", opts.list_only, "List files only, do not extract");
  cmd->add_flag("-g,--gameonly", opts.gameonly, "DATA partition only");
  cmd->add_flag("-q,--quiet", opts.quiet, "Suppress progress output");
  return cmd;
}

int run_extract(const ExtractOptions& opts) {
  if (!opts.list_only && opts.output_dir.empty()) {
    fail("--output is required unless --list is used");
  }

  Disc disc(opts.input);

  std::vector<uint32_t> wanted;
  if (opts.gameonly) {
    wanted = {NOD_PARTITION_KIND_DATA};
  } else if (opts.partition == "ALL") {
    wanted = {NOD_PARTITION_KIND_DATA, NOD_PARTITION_KIND_UPDATE, NOD_PARTITION_KIND_CHANNEL};
  } else if (opts.partition == "UPDATE") {
    wanted = {NOD_PARTITION_KIND_UPDATE};
  } else if (opts.partition == "CHANNEL") {
    wanted = {NOD_PARTITION_KIND_CHANNEL};
  } else {
    wanted = {NOD_PARTITION_KIND_DATA};
  }

  const std::vector<PartitionEntry> parts = disc.partitions();
  const bool multiple = parts.size() > 1;
  size_t extracted = 0;

  for (const PartitionEntry& entry : parts) {
    bool selected = false;
    for (uint32_t kind : wanted) selected = selected || (entry.kind == kind);
    if (!selected) continue;

    Partition part = disc.open_partition(entry.index);
    const FstTable fst = part.fst();

    if (opts.list_only) {
      for (const FstFile& file : fst.files) {
        if (!opts.single.empty() && !matches_single(file.path, opts.single)) continue;
        std::printf("%10u  %s\n", file.size, file.path.c_str());
      }
      continue;
    }

    const fs::path root = multiple ? fs::path(opts.output_dir) / std::to_string(entry.index)
                                   : fs::path(opts.output_dir);

    if (opts.single.empty()) {
      write_sys_blobs(root, part.blobs());
    }

    for (const FstFile& file : fst.files) {
      if (!opts.single.empty() && !matches_single(file.path, opts.single)) continue;
      extract_file(part, file, root / "files" / file.path);
      ++extracted;
      if (!opts.quiet) std::printf("%s\n", file.path.c_str());
    }
  }

  if (!opts.list_only && !opts.quiet) {
    std::printf("Extracted %zu file(s) to %s\n", extracted, opts.output_dir.c_str());
  }
  return 0;
}

void extract_data_partition(const std::string& input, const std::string& output_dir,
                            bool quiet) {
  Disc disc(input);
  const fs::path root(output_dir);

  for (const PartitionEntry& entry : disc.partitions()) {
    if (entry.kind != NOD_PARTITION_KIND_DATA) continue;

    Partition part = disc.open_partition(entry.index);
    write_sys_blobs(root, part.blobs());

    const FstTable fst = part.fst();
    for (const FstFile& file : fst.files) {
      extract_file(part, file, root / "files" / file.path);
      if (!quiet) std::printf("%s\n", file.path.c_str());
    }
    return;
  }
  fail("no DATA partition found in '" + input + "'");
}

}  // namespace nintool
