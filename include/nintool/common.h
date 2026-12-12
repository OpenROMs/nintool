#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace nintool {

// Thrown for runtime failures; main() maps it to exit code 1.
struct Error : std::runtime_error {
  using std::runtime_error::runtime_error;
};

[[noreturn]] inline void fail(const std::string& msg) { throw Error(msg); }

enum class Format { Unknown, Iso, Gcz, Wia, Rvz };

inline const char* format_name(Format f) {
  switch (f) {
    case Format::Iso: return "iso";
    case Format::Gcz: return "gcz";
    case Format::Wia: return "wia";
    case Format::Rvz: return "rvz";
    default: return "unknown";
  }
}

inline std::optional<Format> parse_format(const std::string& s) {
  if (s == "iso") return Format::Iso;
  if (s == "gcz") return Format::Gcz;
  if (s == "wia") return Format::Wia;
  if (s == "rvz") return Format::Rvz;
  return std::nullopt;
}

inline std::string to_hex(const uint8_t* data, size_t len) {
  static const char* digits = "0123456789abcdef";
  std::string out;
  out.reserve(len * 2);
  for (size_t i = 0; i < len; ++i) {
    out.push_back(digits[data[i] >> 4]);
    out.push_back(digits[data[i] & 0xF]);
  }
  return out;
}

template <size_t N>
inline std::string to_hex(const std::array<uint8_t, N>& a) {
  return to_hex(a.data(), a.size());
}

inline std::string to_hex32(uint32_t v) {
  char buf[9];
  std::snprintf(buf, sizeof(buf), "%08x", v);
  return buf;
}

inline std::string human_size(uint64_t bytes) {
  const char* units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
  double v = static_cast<double>(bytes);
  int u = 0;
  while (v >= 1024.0 && u < 4) {
    v /= 1024.0;
    ++u;
  }
  char buf[64];
  std::snprintf(buf, sizeof(buf), (u == 0) ? "%.0f %s" : "%.2f %s", v, units[u]);
  return buf;
}

inline std::string json_escape(const std::string& s) {
  std::string out;
  out.reserve(s.size() + 8);
  for (char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned char>(c));
          out += buf;
        } else {
          out.push_back(c);
        }
    }
  }
  return out;
}

// Trims trailing NULs and whitespace from fixed-size header strings.
inline std::string trim_fixed(const char* data, size_t len) {
  size_t n = 0;
  while (n < len && data[n] != '\0') ++n;
  while (n > 0 && (data[n - 1] == ' ' || data[n - 1] == '\t' || data[n - 1] == '\r')) --n;
  return std::string(data, n);
}

inline uint32_t read_be32(const uint8_t* p) {
  return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
         (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

inline void write_be32(uint8_t* p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v >> 24);
  p[1] = static_cast<uint8_t>(v >> 16);
  p[2] = static_cast<uint8_t>(v >> 8);
  p[3] = static_cast<uint8_t>(v);
}

inline uint64_t align_up(uint64_t v, uint64_t a) { return (v + a - 1) / a * a; }

// Region codes are encoded in the fourth character of the game ID.
inline const char* region_name(char c) {
  switch (c) {
    case 'E': return "USA";
    case 'J': return "Japan";
    case 'P': return "Europe";
    case 'K': return "Korea";
    case 'R': return "Russia";
    case 'D': return "Germany";
    case 'F': return "France";
    case 'I': return "Italy";
    case 'S': return "Spain";
    case 'T': return "Taiwan";
    case 'W': return "Taiwan";
    case 'A': return "World";
    case 'C': return "China";
    default: return "Unknown";
  }
}

struct FstFile {
  std::string path;      // full path, e.g. "files/foo/bar.bin"
  uint32_t index = 0;    // FST node index (usable with nod_partition_open_file)
  uint32_t offset = 0;   // absolute byte offset of the data within the disc
  uint32_t size = 0;
};

struct FstDir {
  std::string path;
  uint32_t index = 0;
};

// Parsed view of an FST blob (from NodPartitionMeta::raw_fst).
struct FstTable {
  std::vector<FstFile> files;
  std::vector<FstDir> dirs;
  uint32_t entry_count = 0;
};

// Parses a raw FST. Throws Error if the blob is malformed.
FstTable parse_fst(const uint8_t* data, size_t len);

// Creates a unique, empty temporary directory and returns its path.
std::string make_temp_dir(const std::string& prefix);

// Best-effort recursive removal; missing paths are ignored.
void remove_dir(const std::string& path);

// Reads/writes a whole file. Throws Error on failure.
std::vector<uint8_t> read_file(const std::string& path);
void write_file(const std::string& path, const void* data, size_t len);

inline void write_file(const std::string& path, const std::vector<uint8_t>& data) {
  write_file(path, data.data(), data.size());
}

uint64_t file_size(const std::string& path);

// RAII temporary directory, removed on scope exit.
struct TempDir {
  explicit TempDir(const std::string& prefix) : path(make_temp_dir(prefix)) {}
  ~TempDir() {
    if (!path.empty()) remove_dir(path);
  }
  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;
  std::string path;
};

}  // namespace nintool
