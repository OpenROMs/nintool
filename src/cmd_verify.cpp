#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "nintool/cli.h"
#include "nintool/common.h"
#include "nintool/disc.h"
#include "nintool/hash.h"

namespace nintool {
namespace {

bool wants(const std::string& algo, const char* name) {
  return algo == "all" || algo == name;
}

// Very small DAT lookup: finds a line containing the given hash and returns its
// `name` attribute. Sufficient for Redump-style DATs without a full XML parser.
std::string dat_lookup(const std::vector<std::string>& dats, const std::vector<std::string>& hashes) {
  for (const std::string& path : dats) {
    std::ifstream in(path);
    if (!in) continue;
    std::string line;
    while (std::getline(in, line)) {
      bool match = false;
      for (const std::string& h : hashes) {
        if (!h.empty() && line.find(h) != std::string::npos) {
          match = true;
          break;
        }
      }
      if (!match) continue;
      const size_t name_pos = line.find("name");
      if (name_pos == std::string::npos) continue;
      const size_t open = line.find('"', name_pos);
      if (open == std::string::npos) continue;
      const size_t close = line.find('"', open + 1);
      if (close == std::string::npos) continue;
      return line.substr(open + 1, close - open - 1);
    }
  }
  return {};
}

}  // namespace

CLI::App* make_verify_cmd(CLI::App& parent, VerifyOptions& opts) {
  CLI::App* cmd = parent.add_subcommand("verify", "Verify a disc image and compute hashes");
  cmd->add_option("-i,--input", opts.input, "Input disc image")
      ->required()
      ->check(CLI::ExistingFile);
  cmd->add_option("-a,--algorithm", opts.algorithm, "Hash algorithm")
      ->check(CLI::IsMember({"crc32", "md5", "sha1", "rchash", "all"}));
  cmd->add_option("--redump", opts.redump, "Redump DAT file(s) for name lookup")
      ->check(CLI::ExistingFile);
  return cmd;
}

int run_verify(const VerifyOptions& opts) {
  const bool do_crc = wants(opts.algorithm, "crc32");
  const bool do_md5 = wants(opts.algorithm, "md5");
  const bool do_sha1 = wants(opts.algorithm, "sha1");
  const bool do_rc = wants(opts.algorithm, "rchash");

  Disc disc(opts.input);
  const DiscMetaInfo meta = disc.meta();

  Crc32 crc;
  Md5 md5;
  Sha1 sha1;

  std::vector<uint8_t> buffer(4u << 20);
  disc.seek(0);
  uint64_t total = 0;
  for (;;) {
    const size_t n = disc.read(buffer.data(), buffer.size());
    if (n == 0) break;
    if (do_crc) crc.update(buffer.data(), n);
    if (do_md5) md5.update(buffer.data(), n);
    if (do_sha1) sha1.update(buffer.data(), n);
    total += n;
    if (n < buffer.size()) break;
  }

  std::vector<std::string> problems;
  if (total != meta.disc_size && meta.disc_size != 0) {
    problems.push_back("read " + std::to_string(total) + " bytes, expected " +
                       std::to_string(meta.disc_size));
  }

  std::string crc_hex;
  if (do_crc) {
    const uint32_t value = crc.value();
    crc_hex = to_hex32(value);
    std::printf("CRC32: %s\n", crc_hex.c_str());
    if (meta.has_crc32 && meta.crc32 != value) {
      problems.push_back("CRC32 mismatch: stored " + to_hex32(meta.crc32) + ", computed " + crc_hex);
    }
  }

  std::string md5_hex;
  if (do_md5) {
    const auto value = md5.value();
    md5_hex = to_hex(value);
    std::printf("MD5:   %s\n", md5_hex.c_str());
    if (meta.has_md5 && meta.md5 != value) {
      problems.push_back("MD5 mismatch: stored " + to_hex(meta.md5) + ", computed " + md5_hex);
    }
  }

  std::string sha1_hex;
  if (do_sha1) {
    const auto value = sha1.value();
    sha1_hex = to_hex(value);
    std::printf("SHA1:  %s\n", sha1_hex.c_str());
    if (meta.has_sha1 && meta.sha1 != value) {
      problems.push_back("SHA1 mismatch: stored " + to_hex(meta.sha1) + ", computed " + sha1_hex);
    }
  }

  if (do_rc) {
    std::string value;
    std::string why;
    if (rc_hash(disc, value, why)) {
      std::printf("rcHash: %s\n", value.c_str());
    } else {
      std::printf("rcHash: not yet implemented (%s)\n", why.c_str());
    }
  }

  if (!opts.redump.empty()) {
    const std::string name = dat_lookup(opts.redump, {md5_hex, sha1_hex, crc_hex});
    if (!name.empty()) std::printf("DAT:   %s\n", name.c_str());
  }

  std::printf("Problems Found: %s\n", problems.empty() ? "none" : "");
  for (const std::string& p : problems) std::printf("  - %s\n", p.c_str());
  return problems.empty() ? 0 : 1;
}

}  // namespace nintool
