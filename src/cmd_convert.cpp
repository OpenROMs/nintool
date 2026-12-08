#include <zlib.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <process.h>
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <spawn.h>
#include <sys/wait.h>
#else
#include <spawn.h>
#include <sys/wait.h>
#endif

#if !defined(_WIN32)
extern char** environ;
#endif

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

namespace fs = std::filesystem;

namespace nintool {
namespace {

constexpr uint8_t kGczMagic[4] = {0x01, 0xC0, 0x0B, 0xB1};

#if defined(_WIN32)
constexpr const char* kNodtoolName = "nodtool.exe";
constexpr char kPathSeparator = ';';
#else
constexpr const char* kNodtoolName = "nodtool";
constexpr char kPathSeparator = ':';
#endif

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

// Runs an argv vector without a shell. Going through std::system() would need
// platform-specific quoting (cmd.exe ignores POSIX single quotes) and would
// treat metacharacters in a filename as syntax.
int run_process(const std::vector<std::string>& args) {
  std::vector<char*> argv;
  argv.reserve(args.size() + 1);
  for (const std::string& arg : args) argv.push_back(const_cast<char*>(arg.c_str()));
  argv.push_back(nullptr);

#if defined(_WIN32)
  const intptr_t rc = _spawnvp(_P_WAIT, argv[0], argv.data());
  return rc < 0 ? 127 : static_cast<int>(rc);
#else
  pid_t pid = 0;
  if (posix_spawnp(&pid, argv[0], nullptr, nullptr, argv.data(), environ) != 0) return 127;
  int status = 0;
  if (waitpid(pid, &status, 0) < 0) return 127;
  if (WIFEXITED(status)) return WEXITSTATUS(status);
  return 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
#endif
}

std::string executable_dir() {
#if defined(_WIN32)
  char buf[MAX_PATH];
  const DWORD n = GetModuleFileNameA(nullptr, buf, MAX_PATH);
  if (n > 0 && n < MAX_PATH) {
    return fs::path(std::string(buf, static_cast<size_t>(n))).parent_path().string();
  }
#elif defined(__APPLE__)
  uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  std::string buf(size + 1, '\0');
  if (_NSGetExecutablePath(buf.data(), &size) == 0) {
    std::error_code ec;
    const fs::path resolved = fs::weakly_canonical(fs::path(buf.c_str()), ec);
    return (ec ? fs::path(buf.c_str()) : resolved).parent_path().string();
  }
#else
  std::error_code ec;
  const fs::path self = fs::read_symlink("/proc/self/exe", ec);
  if (!ec) return self.parent_path().string();
#endif
  return {};
}

std::string find_nodtool() {
  if (const char* env = std::getenv("NINTOOL_NODTOOL"); env != nullptr && *env != '\0') {
    return env;
  }
  std::error_code ec;
  const std::string exe_dir = executable_dir();
  if (!exe_dir.empty()) {
    const fs::path sibling = fs::path(exe_dir) / kNodtoolName;
    if (fs::exists(sibling, ec)) return sibling.string();
  }
  if (const char* path_env = std::getenv("PATH"); path_env != nullptr) {
    std::string paths(path_env);
    size_t start = 0;
    while (start <= paths.size()) {
      const size_t end = paths.find(kPathSeparator, start);
      const std::string dir = paths.substr(start, end == std::string::npos ? std::string::npos : end - start);
      if (!dir.empty()) {
        const fs::path candidate = fs::path(dir) / kNodtoolName;
        if (fs::exists(candidate, ec)) return candidate.string();
      }
      if (end == std::string::npos) break;
      start = end + 1;
    }
  }
  return {};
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

void convert_with_nodtool(const ConvertOptions& opts, const std::string& format) {
  const std::string nodtool = find_nodtool();
  if (nodtool.empty()) {
    fail("converting to " + format +
         " requires the '" + std::string(kNodtoolName) + "' binary (nod-ffi has no writer). Build it with "
         "'cargo build --release -p nodtool' or set NINTOOL_NODTOOL=/path/to/nodtool");
  }

  // nod's per-format default differs (RVZ: zstd, WIA: lzma), so only pass -c
  // when the user asked for something; otherwise let nodtool pick and keep the
  // output byte-identical to calling nodtool directly.
  std::string compression;
  if (!opts.compression.empty()) {
    const CompressionSpec spec = parse_compression(opts.compression);
    compression = spec.name;
    const int level = spec.explicit_level ? spec.level : opts.level;
    if (level > 0 && spec.name != "none") compression += ":" + std::to_string(level);
  } else if (opts.level > 0) {
    compression = (format == "wia" ? "lzma:" : "zstd:") + std::to_string(opts.level);
  }

  std::vector<std::string> argv{nodtool, "convert"};
  if (opts.scrub) argv.emplace_back("-s");
  if (opts.decrypt) argv.emplace_back("--decrypt");
  if (opts.encrypt) argv.emplace_back("--encrypt");
  if (!compression.empty()) {
    argv.emplace_back("-c");
    argv.push_back(compression);
  }
  argv.push_back(opts.input);
  argv.push_back(opts.output);

  const int rc = run_process(argv);
  if (rc != 0) fail("nodtool convert failed (exit " + std::to_string(rc) + ")");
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
  cmd->add_option("-l,--level", opts.level, "Compression level");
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

  if (opts.scrub && (*format == Format::Iso || *format == Format::Gcz)) {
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
      write_gcz(disc, opts.output, opts.block, compression_level(opts));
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
