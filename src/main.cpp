#include <CLI11.hpp>

#include <cstdio>
#include <exception>
#include <iostream>

#include "nintool/cli.h"
#include "nintool/common.h"

int main(int argc, char** argv) {
  CLI::App app{"nintool - GameCube/Wii disc image toolkit", "nintool"};
  app.set_version_flag("-V,--version", "nintool 1.1.0");
  app.require_subcommand(0, 1);

  nintool::ConvertOptions convert;
  nintool::VerifyOptions verify;
  nintool::ExtractOptions extract;
  nintool::InfoOptions info;
  nintool::ListOptions list;
  nintool::GenOptions gen;
  nintool::DolPatchOptions dolpatch;
  nintool::SkeletonizeOptions skeletonize;
  nintool::GetTitlesOptions gettitles;
  nintool::DiffOptions diff;

  CLI::App* c_convert = nintool::make_convert_cmd(app, convert);
  CLI::App* c_verify = nintool::make_verify_cmd(app, verify);
  CLI::App* c_extract = nintool::make_extract_cmd(app, extract);
  CLI::App* c_info = nintool::make_info_cmd(app, info);
  CLI::App* c_list = nintool::make_list_cmd(app, list);
  CLI::App* c_gen = nintool::make_gen_cmd(app, gen);
  CLI::App* c_dolpatch = nintool::make_dolpatch_cmd(app, dolpatch);
  CLI::App* c_skeletonize = nintool::make_skeletonize_cmd(app, skeletonize);
  CLI::App* c_gettitles = nintool::make_gettitles_cmd(app, gettitles);
  CLI::App* c_diff = nintool::make_diff_cmd(app, diff);

  app.footer(
      "Formats: ISO, GCZ, WIA, RVZ, WBFS, CISO, NFS, TGC (input auto-detected).\n"
      "Read engine: nod (Rust) via its C FFI. GPL-2.0-or-later.");

  try {
    app.parse(argc, argv);
  } catch (const CLI::ParseError& e) {
    const int rc = app.exit(e);
    return rc == 0 ? 0 : 2;
  }

  if (app.get_subcommands().empty()) {
    std::cout << app.help();
    return 2;
  }

  try {
    if (c_convert->parsed()) return nintool::run_convert(convert);
    if (c_verify->parsed()) return nintool::run_verify(verify);
    if (c_extract->parsed()) return nintool::run_extract(extract);
    if (c_info->parsed()) return nintool::run_info(info);
    if (c_list->parsed()) return nintool::run_list(list);
    if (c_gen->parsed()) return nintool::run_gen(gen);
    if (c_dolpatch->parsed()) return nintool::run_dolpatch(dolpatch);
    if (c_skeletonize->parsed()) return nintool::run_skeletonize(skeletonize);
    if (c_gettitles->parsed()) return nintool::run_gettitles(gettitles);
    if (c_diff->parsed()) return nintool::run_diff(diff);
  } catch (const nintool::Error& e) {
    std::fprintf(stderr, "nintool: error: %s\n", e.what());
    return 1;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "nintool: error: %s\n", e.what());
    return 1;
  }

  std::cout << app.help();
  return 2;
}
