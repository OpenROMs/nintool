#include "nintool/common.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>

namespace nintool {

FstTable parse_fst(const uint8_t* data, size_t len) {
  FstTable table;
  if (data == nullptr || len < 12) fail("FST is truncated");

  // The FST has no header: entry 0 is the root directory, whose length field
  // holds the total entry count (YAGCD 13.4).
  const uint32_t count = read_be32(data + 8);
  if (count == 0) fail("FST has no entries");
  const uint64_t entries_end = static_cast<uint64_t>(count) * 12ull;
  if (entries_end > len) fail("FST entry table exceeds blob size");

  table.entry_count = count;
  const uint8_t* strings = data + entries_end;
  const size_t strings_len = len - entries_end;

  auto read_name = [&](uint32_t off) -> std::string {
    if (off >= strings_len) return std::string();
    const char* start = reinterpret_cast<const char*>(strings + off);
    const void* nul = std::memchr(start, '\0', strings_len - off);
    if (nul == nullptr) return std::string();
    return std::string(start, static_cast<const char*>(nul) - start);
  };

  std::vector<std::pair<uint32_t, std::string>> stack;

  for (uint32_t i = 0; i < count; ++i) {
    const uint8_t* e = data + static_cast<size_t>(i) * 12;
    const uint32_t type_name = read_be32(e);
    const uint32_t field_a = read_be32(e + 4);
    const uint32_t field_b = read_be32(e + 8);
    const bool is_dir = (type_name & 1u) != 0;
    const std::string name = read_name(type_name >> 8);

    while (!stack.empty() && i >= stack.back().first) stack.pop_back();

    if (i == 0) {
      stack.emplace_back(count, std::string());
      continue;
    }

    const std::string parent = stack.empty() ? std::string() : stack.back().second;
    const std::string path = parent.empty() ? name : parent + "/" + name;

    if (is_dir) {
      table.dirs.push_back({path, i});
      stack.emplace_back(field_b, path);
    } else {
      table.files.push_back({path, i, field_a, field_b});
    }
  }

  return table;
}

namespace fs = std::filesystem;

std::string make_temp_dir(const std::string& prefix) {
  static std::atomic<uint64_t> counter{0};
  const auto stamp = std::chrono::high_resolution_clock::now().time_since_epoch().count();
  std::random_device rd;
  for (int attempt = 0; attempt < 100; ++attempt) {
    const fs::path path = fs::temp_directory_path() /
                          (prefix + std::to_string(stamp) + "-" +
                           std::to_string(counter.fetch_add(1)) + "-" + std::to_string(rd()));
    std::error_code ec;
    if (fs::create_directory(path, ec) && !ec) return path.string();
  }
  fail("cannot create a temporary directory");
}

void remove_dir(const std::string& path) {
  std::error_code ec;
  fs::remove_all(fs::path(path), ec);
}

std::vector<uint8_t> read_file(const std::string& path) {
  std::ifstream in(fs::path(path), std::ios::binary);
  if (!in) fail("cannot read '" + path + "'");
  in.seekg(0, std::ios::end);
  const std::streamoff size = in.tellg();
  if (size < 0) fail("cannot read '" + path + "'");
  in.seekg(0, std::ios::beg);
  std::vector<uint8_t> data(static_cast<size_t>(size));
  if (size > 0) in.read(reinterpret_cast<char*>(data.data()), size);
  if (!in) fail("cannot read '" + path + "'");
  return data;
}

void write_file(const std::string& path, const void* data, size_t len) {
  const fs::path p(path);
  if (p.has_parent_path()) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
  }
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  if (!out) fail("cannot write '" + path + "'");
  if (len > 0) out.write(static_cast<const char*>(data), static_cast<std::streamsize>(len));
  if (!out) fail("cannot write '" + path + "'");
}

uint64_t file_size(const std::string& path) {
  std::error_code ec;
  const auto size = fs::file_size(fs::path(path), ec);
  if (ec) fail("cannot stat '" + path + "'");
  return static_cast<uint64_t>(size);
}

}  // namespace nintool
