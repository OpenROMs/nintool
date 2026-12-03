#include <cstdio>

#include "nintool/cli.h"
#include "nintool/common.h"
#include "nintool/disc.h"

namespace nintool {

CLI::App* make_list_cmd(CLI::App& parent, ListOptions& opts) {
  CLI::App* cmd = parent.add_subcommand("list", "List FST files with size and offset");
  cmd->add_option("-i,--input", opts.inputs, "Input disc image(s)")
      ->required()
      ->check(CLI::ExistingFile);
  return cmd;
}

int run_list(const ListOptions& opts) {
  int status = 0;
  for (const std::string& path : opts.inputs) {
    try {
      Disc disc(path);
      const NodDiscHeader header = disc.header();
      const std::string game_id = trim_fixed(header.game_id, sizeof(header.game_id));
      const std::string title = trim_fixed(header.game_title, sizeof(header.game_title));

      std::printf("%s  (%s)  %s\n", path.c_str(), game_id.c_str(), title.c_str());

      for (const PartitionEntry& entry : disc.partitions()) {
        Partition part = disc.open_partition(entry.index);
        const FstTable fst = part.fst();
        std::printf("  partition %u (%s), %zu files\n", entry.index, entry.kind == NOD_PARTITION_KIND_DATA
                                                                     ? "data"
                                                                     : (entry.kind == NOD_PARTITION_KIND_UPDATE ? "update" : "other"),
                    fst.files.size());
        for (const FstFile& file : fst.files) {
          std::printf("    %08x  %10u  %s\n", file.offset, file.size, file.path.c_str());
        }
      }
    } catch (const Error& e) {
      std::fprintf(stderr, "nintool: error: %s: %s\n", path.c_str(), e.what());
      status = 1;
    }
  }
  return status;
}

}  // namespace nintool
