#include <cstdio>
#include <cstring>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "nintool/cli.h"
#include "nintool/common.h"
#include "nintool/disc.h"
#include "nintool/hash.h"

namespace nintool {
namespace {

const char* kind_name(uint32_t kind) {
  switch (kind) {
    case NOD_PARTITION_KIND_DATA: return "data";
    case NOD_PARTITION_KIND_UPDATE: return "update";
    case NOD_PARTITION_KIND_CHANNEL: return "channel";
    default: return "other";
  }
}

std::string hash_file(Partition& part, const FstFile& file) {
  Handle handle = part.open_file(file.index);
  Crc32 crc;
  std::vector<uint8_t> buffer(1u << 20);
  for (;;) {
    const int64_t n = nod_read(handle.get(), buffer.data(), buffer.size());
    if (n < 0) fail("read failed for '" + file.path + "': " + nod_error());
    if (n == 0) break;
    crc.update(buffer.data(), static_cast<size_t>(n));
  }
  return to_hex32(crc.value());
}

std::string hash_bytes(const std::vector<uint8_t>& data) {
  Crc32 crc;
  crc.update(data.data(), data.size());
  return to_hex32(crc.value());
}

// System blobs live outside the FST, so compare them separately by name.
std::map<std::string, std::vector<uint8_t>> system_blobs(Partition& part) {
  const PartitionBlobs blobs = part.blobs();
  std::map<std::string, std::vector<uint8_t>> out;
  auto add = [&](const char* name, const std::vector<uint8_t>& data) {
    if (!data.empty()) out[name] = data;
  };
  add("sys/boot.bin", blobs.boot);
  add("sys/bi2.bin", blobs.bi2);
  add("sys/apploader.bin", blobs.apploader);
  add("sys/main.dol", blobs.dol);
  add("sys/fst.bin", blobs.fst);
  add("sys/ticket.bin", blobs.ticket);
  add("sys/tmd.bin", blobs.tmd);
  add("sys/cert.bin", blobs.cert_chain);
  add("sys/h3.bin", blobs.h3_table);
  return out;
}

bool files_equal(Partition& a, const FstFile& fa, Partition& b, const FstFile& fb) {
  if (fa.size != fb.size) return false;
  Handle ha = a.open_file(fa.index);
  Handle hb = b.open_file(fb.index);
  std::vector<uint8_t> ba(1u << 20);
  std::vector<uint8_t> bb(1u << 20);
  for (;;) {
    const size_t na = read_exact(ha.get(), ba.data(), ba.size());
    const size_t nb = read_exact(hb.get(), bb.data(), bb.size());
    if (na != nb) return false;
    if (na == 0) return true;
    if (std::memcmp(ba.data(), bb.data(), na) != 0) return false;
    if (na < ba.size()) return true;
  }
}

struct PartDiff {
  std::string kind;
  std::vector<std::string> added;
  std::vector<std::string> removed;
  std::vector<std::string> changed;
};

void print_list(const char* kind, const char* label, const std::vector<std::string>& items) {
  for (const std::string& path : items) {
    std::printf("  [%s] %-8s %s\n", kind, label, path.c_str());
  }
}

}  // namespace

CLI::App* make_diff_cmd(CLI::App& parent, DiffOptions& opts) {
  CLI::App* cmd = parent.add_subcommand("diff", "Compare two disc images by FST file");
  cmd->add_option("image1", opts.image1, "First disc image")->required()->check(CLI::ExistingFile);
  cmd->add_option("image2", opts.image2, "Second disc image")->required()->check(CLI::ExistingFile);
  cmd->add_flag("--fast", opts.fast, "Compare size and CRC32 instead of every byte");
  cmd->add_flag("-j,--json", opts.json, "Output as JSON");
  return cmd;
}

int run_diff(const DiffOptions& opts) {
  Disc disc1(opts.image1);
  Disc disc2(opts.image2);

  std::map<uint32_t, uint32_t> index1;
  std::map<uint32_t, uint32_t> index2;
  for (const PartitionEntry& entry : disc1.partitions()) index1[entry.kind] = entry.index;
  for (const PartitionEntry& entry : disc2.partitions()) index2[entry.kind] = entry.index;

  std::set<uint32_t> kinds;
  for (const auto& kv : index1) kinds.insert(kv.first);
  for (const auto& kv : index2) kinds.insert(kv.first);

  std::vector<PartDiff> diffs;
  size_t total_added = 0;
  size_t total_removed = 0;
  size_t total_changed = 0;

  for (uint32_t kind : kinds) {
    const auto it1 = index1.find(kind);
    const auto it2 = index2.find(kind);

    std::optional<Partition> part1;
    std::optional<Partition> part2;
    std::map<std::string, FstFile> files1;
    std::map<std::string, FstFile> files2;

    if (it1 != index1.end()) {
      part1.emplace(disc1.open_partition(it1->second));
      for (const FstFile& file : part1->fst().files) files1[file.path] = file;
    }
    if (it2 != index2.end()) {
      part2.emplace(disc2.open_partition(it2->second));
      for (const FstFile& file : part2->fst().files) files2[file.path] = file;
    }

    PartDiff diff;
    diff.kind = kind_name(kind);

    for (const auto& kv : files1) {
      if (files2.find(kv.first) == files2.end()) diff.removed.push_back(kv.first);
    }
    for (const auto& kv : files2) {
      if (files1.find(kv.first) == files1.end()) diff.added.push_back(kv.first);
    }
    for (const auto& kv : files1) {
      const auto other = files2.find(kv.first);
      if (other == files2.end()) continue;
      bool differs = false;
      if (opts.fast) {
        differs = kv.second.size != other->second.size ||
                  hash_file(*part1, kv.second) != hash_file(*part2, other->second);
      } else {
        differs = !files_equal(*part1, kv.second, *part2, other->second);
      }
      if (differs) diff.changed.push_back(kv.first);
    }

    if (part1.has_value() && part2.has_value()) {
      const auto blobs1 = system_blobs(*part1);
      const auto blobs2 = system_blobs(*part2);
      std::set<std::string> names;
      for (const auto& kv : blobs1) names.insert(kv.first);
      for (const auto& kv : blobs2) names.insert(kv.first);
      for (const std::string& name : names) {
        const auto b1 = blobs1.find(name);
        const auto b2 = blobs2.find(name);
        if (b1 == blobs1.end()) {
          diff.added.push_back(name);
          continue;
        }
        if (b2 == blobs2.end()) {
          diff.removed.push_back(name);
          continue;
        }
        bool differs = false;
        if (opts.fast) {
          differs = b1->second.size() != b2->second.size() ||
                    hash_bytes(b1->second) != hash_bytes(b2->second);
        } else {
          differs = b1->second != b2->second;
        }
        if (differs) diff.changed.push_back(name);
      }
    }

    total_added += diff.added.size();
    total_removed += diff.removed.size();
    total_changed += diff.changed.size();
    if (!diff.added.empty() || !diff.removed.empty() || !diff.changed.empty()) {
      diffs.push_back(std::move(diff));
    }
  }

  const size_t total = total_added + total_removed + total_changed;

  if (opts.json) {
    std::cout << "{\n";
    std::cout << "  \"image1\": \"" << json_escape(opts.image1) << "\",\n";
    std::cout << "  \"image2\": \"" << json_escape(opts.image2) << "\",\n";
    std::cout << "  \"partitions\": [";
    for (size_t i = 0; i < diffs.size(); ++i) {
      if (i != 0) std::cout << ", ";
      std::cout << "{\"kind\": \"" << diffs[i].kind << "\", \"added\": [";
      for (size_t j = 0; j < diffs[i].added.size(); ++j) {
        if (j != 0) std::cout << ", ";
        std::cout << "\"" << json_escape(diffs[i].added[j]) << "\"";
      }
      std::cout << "], \"removed\": [";
      for (size_t j = 0; j < diffs[i].removed.size(); ++j) {
        if (j != 0) std::cout << ", ";
        std::cout << "\"" << json_escape(diffs[i].removed[j]) << "\"";
      }
      std::cout << "], \"changed\": [";
      for (size_t j = 0; j < diffs[i].changed.size(); ++j) {
        if (j != 0) std::cout << ", ";
        std::cout << "\"" << json_escape(diffs[i].changed[j]) << "\"";
      }
      std::cout << "]}";
    }
    std::cout << "],\n";
    std::cout << "  \"summary\": {\"added\": " << total_added << ", \"removed\": " << total_removed
              << ", \"changed\": " << total_changed << "}\n";
    std::cout << "}\n";
    return total == 0 ? 0 : 1;
  }

  std::printf("Comparing %s and %s\n", opts.image1.c_str(), opts.image2.c_str());
  for (const PartDiff& diff : diffs) {
    print_list(diff.kind.c_str(), "added:", diff.added);
    print_list(diff.kind.c_str(), "removed:", diff.removed);
    print_list(diff.kind.c_str(), "changed:", diff.changed);
  }
  if (total == 0) {
    std::printf("Differences: none\n");
  } else {
    std::printf("Differences: %zu added, %zu removed, %zu changed\n", total_added,
                total_removed, total_changed);
  }
  return total == 0 ? 0 : 1;
}

}  // namespace nintool
