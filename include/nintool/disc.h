#pragma once

#include <nod.h>

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "nintool/common.h"

namespace nintool {

// Magic bytes at 0x18 (Wii) and 0x1C (GameCube). nod.h defines these as C99
// compound literals, which are not valid C++, so they are repeated here.
inline constexpr uint8_t kWiiMagic[4] = {0x5D, 0x1C, 0x9E, 0xA3};
inline constexpr uint8_t kGcnMagic[4] = {0xC2, 0x33, 0x9F, 0x3D};

inline bool magic_eq(const uint8_t* a, const uint8_t (&b)[4]) {
  return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3];
}

std::string nod_error();

// RAII wrapper over an opaque nod handle.
class Handle {
 public:
  Handle() = default;
  explicit Handle(NodHandle* h) : h_(h) {}

  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;

  Handle(Handle&& other) noexcept : h_(other.h_) { other.h_ = nullptr; }
  Handle& operator=(Handle&& other) noexcept {
    if (this != &other) {
      reset();
      h_ = other.h_;
      other.h_ = nullptr;
    }
    return *this;
  }

  ~Handle() { reset(); }

  void reset() {
    if (h_ != nullptr) {
      nod_free(h_);
      h_ = nullptr;
    }
  }

  NodHandle* get() const { return h_; }
  explicit operator bool() const { return h_ != nullptr; }

  NodHandle* h_ = nullptr;
};

struct DiscMetaInfo {
  NodFormat format = NOD_FORMAT_ISO;
  NodCompressionKind compression = NOD_COMPRESSION_KIND_NONE;
  int level = 0;
  uint32_t block_size = 0;
  bool decrypted = false;
  bool needs_hash_recovery = false;
  bool lossless = true;
  uint64_t disc_size = 0;
  bool has_crc32 = false;
  bool has_md5 = false;
  bool has_sha1 = false;
  bool has_xxh64 = false;
  uint32_t crc32 = 0;
  std::array<uint8_t, 16> md5{};
  std::array<uint8_t, 20> sha1{};
  uint64_t xxh64 = 0;
};

struct PartitionEntry {
  uint32_t index = 0;
  uint32_t kind = 0;
  uint64_t data_size = 0;
  uint32_t start_sector = 0;
  uint32_t data_start_sector = 0;
  uint32_t data_end_sector = 0;
  bool has_encryption = false;
  bool has_hashes = false;
  std::array<uint8_t, 16> key{};
};

struct PartitionBlobs {
  std::vector<uint8_t> boot;
  std::vector<uint8_t> bi2;
  std::vector<uint8_t> apploader;
  std::vector<uint8_t> dol;
  std::vector<uint8_t> fst;
  std::vector<uint8_t> ticket;
  std::vector<uint8_t> tmd;
  std::vector<uint8_t> cert_chain;
  std::vector<uint8_t> h3_table;
};

class Partition;

class Disc : public Handle {
 public:
  // Opens a disc image; `encryption` selects how Wii partition data is exposed.
  explicit Disc(const std::string& path,
                NodPartitionEncryption encryption = NOD_PARTITION_ENCRYPTION_ORIGINAL,
                uint32_t preloader_threads = 0);

  NodDiscHeader header() const;
  DiscMetaInfo meta() const;
  uint64_t size() const;
  bool is_wii() const;
  std::vector<PartitionEntry> partitions() const;

  // Byte offset within a Wii partition where the FST ends, used to split the
  // partition into its management and data segments when writing WIA/RVZ.
  uint64_t partition_fst_end(uint32_t index) const;

  Partition open_partition(uint32_t index) const;
  Partition open_partition_kind(uint32_t kind) const;

  // Reads exactly `len` bytes unless EOF is hit; returns bytes read.
  size_t read(void* buf, size_t len);
  void seek(uint64_t offset);
};

class Partition : public Handle {
 public:
  Partition() = default;
  Partition(Partition&&) noexcept = default;
  Partition& operator=(Partition&&) noexcept = default;

  bool is_wii() const;
  PartitionBlobs blobs() const;
  FstTable fst() const;

  // Returns the FST node index, or UINT32_MAX when not found.
  uint32_t find(const std::string& path, bool* is_dir, uint32_t* size) const;

  Handle open_file(uint32_t index) const;

 private:
  friend class Disc;
  explicit Partition(NodHandle* h) : Handle(h) {}
};

// Reads exactly `len` bytes from a handle, looping as nod_read may short-read.
size_t read_exact(NodHandle* h, void* buf, size_t len);

}  // namespace nintool
