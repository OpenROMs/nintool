#include "nintool/hash.h"

namespace nintool {
namespace {

struct Table {
  uint32_t v[256];
  Table() {
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
      v[i] = c;
    }
  }
};

const Table kTable;

}  // namespace

Crc32::Crc32() : crc_(0xFFFFFFFFu) {}

void Crc32::update(const void* data, size_t len) {
  const auto* p = static_cast<const uint8_t*>(data);
  uint32_t c = crc_;
  for (size_t i = 0; i < len; ++i) c = kTable.v[(c ^ p[i]) & 0xFFu] ^ (c >> 8);
  crc_ = c;
}

uint32_t Crc32::value() const { return crc_ ^ 0xFFFFFFFFu; }

void Crc32::reset() { crc_ = 0xFFFFFFFFu; }

}  // namespace nintool
