#include <cstdio>
#include <iostream>
#include <string>

#include "nintool/cli.h"
#include "nintool/common.h"
#include "nintool/disc.h"

namespace nintool {
namespace {

const char* nod_format_name(NodFormat f) {
  switch (f) {
    case NOD_FORMAT_ISO: return "iso";
    case NOD_FORMAT_CISO: return "ciso";
    case NOD_FORMAT_GCZ: return "gcz";
    case NOD_FORMAT_NFS: return "nfs";
    case NOD_FORMAT_RVZ: return "rvz";
    case NOD_FORMAT_WBFS: return "wbfs";
    case NOD_FORMAT_WIA: return "wia";
    case NOD_FORMAT_TGC: return "tgc";
    default: return "unknown";
  }
}

const char* compression_name(NodCompressionKind k) {
  switch (k) {
    case NOD_COMPRESSION_KIND_NONE: return "none";
    case NOD_COMPRESSION_KIND_BZIP2: return "bzip2";
    case NOD_COMPRESSION_KIND_DEFLATE: return "deflate";
    case NOD_COMPRESSION_KIND_LZMA: return "lzma";
    case NOD_COMPRESSION_KIND_LZMA2: return "lzma2";
    case NOD_COMPRESSION_KIND_ZSTANDARD: return "zstd";
    default: return "unknown";
  }
}

const char* kind_name(uint32_t kind) {
  switch (kind) {
    case NOD_PARTITION_KIND_DATA: return "data";
    case NOD_PARTITION_KIND_UPDATE: return "update";
    case NOD_PARTITION_KIND_CHANNEL: return "channel";
    default: return "other";
  }
}

}  // namespace

CLI::App* make_info_cmd(CLI::App& parent, InfoOptions& opts) {
  CLI::App* cmd = parent.add_subcommand("info", "Display disc metadata");
  cmd->add_option("-i,--input", opts.input, "Input disc image")
      ->required()
      ->check(CLI::ExistingFile);
  cmd->add_flag("-j,--json", opts.json, "Output as JSON");
  cmd->add_flag("-b,--block-size", opts.show_block_size, "Print block size");
  cmd->add_flag("-c,--compression", opts.show_compression, "Print compression method");
  cmd->add_flag("-l,--level", opts.show_level, "Print compression level");
  return cmd;
}

int run_info(const InfoOptions& opts) {
  Disc disc(opts.input);
  const NodDiscHeader header = disc.header();
  const DiscMetaInfo meta = disc.meta();
  const std::vector<PartitionEntry> parts = disc.partitions();

  const std::string game_id = trim_fixed(header.game_id, sizeof(header.game_id));
  const std::string title = trim_fixed(header.game_title, sizeof(header.game_title));
  const char region_code = game_id.size() >= 4 ? game_id[3] : '?';
  const bool wii = magic_eq(header.wii_magic, kWiiMagic);

  if (opts.json) {
    std::cout << "{\n";
    std::cout << "  \"game_id\": \"" << json_escape(game_id) << "\",\n";
    std::cout << "  \"title\": \"" << json_escape(title) << "\",\n";
    std::cout << "  \"region\": \"" << region_name(region_code) << "\",\n";
    std::cout << "  \"region_code\": \"" << region_code << "\",\n";
    std::cout << "  \"platform\": \"" << (wii ? "wii" : "gamecube") << "\",\n";
    std::cout << "  \"disc_number\": " << static_cast<int>(header.disc_num) << ",\n";
    std::cout << "  \"disc_version\": " << static_cast<int>(header.disc_version) << ",\n";
    std::cout << "  \"format\": \"" << nod_format_name(meta.format) << "\",\n";
    std::cout << "  \"compression\": \"" << compression_name(meta.compression) << "\",\n";
    std::cout << "  \"compression_level\": " << meta.level << ",\n";
    std::cout << "  \"block_size\": " << meta.block_size << ",\n";
    std::cout << "  \"decrypted\": " << (meta.decrypted ? "true" : "false") << ",\n";
    std::cout << "  \"lossless\": " << (meta.lossless ? "true" : "false") << ",\n";
    std::cout << "  \"needs_hash_recovery\": " << (meta.needs_hash_recovery ? "true" : "false") << ",\n";
    std::cout << "  \"disc_size\": " << meta.disc_size << ",\n";
    std::cout << "  \"partitions\": [";
    for (size_t i = 0; i < parts.size(); ++i) {
      if (i != 0) std::cout << ", ";
      std::cout << "{\"index\": " << parts[i].index << ", \"kind\": \"" << kind_name(parts[i].kind)
                << "\", \"data_size\": " << parts[i].data_size << "}";
    }
    std::cout << "]\n}\n";
    return 0;
  }

  std::printf("Game ID     : %s\n", game_id.c_str());
  std::printf("Title       : %s\n", title.c_str());
  std::printf("Region      : %s (%c)\n", region_name(region_code), region_code);
  std::printf("Platform    : %s\n", wii ? "Wii" : "GameCube");
  std::printf("Disc number : %u\n", static_cast<unsigned>(header.disc_num));
  std::printf("Version     : %u\n", static_cast<unsigned>(header.disc_version));
  std::printf("Format      : %s%s\n", nod_format_name(meta.format), meta.lossless ? " (lossless)" : "");
  std::printf("Compression : %s\n", compression_name(meta.compression));
  if (meta.level != 0 || opts.show_level) std::printf("Level       : %d\n", meta.level);
  if (meta.block_size != 0 || opts.show_block_size) {
    std::printf("Block size  : %u bytes\n", meta.block_size);
  }
  std::printf("Size        : %s (%llu bytes)\n", human_size(meta.disc_size).c_str(),
              static_cast<unsigned long long>(meta.disc_size));
  std::printf("Decrypted   : %s\n", meta.decrypted ? "yes" : "no");
  std::printf("Partitions  : %zu\n", parts.size());
  for (const auto& p : parts) {
    std::printf("  [%u] %-8s %s\n", p.index, kind_name(p.kind), human_size(p.data_size).c_str());
  }
  return 0;
}

}  // namespace nintool
