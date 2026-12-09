#pragma once

#include <CLI11.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace nintool {

struct ConvertOptions {
  std::string input;
  std::string output;
  // Positional forms of the two above, accepted for nodtool compatibility.
  std::string input_arg;
  std::string output_arg;
  // Empty means "infer from the output extension", like nodtool does.
  std::string format;
  // Empty means "leave the format default". Accepts "name" or "name:level".
  std::string compression;
  int level = 0;
  uint32_t block = 0;  // 0 selects the format default
  bool scrub = false;
  bool decrypt = false;
  bool encrypt = false;
};

struct VerifyOptions {
  std::string input;
  std::string algorithm = "all";
  std::vector<std::string> redump;
};

struct ExtractOptions {
  std::string input;
  std::string output_dir;
  std::string partition = "DATA";
  std::string single;
  bool list_only = false;
  bool gameonly = false;
  bool quiet = false;
};

struct InfoOptions {
  std::string input;
  bool json = false;
  bool show_block_size = false;
  bool show_compression = false;
  bool show_level = false;
};

struct ListOptions {
  std::vector<std::string> inputs;
};

struct GenOptions {
  std::string input_dir;
  std::string output;
};

CLI::App* make_convert_cmd(CLI::App& parent, ConvertOptions& opts);
CLI::App* make_verify_cmd(CLI::App& parent, VerifyOptions& opts);
CLI::App* make_extract_cmd(CLI::App& parent, ExtractOptions& opts);
CLI::App* make_info_cmd(CLI::App& parent, InfoOptions& opts);
CLI::App* make_list_cmd(CLI::App& parent, ListOptions& opts);
CLI::App* make_gen_cmd(CLI::App& parent, GenOptions& opts);

int run_convert(const ConvertOptions& opts);
int run_verify(const VerifyOptions& opts);
int run_extract(const ExtractOptions& opts);
int run_info(const InfoOptions& opts);
int run_list(const ListOptions& opts);
int run_gen(const GenOptions& opts);

}  // namespace nintool
