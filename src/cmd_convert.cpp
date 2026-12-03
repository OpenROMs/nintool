#include <zlib.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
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

constexpr uint8_t kGczMagic[4] = {0x01, 0xC0, 0x0B, 0xB1};

void put_le32(uint8_t* p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
  p[2] = static_cast<uint8_t>(v >> 16);
  p[3] = static_cast<uint8_t>(v >> 24);
}

void put_le64(uint8_t* p, uint64_t v) {
  for (int i = 0; i < 8; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}

// Writes a GCZ image: 32-byte header, block offset map, per-block adler32 of
// the stored bytes, then deflate-compressed blocks (stored raw when deflate
// would grow them, flagged by bit 63 of the block offset).
void write_gcz(Disc& disc, const std::string& out_path, uint32_t block_size, int level) {
  if (block_size < 2048 || block_size % 2048 != 0) {
    fail("block size must be a multiple of 2048");
  }
  const uint64_t disc_size = disc.size();
  if (disc_size == 0) fail("disc reports size 0");
  const uint32_t block_count = static_cast<uint32_t>((disc_size + block_size - 1) / block_size);
  const uint64_t data_offset = 32ull + static_cast<uint64_t>(block_count) * 8ull +
                               static_cast<uint64_t>(block_count) * 4ull;

  std::FILE* f = std::fopen(out_path.c_str(), "wb");
  if (f == nullptr) fail("cannot create '" + out_path + "'");

  std::vector<uint8_t> placeholder(static_cast<size_t>(data_offset), 0);
  if (std::fwrite(placeholder.data(), 1, placeholder.size(), f) != placeholder.size()) {
    std::fclose(f);
    fail("write failed");
  }

  std::vector<uint64_t> block_map(block_count, 0);
  std::vector<uint32_t> block_hashes(block_count, 0);
  std::vector<uint8_t> raw(block_size, 0);
  std::vector<uint8_t> comp(compressBound(static_cast<uLong>(block_size)));

  const int zlevel = level <= 0 ? Z_DEFAULT_COMPRESSION : level;
  uint64_t data_pos = 0;

  disc.seek(0);
  for (uint32_t i = 0; i < block_count; ++i) {
    const uint64_t remaining = disc_size - static_cast<uint64_t>(i) * block_size;
    const size_t want = static_cast<size_t>(std::min<uint64_t>(block_size, remaining));
    std::fill(raw.begin(), raw.end(), 0);
    if (disc.read(raw.data(), want) != want) fail("short read from disc");

    uLongf comp_len = static_cast<uLongf>(comp.size());
    const int rc = compress2(comp.data(), &comp_len, raw.data(), static_cast<uLong>(block_size), zlevel);
    const bool store_compressed = (rc == Z_OK && comp_len < block_size);
    const uint8_t* payload = store_compressed ? comp.data() : raw.data();
    const size_t payload_len = store_compressed ? static_cast<size_t>(comp_len) : block_size;

    uLong adler = adler32(0L, Z_NULL, 0);
    adler = adler32(adler, payload, static_cast<uInt>(payload_len));

    block_map[i] = data_pos | (store_compressed ? 0ull : (1ull << 63));
    block_hashes[i] = static_cast<uint32_t>(adler);

    if (std::fseek(f, static_cast<long>(data_offset + data_pos), SEEK_SET) != 0) {
      std::fclose(f);
      fail("seek failed");
    }
    if (std::fwrite(payload, 1, payload_len, f) != payload_len) {
      std::fclose(f);
      fail("write failed");
    }
    data_pos += payload_len;
  }

  const bool wii = disc.is_wii();
  uint8_t header[32];
  std::memcpy(header, kGczMagic, 4);
  put_le32(header + 4, wii ? 1u : 0u);
  put_le64(header + 8, data_pos);
  put_le64(header + 16, disc_size);
  put_le32(header + 24, block_size);
  put_le32(header + 28, block_count);

  if (std::fseek(f, 0, SEEK_SET) != 0) {
    std::fclose(f);
    fail("seek failed");
  }
  std::fwrite(header, 1, sizeof(header), f);
  std::vector<uint8_t> entry(8);
  for (uint64_t v : block_map) {
    put_le64(entry.data(), v);
    std::fwrite(entry.data(), 1, 8, f);
  }
  for (uint32_t v : block_hashes) {
    put_le32(entry.data(), v);
    std::fwrite(entry.data(), 1, 4, f);
  }
  if (std::fclose(f) != 0) fail("failed to finalise '" + out_path + "'");
}

void write_iso(Disc& disc, const std::string& out_path) {
  std::FILE* f = std::fopen(out_path.c_str(), "wb");
  if (f == nullptr) fail("cannot create '" + out_path + "'");
  std::vector<uint8_t> buffer(4u << 20);
  disc.seek(0);
  for (;;) {
    const size_t n = disc.read(buffer.data(), buffer.size());
    if (n == 0) break;
    if (std::fwrite(buffer.data(), 1, n, f) != n) {
      std::fclose(f);
      fail("write failed");
    }
    if (n < buffer.size()) break;
  }
  std::fclose(f);
}

std::string shell_quote(const std::string& s) {
  std::string out = "'";
  for (char c : s) {
    if (c == '\'') {
      out += "'\\''";
    } else {
      out.push_back(c);
    }
  }
  out += "'";
  return out;
}

std::string find_nodtool() {
  if (const char* env = std::getenv("NINTOOL_NODTOOL"); env != nullptr && *env != '\0') {
    return env;
  }
  std::error_code ec;
  const fs::path self = fs::read_symlink("/proc/self/exe", ec);
  if (!ec) {
    const fs::path sibling = self.parent_path() / "nodtool";
    if (fs::exists(sibling, ec)) return sibling.string();
  }
  if (const char* path_env = std::getenv("PATH"); path_env != nullptr) {
    std::string paths(path_env);
    size_t start = 0;
    while (start <= paths.size()) {
      const size_t end = paths.find(':', start);
      const std::string dir = paths.substr(start, end == std::string::npos ? std::string::npos : end - start);
      if (!dir.empty()) {
        const fs::path candidate = fs::path(dir) / "nodtool";
        if (fs::exists(candidate, ec)) return candidate.string();
      }
      if (end == std::string::npos) break;
      start = end + 1;
    }
  }
  return {};
}

void convert_with_nodtool(const ConvertOptions& opts, const std::string& format) {
  const std::string nodtool = find_nodtool();
  if (nodtool.empty()) {
    fail("converting to " + format +
         " requires the 'nodtool' binary (nod-ffi has no writer). Build it with "
         "'cargo build --release -p nodtool' or set NINTOOL_NODTOOL=/path/to/nodtool");
  }

  std::string compression = opts.compression;
  if (compression == "none") compression.clear();
  if (!compression.empty() && opts.level > 0) {
    compression += ":" + std::to_string(opts.level);
  }

  std::string cmd = shell_quote(nodtool) + " convert";
  if (opts.scrub) cmd += " -s";
  if (opts.decrypt) cmd += " --decrypt";
  if (opts.encrypt) cmd += " --encrypt";
  if (!compression.empty()) cmd += " -c " + shell_quote(compression);
  cmd += " " + shell_quote(opts.input) + " " + shell_quote(opts.output);

  const int rc = std::system(cmd.c_str());
  if (rc != 0) fail("nodtool convert failed (exit " + std::to_string(rc) + ")");
}

}  // namespace

CLI::App* make_convert_cmd(CLI::App& parent, ConvertOptions& opts) {
  CLI::App* cmd = parent.add_subcommand("convert", "Convert between disc image formats");
  cmd->add_option("-i,--input", opts.input, "Input disc image (format auto-detected)")
      ->required()
      ->check(CLI::ExistingFile);
  cmd->add_option("-o,--output", opts.output, "Output disc image")->required();
  cmd->add_option("-f,--format", opts.format, "Output format: iso|gcz|wia|rvz")
      ->check(CLI::IsMember({"iso", "gcz", "wia", "rvz"}));
  cmd->add_option("-c,--compression", opts.compression, "Compression: none|zstd|bzip2|lzma|lzma2")
      ->check(CLI::IsMember({"none", "zstd", "bzip2", "lzma", "lzma2"}));
  cmd->add_option("-l,--level", opts.level, "Compression level");
  cmd->add_option("-b,--block", opts.block, "Block size in bytes");
  cmd->add_flag("-s,--scrub", opts.scrub, "Scrub junk data");
  cmd->add_flag("--decrypt", opts.decrypt, "Force decryption of Wii partitions");
  cmd->add_flag("--encrypt", opts.encrypt, "Force encryption of Wii partitions");
  return cmd;
}

int run_convert(const ConvertOptions& opts) {
  const std::optional<Format> format = parse_format(opts.format);
  if (!format) fail("unknown output format '" + opts.format + "'");
  if (opts.decrypt && opts.encrypt) fail("--decrypt and --encrypt are mutually exclusive");

  const NodPartitionEncryption encryption = opts.decrypt
                                                ? NOD_PARTITION_ENCRYPTION_FORCE_DECRYPTED
                                                : (opts.encrypt ? NOD_PARTITION_ENCRYPTION_FORCE_ENCRYPTED
                                                                : NOD_PARTITION_ENCRYPTION_ORIGINAL);
  Disc disc(opts.input, encryption);

  if (opts.scrub && (*format == Format::Iso || *format == Format::Gcz)) {
    std::fprintf(stderr, "nintool: warning: --scrub is not applied to %s output\n",
                 format_name(*format));
  }

  switch (*format) {
    case Format::Iso:
      write_iso(disc, opts.output);
      break;
    case Format::Gcz:
      write_gcz(disc, opts.output, opts.block, opts.level);
      break;
    case Format::Wia:
    case Format::Rvz:
      convert_with_nodtool(opts, format_name(*format));
      break;
    default:
      fail("unsupported output format");
  }

  const uint64_t size = fs::file_size(opts.output);
  std::printf("Wrote %s (%s)\n", opts.output.c_str(), human_size(size).c_str());
  return 0;
}

}  // namespace nintool
