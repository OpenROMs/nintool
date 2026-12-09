#include "nintool/hash.h"

#include <cstring>

namespace nintool {
namespace {

constexpr uint64_t kP1 = 11400714785074694791ull;
constexpr uint64_t kP2 = 14029467366897019727ull;
constexpr uint64_t kP3 = 1609587929392839161ull;
constexpr uint64_t kP4 = 9650029242287828579ull;
constexpr uint64_t kP5 = 2870177450012600261ull;

inline uint64_t rotl(uint64_t v, int r) { return (v << r) | (v >> (64 - r)); }

inline uint64_t read64(const uint8_t* p) {
  uint64_t v;
  std::memcpy(&v, p, 8);
  return v;
}

inline uint32_t read32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return v;
}

inline uint64_t round64(uint64_t acc, uint64_t input) {
  acc += input * kP2;
  acc = rotl(acc, 31);
  return acc * kP1;
}

inline uint64_t merge_round(uint64_t acc, uint64_t val) {
  acc ^= round64(0, val);
  return acc * kP1 + kP4;
}

inline uint64_t avalanche(uint64_t h) {
  h ^= h >> 33;
  h *= kP2;
  h ^= h >> 29;
  h *= kP3;
  h ^= h >> 32;
  return h;
}

}  // namespace

Xxh64::Xxh64(uint64_t seed)
    : seed_(seed),
      v1_(seed + kP1 + kP2),
      v2_(seed + kP2),
      v3_(seed),
      v4_(seed - kP1),
      total_(0),
      buf_{},
      buffered_(0) {}

void Xxh64::consume(const uint8_t* p, size_t len) {
  size_t i = 0;
  for (; i + 32 <= len; i += 32) {
    v1_ = round64(v1_, read64(p + i));
    v2_ = round64(v2_, read64(p + i + 8));
    v3_ = round64(v3_, read64(p + i + 16));
    v4_ = round64(v4_, read64(p + i + 24));
  }
  if (i < len) {
    std::memcpy(buf_ + buffered_, p + i, len - i);
    buffered_ += len - i;
  }
}

void Xxh64::update(const void* data, size_t len) {
  const auto* p = static_cast<const uint8_t*>(data);
  total_ += len;
  if (buffered_ > 0) {
    const size_t take = (len < 32 - buffered_) ? len : 32 - buffered_;
    std::memcpy(buf_ + buffered_, p, take);
    buffered_ += take;
    p += take;
    len -= take;
    if (buffered_ < 32) return;
    consume(buf_, 32);
    buffered_ = 0;
  }
  consume(p, len);
}

uint64_t Xxh64::value() const {
  uint64_t h;
  if (total_ >= 32) {
    h = rotl(v1_, 1) + rotl(v2_, 7) + rotl(v3_, 12) + rotl(v4_, 18);
    h = merge_round(h, v1_);
    h = merge_round(h, v2_);
    h = merge_round(h, v3_);
    h = merge_round(h, v4_);
  } else {
    h = seed_ + kP5;
  }
  h += total_;

  const uint8_t* p = buf_;
  size_t remaining = buffered_;
  while (remaining >= 8) {
    h ^= round64(0, read64(p));
    h = rotl(h, 27) * kP1 + kP4;
    p += 8;
    remaining -= 8;
  }
  if (remaining >= 4) {
    h ^= static_cast<uint64_t>(read32(p)) * kP1;
    h = rotl(h, 23) * kP2 + kP3;
    p += 4;
    remaining -= 4;
  }
  while (remaining > 0) {
    h ^= static_cast<uint64_t>(*p) * kP5;
    h = rotl(h, 11) * kP1;
    ++p;
    --remaining;
  }
  return avalanche(h);
}

}  // namespace nintool
