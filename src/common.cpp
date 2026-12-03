#include "nintool/common.h"

#include <cstring>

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

}  // namespace nintool
