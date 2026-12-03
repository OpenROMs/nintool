#pragma once

#include <array>
#include <cstdint>
#include <cstddef>
#include <string>

namespace nintool {

class Crc32 {
 public:
  Crc32();
  void update(const void* data, size_t len);
  uint32_t value() const;  // finalised, non-destructive
  void reset();

 private:
  uint32_t crc_;
};

class Md5 {
 public:
  Md5();
  ~Md5();
  Md5(const Md5&) = delete;
  Md5& operator=(const Md5&) = delete;

  void update(const void* data, size_t len);
  std::array<uint8_t, 16> value();

 private:
  void* ctx_;
};

class Sha1 {
 public:
  Sha1();
  ~Sha1();
  Sha1(const Sha1&) = delete;
  Sha1& operator=(const Sha1&) = delete;

  void update(const void* data, size_t len);
  std::array<uint8_t, 20> value();

 private:
  void* ctx_;
};

// RetroAchievements hash. Returns false and leaves `out` empty when the
// algorithm is unavailable for this disc.
bool rc_hash(const class Disc& disc, std::string& out, std::string& why_not);

}  // namespace nintool
