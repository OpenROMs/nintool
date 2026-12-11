#include <zlib.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "nintool/cli.h"
#include "nintool/common.h"
#include "nintool/disc.h"
#include "nintool/io_wia.h"

namespace fs = std::filesystem;

namespace nintool {
namespace {

constexpr uint8_t kGczMagic[4] = {0x01, 0xC0, 0x0B, 0xB1};

std::string lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// Mirrors nodtool's own extension sniffing so `convert in out.rvz` behaves the
// same in both tools.
std::optional<Format> format_from_path(const std::string& path) {
  const std::string ext = lower(fs::path(path).extension().string());
  if (ext == ".iso" || ext == ".gcm") return Format::Iso;
  if (ext == ".gcz") return Format::Gcz;
  if (ext == ".wia") return Format::Wia;
  if (ext == ".rvz") return Format::Rvz;
  return std::nullopt;
}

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

// Canonical compression name plus level, parsed from nodtool's "name[:level]".
struct CompressionSpec {
  std::string name;
  int level = 0;
  bool explicit_level = false;
};

CompressionSpec parse_compression(const std::string& value) {
  CompressionSpec spec;
  const size_t sep = value.find_first_of(":.");
  const std::string raw_name = lower(value.substr(0, sep));
  if (sep != std::string::npos) {
    const std::string level_str = value.substr(sep + 1);
    size_t consumed = 0;
    try {
      spec.level = std::stoi(level_str, &consumed);
    } catch (const std::exception&) {
      consumed = 0;
    }
    if (consumed != level_str.size()) {
      fail("invalid compression level in '" + value + "'");
    }
    spec.explicit_level = true;
  }

  // Accept nodtool's aliases so the two CLIs stay interchangeable.
  if (raw_name.empty() || raw_name == "none") {
    spec.name = "none";
  } else if (raw_name == "bz2" || raw_name == "bzip2") {
    spec.name = "bzip2";
  } else if (raw_name == "deflate" || raw_name == "gz" || raw_name == "gzip") {
    spec.name = "deflate";
  } else if (raw_name == "lzma") {
    spec.name = "lzma";
  } else if (raw_name == "lzma2" || raw_name == "xz") {
    spec.name = "lzma2";
  } else if (raw_name == "zst" || raw_name == "zstd" || raw_name == "zstandard") {
    spec.name = "zstd";
  } else {
    fail("unknown compression '" + value + "' (expected none, zstd, bzip2, lzma, lzma2 or deflate)");
  }
  return spec;
}

// GCZ stores deflate blocks, so only the level matters for the native writer.
int compression_level(const ConvertOptions& opts) {
  if (opts.compression.empty()) return opts.level;
  const CompressionSpec spec = parse_compression(opts.compression);
  if (spec.name == "none") return 0;
  return spec.explicit_level ? spec.level : opts.level;
}

struct ResolvedCompression {
  WiaCompression kind = WiaCompression::Zstd;
  int level = 5;
  const char* name = "zstd";
};

ResolvedCompression resolve_compression(const std::string& value, int level_override,
                                        bool rvz) {
  const std::string name = value.empty() ? (rvz ? "zstd" : "lzma") : parse_compression(value).name;
  const int explicit_level = value.empty() ? level_override : parse_compression(value).level;
  const bool has_level = !value.empty() ? parse_compression(value).explicit_level : level_override > 0;

  ResolvedCompression out;
  if (name == "none") {
    out.kind = WiaCompression::None;
    out.level = 0;
    out.name = "none";
    return out;
  }
  if (name == "deflate") {
    fail("deflate is only supported for GCZ output; use zstd, bzip2, lzma or lzma2");
  }
  if (name == "bzip2") {
    out.kind = WiaCompression::Bzip2;
    out.level = has_level ? explicit_level : 9;
    out.name = "bzip2";
    if (out.level < 1 || out.level > 9) fail("bzip2 level must be between 1 and 9");
    return out;
  }
  if (name == "lzma") {
    out.kind = WiaCompression::Lzma;
    out.level = has_level ? explicit_level : 6;
    out.name = "lzma";
  } else if (name == "lzma2") {
    out.kind = WiaCompression::Lzma2;
    out.level = has_level ? explicit_level : 6;
    out.name = "lzma2";
  } else {
    out.kind = WiaCompression::Zstd;
    out.level = has_level ? explicit_level : 5;
    out.name = "zstd";
    if (out.level < -22 || out.level > 22) {
      fail("zstd level must be between -22 and 22");
    }
    return out;
  }
  if (out.level < 0 || out.level > 9) fail(std::string(out.name) + " level must be between 0 and 9");
  return out;
}

uint32_t resolve_block_size(const ConvertOptions& opts, bool rvz) {
  uint32_t block = opts.block;
  if (block == 0) block = rvz ? 0x20000u : 0x200000u;
  if (rvz) {
    if (block < 0x8000 || (block & (block - 1)) != 0) {
      fail("RVZ block size must be a power of two of at least 32768 bytes");
    }
  } else if (block < 0x200000 || block % 0x200000 != 0) {
    fail("WIA block size must be a multiple of 2097152 bytes");
  }
  return block;
}

void convert_to_rvz_wia(Disc& disc, const ConvertOptions& opts, bool rvz) {
  WiaOptions wia;
  wia.rvz = rvz;
  wia.chunk_size = resolve_block_size(opts, rvz);
  const ResolvedCompression compression = resolve_compression(opts.compression, opts.level, rvz);
  wia.compression = compression.kind;
  wia.level = compression.level;

  std::printf("Compression: %s%s\n", compression.name,
              compression.kind == WiaCompression::None
                  ? ""
                  : (":" + std::to_string(compression.level)).c_str());
  std::printf("Block size: %u bytes\n", wia.chunk_size);
  std::fflush(stdout);

  int last_percent = -1;
  write_wia_rvz(disc, opts.output, wia, [&](uint64_t done, uint64_t total) {
    if (total == 0) return;
    const int percent = static_cast<int>(done * 100 / total);
    if (percent == last_percent) return;
    last_percent = percent;
    std::printf("Progress: %d%%\n", percent);
    std::fflush(stdout);
  });
}

}  // namespace

CLI::App* make_convert_cmd(CLI::App& parent, ConvertOptions& opts) {
  CLI::App* cmd = parent.add_subcommand("convert", "Convert between disc image formats");
  cmd->add_option("-i,--input", opts.input, "Input disc image (format auto-detected)")
      ->check(CLI::ExistingFile);
  cmd->add_option("-o,--output", opts.output, "Output disc image");
  // nodtool takes these positionally; accepting both keeps nintool a drop-in.
  cmd->add_option("input_file", opts.input_arg, "Input disc image (nodtool-compatible positional)")
      ->check(CLI::ExistingFile);
  cmd->add_option("output_file", opts.output_arg, "Output disc image (nodtool-compatible positional)");
  cmd->add_option("-f,--format", opts.format,
                  "Output format: iso|gcz|wia|rvz (default: infer from the output extension)");
  cmd->add_option("-c,--compression", opts.compression,
                  "Compression: none|zstd|bzip2|lzma|lzma2|deflate, optionally 'name:level'");
  cmd->add_option("-l,--level", opts.level,
                  "Compression level (defaults: zstd 5, bzip2 9, lzma/lzma2 6)");
  cmd->add_option("-b,--block", opts.block, "Block size in bytes");
  cmd->add_flag("-s,--scrub", opts.scrub, "Scrub junk data");
  cmd->add_flag("--decrypt", opts.decrypt, "Force decryption of Wii partitions");
  cmd->add_flag("--encrypt", opts.encrypt, "Force encryption of Wii partitions");
  return cmd;
}

int run_convert(const ConvertOptions& raw_opts) {
  ConvertOptions opts = raw_opts;
  if (opts.input.empty()) opts.input = opts.input_arg;
  if (opts.output.empty()) opts.output = opts.output_arg;
  if (opts.input.empty()) {
    fail("missing input disc image (pass it positionally or with -i/--input)");
  }
  if (opts.output.empty()) {
    fail("missing output path (pass it positionally or with -o/--output)");
  }

  std::optional<Format> format;
  if (opts.format.empty()) {
    format = format_from_path(opts.output);
    if (!format) {
      fail("cannot infer the output format from '" + opts.output +
           "'; pass -f/--format (iso, gcz, wia or rvz)");
    }
  } else {
    format = parse_format(lower(opts.format));
    if (!format) fail("unknown output format '" + opts.format + "'");
  }
  if (opts.decrypt && opts.encrypt) fail("--decrypt and --encrypt are mutually exclusive");

  const NodPartitionEncryption encryption = opts.decrypt
                                                ? NOD_PARTITION_ENCRYPTION_FORCE_DECRYPTED
                                                : (opts.encrypt ? NOD_PARTITION_ENCRYPTION_FORCE_ENCRYPTED
                                                                : NOD_PARTITION_ENCRYPTION_ORIGINAL);
  Disc disc(opts.input, encryption);

  if (opts.scrub && *format != Format::Iso) {
    // nodtool's scrub only applies to WBFS and CISO; keep parity and say so.
    std::fprintf(stderr, "nintool: warning: --scrub is not applied to %s output\n",
                 format_name(*format));
  }
  if (*format == Format::Iso && !opts.compression.empty() &&
      parse_compression(opts.compression).name != "none") {
    std::fprintf(stderr, "nintool: warning: ISO output is uncompressed; ignoring --compression\n");
  }

  switch (*format) {
    case Format::Iso:
      write_iso(disc, opts.output);
      break;
    case Format::Gcz:
      write_gcz(disc, opts.output, opts.block != 0 ? opts.block : 0x20000u,
                compression_level(opts));
      break;
    case Format::Wia:
    case Format::Rvz:
      convert_to_rvz_wia(disc, opts, *format == Format::Rvz);
      break;
    default:
      fail("unsupported output format");
  }

  const uint64_t size = fs::file_size(opts.output);
  std::printf("Wrote %s (%s)\n", opts.output.c_str(), human_size(size).c_str());
  return 0;
}

}  // namespace nintool
