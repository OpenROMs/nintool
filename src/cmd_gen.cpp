#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#include "nintool/cli.h"
#include "nintool/common.h"
#include "nintool/disc.h"

namespace fs = std::filesystem;

namespace nintool {
namespace {

constexpr uint64_t kBootSize = 0x440;
constexpr uint64_t kBi2Size = 0x2000;
constexpr uint64_t kApploaderOffset = 0x2440;
constexpr uint32_t kFileAlignment = 0x20;
constexpr uint64_t kDataAlignment = 0x8000;

struct Node {
  std::string name;
  bool is_dir = false;
  uint64_t size = 0;
  uint64_t offset = 0;
  uint32_t index = 0;
  uint32_t end_index = 0;
  fs::path source;
  std::vector<Node> children;
};

std::vector<uint8_t> read_all(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) fail("cannot read '" + path.string() + "'");
  in.seekg(0, std::ios::end);
  const std::streamoff size = in.tellg();
  in.seekg(0, std::ios::beg);
  std::vector<uint8_t> data(static_cast<size_t>(size));
  if (size > 0) in.read(reinterpret_cast<char*>(data.data()), size);
  if (!in) fail("cannot read '" + path.string() + "'");
  return data;
}

Node scan(const fs::path& dir, const std::string& name) {
  Node node;
  node.name = name;
  node.is_dir = true;
  node.source = dir;

  std::vector<fs::directory_entry> entries;
  for (const auto& entry : fs::directory_iterator(dir)) entries.push_back(entry);
  std::sort(entries.begin(), entries.end(), [](const fs::directory_entry& a, const fs::directory_entry& b) {
    return a.path().filename().string() < b.path().filename().string();
  });

  // GameCube FSTs list files before subdirectories at each level.
  for (int pass = 0; pass < 2; ++pass) {
    for (const auto& entry : entries) {
      const bool is_dir = entry.is_directory();
      if ((pass == 0) == is_dir) continue;
      const std::string child_name = entry.path().filename().string();
      if (is_dir) {
        node.children.push_back(scan(entry.path(), child_name));
      } else {
        Node file;
        file.name = child_name;
        file.is_dir = false;
        file.size = entry.file_size();
        file.source = entry.path();
        node.children.push_back(std::move(file));
      }
    }
  }
  return node;
}

void assign_indices(Node& node, uint32_t& next) {
  node.index = next++;
  for (Node& child : node.children) assign_indices(child, next);
  node.end_index = next;
}

void assign_offsets(Node& node, uint64_t& cursor) {
  for (Node& child : node.children) {
    if (child.is_dir) {
      assign_offsets(child, cursor);
    } else {
      cursor = align_up(cursor, kFileAlignment);
      child.offset = cursor;
      cursor += child.size;
    }
  }
}

void serialise_fst(const Node& node, uint32_t parent_index, std::vector<uint8_t>& entries,
                   std::string& strings, std::vector<uint8_t>& out) {
  const uint32_t name_offset = static_cast<uint32_t>(strings.size());
  strings.append(node.name);
  strings.push_back('\0');

  uint32_t type_name = name_offset << 8;
  uint32_t field_a = 0;
  uint32_t field_b = 0;
  if (node.is_dir) {
    type_name |= 1u;
    field_a = parent_index;
    field_b = node.end_index;
  } else {
    field_a = static_cast<uint32_t>(node.offset);
    field_b = static_cast<uint32_t>(node.size);
  }

  const size_t base = static_cast<size_t>(node.index) * 12;
  write_be32(entries.data() + base, type_name);
  write_be32(entries.data() + base + 4, field_a);
  write_be32(entries.data() + base + 8, field_b);

  for (const Node& child : node.children) serialise_fst(child, node.index, entries, strings, out);
  (void)out;
}

void write_at(std::FILE* f, uint64_t offset, const void* data, size_t len) {
  if (std::fseek(f, static_cast<long>(offset), SEEK_SET) != 0) fail("seek failed");
  if (len > 0 && std::fwrite(data, 1, len, f) != len) fail("write failed");
}

void write_files(std::FILE* f, const Node& node) {
  for (const Node& child : node.children) {
    if (child.is_dir) {
      write_files(f, child);
    } else {
      const std::vector<uint8_t> data = read_all(child.source);
      write_at(f, child.offset, data.data(), data.size());
    }
  }
}

}  // namespace

CLI::App* make_gen_cmd(CLI::App& parent, GenOptions& opts) {
  CLI::App* cmd = parent.add_subcommand("gen", "Build a GameCube ISO from an extracted directory");
  cmd->add_option("-i,--input", opts.input_dir, "Directory produced by 'nintool extract'")
      ->required()
      ->check(CLI::ExistingDirectory);
  cmd->add_option("-o,--output", opts.output, "Output ISO file")->required();
  return cmd;
}

void build_gamecube_iso(const std::string& input_dir, const std::string& output) {
  const fs::path root(input_dir);
  const fs::path sys = root / "sys";
  const fs::path files_dir = root / "files";

  if (!fs::is_directory(sys)) fail("'" + sys.string() + "' is missing; expected an extracted disc");
  if (!fs::is_directory(files_dir)) fail("'" + files_dir.string() + "' is missing; expected an extracted disc");

  std::vector<uint8_t> boot = read_all(sys / "boot.bin");
  if (boot.size() < kBootSize) fail("sys/boot.bin is too small");
  boot.resize(kBootSize);

  if (magic_eq(boot.data() + 0x18, kWiiMagic)) {
    fail("gen only supports GameCube images; Wii partition rebuilding is not implemented");
  }
  if (!magic_eq(boot.data() + 0x1C, kGcnMagic)) {
    fail("sys/boot.bin has no GameCube magic");
  }

  std::vector<uint8_t> bi2 = read_all(sys / "bi2.bin");
  bi2.resize(kBi2Size, 0);
  std::vector<uint8_t> apploader = read_all(sys / "apploader.bin");
  std::vector<uint8_t> dol = read_all(sys / "main.dol");

  Node tree = scan(files_dir, std::string());
  uint32_t next_index = 0;
  assign_indices(tree, next_index);

  const uint64_t dol_offset = align_up(kApploaderOffset + apploader.size(), kFileAlignment);
  const uint64_t fst_offset_guess = align_up(dol_offset + dol.size(), kFileAlignment);

  uint64_t cursor = align_up(fst_offset_guess, kDataAlignment);
  assign_offsets(tree, cursor);

  std::vector<uint8_t> entries(static_cast<size_t>(tree.end_index) * 12, 0);
  std::string strings;
  std::vector<uint8_t> scratch;
  serialise_fst(tree, 0, entries, strings, scratch);

  // No FST header: entry 0 is the root directory (YAGCD 13.4).
  const uint64_t fst_size = entries.size() + strings.size();
  std::vector<uint8_t> fst(static_cast<size_t>(fst_size), 0);
  std::memcpy(fst.data(), entries.data(), entries.size());
  std::memcpy(fst.data() + entries.size(), strings.data(), strings.size());

  write_be32(boot.data() + 0x420, static_cast<uint32_t>(dol_offset));
  write_be32(boot.data() + 0x424, static_cast<uint32_t>(fst_offset_guess));
  write_be32(boot.data() + 0x428, static_cast<uint32_t>(fst_size));
  write_be32(boot.data() + 0x42C, static_cast<uint32_t>(fst_size));

  std::FILE* f = std::fopen(output.c_str(), "wb");
  if (f == nullptr) fail("cannot create '" + output + "'");

  write_at(f, 0, boot.data(), boot.size());
  write_at(f, kBootSize, bi2.data(), bi2.size());
  write_at(f, kApploaderOffset, apploader.data(), apploader.size());
  write_at(f, dol_offset, dol.data(), dol.size());
  write_at(f, fst_offset_guess, fst.data(), fst.size());
  write_files(f, tree);

  if (std::fclose(f) != 0) fail("failed to finalise '" + output + "'");

  std::printf("Wrote %s (%s, %u FST entries)\n", output.c_str(),
              human_size(fs::file_size(output)).c_str(), tree.end_index);
}

int run_gen(const GenOptions& opts) {
  build_gamecube_iso(opts.input_dir, opts.output);
  return 0;
}

}  // namespace nintool
