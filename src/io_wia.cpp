#include "nintool/io_wia.h"

#include <bzlib.h>
#include <lzma.h>
#include <zstd.h>

#include <openssl/evp.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "nintool/common.h"
#include "nintool/disc.h"
#include "nintool/hash.h"

namespace nintool {
namespace {

constexpr uint32_t kSectorSize = 0x8000;
constexpr uint32_t kHashSize = 0x400;
constexpr uint32_t kSectorDataSize = kSectorSize - kHashSize;  // 0x7C00
constexpr uint64_t kGroupSize = 0x40000;                       // 2 MiB
constexpr size_t kDiscHeadSize = 0x80;
constexpr uint32_t kCompressedBit = 0x80000000u;

constexpr uint8_t kRvzMagic[4] = {'R', 'V', 'Z', 0x01};
constexpr uint8_t kWiaMagic[4] = {'W', 'I', 'A', 0x01};
constexpr uint32_t kRvzVersion = 0x01000000;
constexpr uint32_t kRvzWriteCompat = 0x00030000;
constexpr uint32_t kWiaVersion = 0x01000000;
constexpr uint32_t kWiaWriteCompat = 0x01000000;

// Layout of WIAFileHeader and WIADisc (see nod's io/wia.rs).
constexpr size_t kFileHeaderSize = 0x48;
constexpr size_t kDiscHeaderSize = 0xDC;
constexpr size_t kPartitionSize = 0x30;
constexpr size_t kRawDataSize = 0x18;
constexpr size_t kRvzGroupSize = 0x0C;
constexpr size_t kWiaGroupSize = 0x08;
constexpr size_t kNkitHeaderSize = 8 + 2 + 2 + 8 + 4 + 16 + 20 + 8;

void put_be16(uint8_t* p, uint16_t v) {
  p[0] = static_cast<uint8_t>(v >> 8);
  p[1] = static_cast<uint8_t>(v);
}

void put_be32(uint8_t* p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v >> 24);
  p[1] = static_cast<uint8_t>(v >> 16);
  p[2] = static_cast<uint8_t>(v >> 8);
  p[3] = static_cast<uint8_t>(v);
}

void put_be64(uint8_t* p, uint64_t v) {
  for (int i = 0; i < 8; ++i) p[i] = static_cast<uint8_t>(v >> (56 - 8 * i));
}

void put_le32(uint8_t* p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
  p[2] = static_cast<uint8_t>(v >> 16);
  p[3] = static_cast<uint8_t>(v >> 24);
}

std::array<uint8_t, 20> sha1_of(const uint8_t* data, size_t len) {
  Sha1 sha;
  sha.update(data, len);
  return sha.value();
}

struct Digests {
  uint32_t crc32 = 0;
  std::array<uint8_t, 16> md5{};
  std::array<uint8_t, 20> sha1{};
  uint64_t xxh64 = 0;
};

// NKit v2 header holding the ISO digests. Always written with all four digests
// so its size is fixed and the reserved header space never shifts.
std::vector<uint8_t> build_nkit_header(uint64_t disc_size, const Digests& d) {
  std::vector<uint8_t> h(kNkitHeaderSize, 0);
  std::memcpy(h.data(), "NKIT  v2", 8);
  put_be16(h.data() + 8, static_cast<uint16_t>(kNkitHeaderSize));
  put_be16(h.data() + 10, 0x1 | 0x2 | 0x4 | 0x8 | 0x10);
  put_be64(h.data() + 12, disc_size);
  put_be32(h.data() + 20, d.crc32);
  std::memcpy(h.data() + 24, d.md5.data(), 16);
  std::memcpy(h.data() + 40, d.sha1.data(), 20);
  put_be64(h.data() + 60, d.xxh64);
  return h;
}

struct RawDataEntry {
  uint64_t offset = 0;
  uint64_t size = 0;
  uint32_t group_index = 0;
  uint32_t num_groups = 0;
};

struct PartitionDataEntry {
  uint32_t first_sector = 0;
  uint32_t num_sectors = 0;
  uint32_t group_index = 0;
  uint32_t num_groups = 0;
};

struct PartitionLayout {
  std::array<uint8_t, 16> key{};
  PartitionDataEntry data[2];
};

struct GroupInfo {
  uint32_t index = 0;
  uint32_t sector = 0;
  uint32_t num_sectors = 0;
  uint32_t size = 0;
  bool in_partition = false;
  const uint8_t* key = nullptr;
};

struct GroupMeta {
  bool compressed = false;
  uint32_t data_size = 0;
  uint64_t data_hash = 0;
};

// --- compression ---------------------------------------------------------

size_t compress_bound(WiaCompression kind, size_t size) {
  switch (kind) {
    case WiaCompression::None: return size;
    case WiaCompression::Bzip2: return size + size / 4 + 600;
    case WiaCompression::Lzma: return size + size / 10 + 64000;
    case WiaCompression::Lzma2: return size + size / 1000 + 1000;
    case WiaCompression::Zstd: return ZSTD_compressBound(size);
  }
  return size;
}

lzma_options_lzma lzma_options(int level) {
  lzma_options_lzma options;
  if (lzma_lzma_preset(&options, static_cast<uint32_t>(level)) != 0) {
    fail("invalid LZMA preset level " + std::to_string(level));
  }
  return options;
}

// Compressor properties stored in the disc header, in the 7-Zip SDK encoding
// that nod decodes when reading.
std::vector<uint8_t> compression_props(WiaCompression kind, int level) {
  if (kind == WiaCompression::Lzma) {
    const lzma_options_lzma options = lzma_options(level);
    std::vector<uint8_t> props(5);
    props[0] = static_cast<uint8_t>((options.pb * 5 + options.lp) * 9 + options.lc);
    put_le32(props.data() + 1, options.dict_size);
    return props;
  }
  if (kind == WiaCompression::Lzma2) {
    const lzma_options_lzma options = lzma_options(level);
    uint32_t d = std::max<uint32_t>(options.dict_size, 4096);
    --d;
    d |= d >> 2;
    d |= d >> 3;
    d |= d >> 4;
    d |= d >> 8;
    d |= d >> 16;
    if (d == 0xFFFFFFFFu) return {40};
    const uint32_t next = d + 1;
    uint32_t highest = 0;
    for (uint32_t v = next; v > 1; v >>= 1) ++highest;
    const uint32_t slot = highest + highest + ((next >> (highest - 1)) & 1u);
    return {static_cast<uint8_t>(slot - 24)};
  }
  return {};
}

struct Compressor {
  WiaCompression kind = WiaCompression::None;
  int level = 0;
  std::vector<uint8_t> buffer;

  // Returns false when the output does not fit within `bound` bytes.
  bool compress(const uint8_t* in, size_t len, size_t bound) {
    buffer.assign(bound, 0);
    switch (kind) {
      case WiaCompression::None: {
        if (len > bound) {
          buffer.clear();
          return false;
        }
        std::memcpy(buffer.data(), in, len);
        buffer.resize(len);
        return true;
      }
      case WiaCompression::Zstd: {
        const size_t n = ZSTD_compress(buffer.data(), buffer.size(), in, len, level);
        if (ZSTD_isError(n) || n > bound) {
          buffer.clear();
          return false;
        }
        buffer.resize(n);
        return true;
      }
      case WiaCompression::Bzip2: {
        unsigned int out_len = static_cast<unsigned int>(bound);
        const int rc = BZ2_bzBuffToBuffCompress(
            reinterpret_cast<char*>(buffer.data()), &out_len,
            const_cast<char*>(reinterpret_cast<const char*>(in)), static_cast<unsigned int>(len),
            level, 0, 0);
        if (rc != BZ_OK) {
          buffer.clear();
          return false;
        }
        buffer.resize(out_len);
        return true;
      }
      case WiaCompression::Lzma:
      case WiaCompression::Lzma2: {
        lzma_options_lzma options = lzma_options(level);
        lzma_filter filters[2];
        filters[0].id = (kind == WiaCompression::Lzma) ? LZMA_FILTER_LZMA1 : LZMA_FILTER_LZMA2;
        filters[0].options = &options;
        filters[1].id = LZMA_VLI_UNKNOWN;
        filters[1].options = nullptr;
        size_t out_pos = 0;
        const lzma_ret rc = lzma_raw_buffer_encode(filters, nullptr, in, len, buffer.data(),
                                                   &out_pos, buffer.size());
        if (rc == LZMA_BUF_ERROR) {
          buffer.clear();
          return false;
        }
        if (rc != LZMA_OK) {
          fail("LZMA compression failed (code " + std::to_string(static_cast<int>(rc)) + ")");
        }
        buffer.resize(out_pos);
        return true;
      }
    }
    return false;
  }
};

// --- Wii partition crypto ------------------------------------------------

void aes_cbc_decrypt(const uint8_t* key, const uint8_t* iv, const uint8_t* in, size_t len,
                     uint8_t* out) {
  EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
  if (ctx == nullptr) fail("cannot allocate an AES context");
  int out_len = 0;
  int final_len = 0;
  const bool ok = EVP_DecryptInit_ex(ctx, EVP_aes_128_cbc(), nullptr, key, iv) == 1 &&
                  EVP_CIPHER_CTX_set_padding(ctx, 0) == 1 &&
                  EVP_DecryptUpdate(ctx, out, &out_len, in, static_cast<int>(len)) == 1 &&
                  EVP_DecryptFinal_ex(ctx, out + out_len, &final_len) == 1 &&
                  static_cast<size_t>(out_len + final_len) == len;
  EVP_CIPHER_CTX_free(ctx);
  if (!ok) fail("AES-128-CBC decryption failed");
}

// Strips the hashes from one encrypted sector, using the IV stored in the
// encrypted hash block.
void decrypt_sector_data(const uint8_t* sector, uint8_t* out, const uint8_t* key) {
  static const uint8_t zero_iv[16] = {};
  uint8_t iv[16];
  std::memcpy(iv, sector + 0x3D0, 16);
  uint8_t hash_block[kHashSize];
  aes_cbc_decrypt(key, zero_iv, sector, kHashSize, hash_block);
  aes_cbc_decrypt(key, iv, sector + kHashSize, kSectorDataSize, out);
}

// --- writer --------------------------------------------------------------

class WiaWriter {
 public:
  WiaWriter(Disc& disc, const WiaOptions& opts) : disc_(disc), opts_(opts) {}

  void run(const std::string& out_path, const ProgressFn& progress);

 private:
  void build_layout();
  GroupInfo group_info(uint32_t index) const;
  void process_group(const GroupInfo& info, const std::vector<uint8_t>& disc_data,
                     std::vector<uint8_t>& block_data, GroupMeta& meta);

  Disc& disc_;
  WiaOptions opts_;
  bool is_rvz_ = true;
  bool is_wii_ = false;
  uint64_t disc_size_ = 0;
  bool encrypted_ = false;
  std::array<uint8_t, kDiscHeadSize> disc_head_{};
  std::vector<PartitionLayout> partitions_;
  std::vector<RawDataEntry> raw_data_;
  uint32_t group_count_ = 0;
  size_t header_size_ = 0;
  Compressor compressor_;
};

void WiaWriter::build_layout() {
  is_rvz_ = opts_.rvz;
  disc_size_ = disc_.size();
  if (disc_size_ == 0) fail("disc reports size 0");
  is_wii_ = disc_.is_wii();

  disc_.seek(0);
  if (disc_.read(disc_head_.data(), kDiscHeadSize) != kDiscHeadSize) {
    fail("cannot read the disc header");
  }
  encrypted_ = disc_head_[0x61] == 0;

  std::vector<PartitionEntry> parts;
  if (is_wii_) {
    for (const PartitionEntry& p : disc_.partitions()) {
      if (p.has_hashes) parts.push_back(p);
    }
  }

  raw_data_.assign(1 + parts.size() * 2, RawDataEntry{});
  partitions_.assign(parts.size(), PartitionLayout{});
  raw_data_[0].offset = kDiscHeadSize;

  size_t raw_idx = 0;
  uint32_t group_idx = 0;
  const uint64_t chunk = opts_.chunk_size;

  for (size_t i = 0; i < parts.size(); ++i) {
    const PartitionEntry& p = parts[i];
    const uint64_t partition_start = static_cast<uint64_t>(p.start_sector) * kSectorSize;
    const uint64_t data_start = static_cast<uint64_t>(p.data_start_sector) * kSectorSize;
    const uint64_t partition_end = static_cast<uint64_t>(p.data_end_sector) * kSectorSize;

    // wit splits each partition after the FST, rounded up to 2 MiB.
    const uint64_t fst_end = disc_.partition_fst_end(p.index);
    const uint64_t management_end =
        std::min(data_start + align_up((fst_end / kSectorDataSize) * kSectorSize, kGroupSize),
                 partition_end);
    const uint32_t management_end_sector = static_cast<uint32_t>(management_end / kSectorSize);

    {
      RawDataEntry& cur = raw_data_[raw_idx];
      cur.size = partition_start - cur.offset;
      cur.group_index = group_idx;
      cur.num_groups = static_cast<uint32_t>((cur.size + chunk - 1) / chunk);
      group_idx += cur.num_groups;
      ++raw_idx;
    }
    {
      RawDataEntry& cur = raw_data_[raw_idx];
      cur.offset = partition_start;
      cur.size = data_start - partition_start;
      cur.group_index = group_idx;
      cur.num_groups = static_cast<uint32_t>((cur.size + chunk - 1) / chunk);
      group_idx += cur.num_groups;
      ++raw_idx;
    }

    PartitionLayout& layout = partitions_[i];
    layout.key = p.key;

    const uint32_t management_sectors = management_end_sector - p.data_start_sector;
    layout.data[0].first_sector = p.data_start_sector;
    layout.data[0].num_sectors = management_sectors;
    layout.data[0].group_index = group_idx;
    layout.data[0].num_groups =
        static_cast<uint32_t>((static_cast<uint64_t>(management_sectors) * kSectorSize + chunk - 1) /
                              chunk);
    group_idx += layout.data[0].num_groups;

    const uint32_t data_sectors = p.data_end_sector - management_end_sector;
    layout.data[1].first_sector = management_end_sector;
    layout.data[1].num_sectors = data_sectors;
    layout.data[1].group_index = group_idx;
    layout.data[1].num_groups =
        static_cast<uint32_t>((static_cast<uint64_t>(data_sectors) * kSectorSize + chunk - 1) /
                              chunk);
    group_idx += layout.data[1].num_groups;

    raw_data_[raw_idx].offset = partition_end;
  }

  {
    RawDataEntry& cur = raw_data_[raw_idx];
    cur.size = disc_size_ - cur.offset;
    cur.group_index = group_idx;
    cur.num_groups = static_cast<uint32_t>((cur.size + chunk - 1) / chunk);
    group_idx += cur.num_groups;
  }

  group_count_ = group_idx;
  // The tables are compressed in place, so reserve their worst case: a tiny
  // table can grow slightly and must still fit before the first group.
  const size_t raw_table_size = raw_data_.size() * kRawDataSize;
  const size_t group_table_size =
      static_cast<size_t>(is_rvz_ ? kRvzGroupSize : kWiaGroupSize) * group_count_;
  header_size_ = kFileHeaderSize + kDiscHeaderSize + kNkitHeaderSize +
                 partitions_.size() * kPartitionSize + raw_table_size + group_table_size +
                 compress_bound(compressor_.kind, raw_table_size) +
                 compress_bound(compressor_.kind, group_table_size);
  header_size_ = static_cast<size_t>(align_up(header_size_, 4));
}

GroupInfo WiaWriter::group_info(uint32_t index) const {
  const uint32_t sectors_per_chunk = opts_.chunk_size / kSectorSize;
  for (const PartitionLayout& p : partitions_) {
    for (const PartitionDataEntry& pd : p.data) {
      if (index < pd.group_index || index >= pd.group_index + pd.num_groups) continue;
      GroupInfo g;
      g.index = index;
      g.in_partition = true;
      g.sector = pd.first_sector + (index - pd.group_index) * sectors_per_chunk;
      const uint32_t end_sector = pd.first_sector + pd.num_sectors;
      g.num_sectors = std::min(end_sector - g.sector, sectors_per_chunk);
      g.size = g.num_sectors * kSectorDataSize;
      g.key = encrypted_ ? p.key.data() : nullptr;
      return g;
    }
  }
  for (const RawDataEntry& rd : raw_data_) {
    if (index < rd.group_index || index >= rd.group_index + rd.num_groups) continue;
    GroupInfo g;
    g.index = index;
    g.in_partition = false;
    g.sector = static_cast<uint32_t>(rd.offset / kSectorSize) +
               (index - rd.group_index) * sectors_per_chunk;
    const uint64_t sector_offset = static_cast<uint64_t>(g.sector) * kSectorSize;
    const uint64_t remaining = rd.offset + rd.size - sector_offset;
    g.size = static_cast<uint32_t>(std::min<uint64_t>(remaining, opts_.chunk_size));
    g.num_sectors = static_cast<uint32_t>((g.size + kSectorSize - 1) / kSectorSize);
    return g;
  }
  fail("group index out of range");
}

void WiaWriter::process_group(const GroupInfo& info, const std::vector<uint8_t>& disc_data,
                              std::vector<uint8_t>& block_data, GroupMeta& meta) {
  block_data.clear();
  meta = GroupMeta{};

  std::vector<uint8_t> group_data;
  std::vector<uint8_t> exceptions;
  if (info.in_partition) {
    if (info.size % kSectorDataSize != 0) fail("partition group size is not sector aligned");
    group_data.assign(info.size, 0);
    for (uint32_t i = 0; i < info.num_sectors; ++i) {
      const uint8_t* sector = disc_data.data() + static_cast<size_t>(i) * kSectorSize;
      uint8_t* out = group_data.data() + static_cast<size_t>(i) * kSectorDataSize;
      if (info.key != nullptr) {
        decrypt_sector_data(sector, out, info.key);
      } else {
        std::memcpy(out, sector + kHashSize, kSectorDataSize);
      }
    }
    // One exception list per 2 MiB of the chunk. Hash exceptions are never
    // generated, matching nod's writer.
    const size_t lists = (static_cast<size_t>(opts_.chunk_size) + 0x1FFFFF) / 0x200000;
    exceptions.assign(lists * 2, 0);
  } else {
    group_data.assign(disc_data.begin(), disc_data.begin() + info.size);
  }

  const bool exceptions_zero =
      std::all_of(exceptions.begin(), exceptions.end(), [](uint8_t b) { return b == 0; });
  const bool data_zero =
      std::all_of(group_data.begin(), group_data.end(), [](uint8_t b) { return b == 0; });
  if (exceptions_zero && data_zero) return;  // stored as an all-zero group

  // Compressed groups carry the exception lists inside the compressed stream
  // (unpadded); uncompressed groups store them first, padded to 4 bytes.
  const size_t exceptions_padded = static_cast<size_t>(align_up(exceptions.size(), 4));
  const size_t uncompressed_size = exceptions_padded + group_data.size();

  if (compressor_.kind != WiaCompression::None) {
    std::vector<uint8_t> plain;
    plain.reserve(exceptions.size() + group_data.size());
    plain.insert(plain.end(), exceptions.begin(), exceptions.end());
    plain.insert(plain.end(), group_data.begin(), group_data.end());
    const size_t bound =
        is_rvz_ ? opts_.chunk_size : compress_bound(compressor_.kind, opts_.chunk_size);
    if (compressor_.compress(plain.data(), plain.size(), bound)) {
      const size_t compressed_size = compressor_.buffer.size();
      // WIA always stores compressed groups; RVZ only when it actually helps.
      if (!is_rvz_ || static_cast<size_t>(align_up(compressed_size, 4)) < uncompressed_size) {
        block_data.assign(static_cast<size_t>(align_up(compressed_size, 4)), 0);
        std::memcpy(block_data.data(), compressor_.buffer.data(), compressed_size);
        meta.compressed = true;
        meta.data_size = static_cast<uint32_t>(compressed_size);
        Xxh64 hash;
        hash.update(block_data.data(), block_data.size());
        meta.data_hash = hash.value();
        return;
      }
    } else if (!is_rvz_) {
      fail("failed to compress group " + std::to_string(info.index));
    }
  }

  meta.data_size = static_cast<uint32_t>(uncompressed_size);
  block_data.assign(static_cast<size_t>(align_up(uncompressed_size, 4)), 0);
  std::memcpy(block_data.data(), exceptions.data(), exceptions.size());
  std::memcpy(block_data.data() + exceptions_padded, group_data.data(), group_data.size());
  Xxh64 hash;
  hash.update(block_data.data(), block_data.size());
  meta.data_hash = hash.value();
}

void WiaWriter::run(const std::string& out_path, const ProgressFn& progress) {
  compressor_.kind = opts_.compression;
  compressor_.level = opts_.level;

  build_layout();

  std::FILE* f = std::fopen(out_path.c_str(), "wb+");
  if (f == nullptr) fail("cannot create '" + out_path + "'");
  auto abort_write = [&](const std::string& msg) {
    std::fclose(f);
    std::remove(out_path.c_str());
    fail(msg);
  };

  std::vector<uint8_t> placeholder(header_size_, 0);
  if (std::fwrite(placeholder.data(), 1, placeholder.size(), f) != placeholder.size()) {
    abort_write("failed to write the initial header");
  }

  Crc32 crc;
  Sha1 sha1;
  Xxh64 xxh64;
  Md5 md5;

  const size_t group_entry_size = is_rvz_ ? kRvzGroupSize : kWiaGroupSize;
  std::vector<uint8_t> groups(static_cast<size_t>(group_count_) * group_entry_size, 0);
  std::unordered_map<uint64_t, uint32_t> seen;
  uint64_t file_position = header_size_;
  uint64_t processed = 0;

  std::vector<uint8_t> disc_data;
  std::vector<uint8_t> block_data;
  GroupMeta meta;

  for (uint32_t i = 0; i < group_count_; ++i) {
    const GroupInfo info = group_info(i);
    const size_t read_len =
        info.in_partition ? static_cast<size_t>(info.num_sectors) * kSectorSize : info.size;
    disc_data.assign(read_len, 0);
    disc_.seek(static_cast<uint64_t>(info.sector) * kSectorSize);
    const size_t got = disc_.read(disc_data.data(), read_len);
    if (got < read_len) std::fill(disc_data.begin() + got, disc_data.end(), 0);

    crc.update(disc_data.data(), disc_data.size());
    sha1.update(disc_data.data(), disc_data.size());
    xxh64.update(disc_data.data(), disc_data.size());
    md5.update(disc_data.data(), disc_data.size());
    processed += disc_data.size();

    process_group(info, disc_data, block_data, meta);

    if (file_position % 4 != 0) abort_write("file position is not 4-byte aligned");
    const uint32_t data_offset = static_cast<uint32_t>(file_position / 4);
    uint8_t* entry = groups.data() + static_cast<size_t>(i) * group_entry_size;
    put_be32(entry, data_offset);
    // Only RVZ records a compression flag; WIA groups are always compressed
    // when the disc uses a compression method.
    const uint32_t flag = (is_rvz_ && meta.compressed) ? kCompressedBit : 0u;
    put_be32(entry + 4, meta.data_size | flag);
    if (is_rvz_) put_be32(entry + 8, 0);  // RVZ packing is not used

    if (meta.data_size != 0) {
      const auto found = seen.find(meta.data_hash);
      if (found != seen.end()) {
        put_be32(entry, found->second);
      } else {
        seen.emplace(meta.data_hash, data_offset);
        if (std::fseek(f, static_cast<long>(file_position), SEEK_SET) != 0) {
          abort_write("seek failed");
        }
        if (std::fwrite(block_data.data(), 1, block_data.size(), f) != block_data.size()) {
          abort_write("failed to write group data");
        }
        file_position += block_data.size();
      }
    }

    if (progress) progress(processed, disc_size_);
  }

  Digests digests;
  digests.crc32 = crc.value();
  digests.md5 = md5.value();
  digests.sha1 = sha1.value();
  digests.xxh64 = xxh64.value();

  std::vector<uint8_t> raw_table(raw_data_.size() * kRawDataSize, 0);
  for (size_t i = 0; i < raw_data_.size(); ++i) {
    uint8_t* p = raw_table.data() + i * kRawDataSize;
    put_be64(p, raw_data_[i].offset);
    put_be64(p + 8, raw_data_[i].size);
    put_be32(p + 16, raw_data_[i].group_index);
    put_be32(p + 20, raw_data_[i].num_groups);
  }
  std::vector<uint8_t> part_table(partitions_.size() * kPartitionSize, 0);
  for (size_t i = 0; i < partitions_.size(); ++i) {
    uint8_t* p = part_table.data() + i * kPartitionSize;
    std::memcpy(p, partitions_[i].key.data(), 16);
    for (int d = 0; d < 2; ++d) {
      uint8_t* q = p + 16 + static_cast<size_t>(d) * 16;
      put_be32(q, partitions_[i].data[d].first_sector);
      put_be32(q + 4, partitions_[i].data[d].num_sectors);
      put_be32(q + 8, partitions_[i].data[d].group_index);
      put_be32(q + 12, partitions_[i].data[d].num_groups);
    }
  }

  auto compress_table = [&](const std::vector<uint8_t>& table) {
    if (compressor_.kind == WiaCompression::None) return table;
    const size_t bound = compress_bound(compressor_.kind, table.size() + 4096);
    if (!compressor_.compress(table.data(), table.size(), bound)) {
      abort_write("failed to compress the WIA/RVZ tables");
    }
    return compressor_.buffer;
  };
  const std::vector<uint8_t> compressed_raw = compress_table(raw_table);
  const std::vector<uint8_t> compressed_groups = compress_table(groups);

  const std::vector<uint8_t> nkit = build_nkit_header(disc_size_, digests);
  const std::vector<uint8_t> props = compression_props(compressor_.kind, compressor_.level);

  uint32_t header_offset = static_cast<uint32_t>(kFileHeaderSize + kDiscHeaderSize + nkit.size());
  const uint64_t partition_offset = header_offset;
  header_offset += static_cast<uint32_t>(part_table.size());
  const uint64_t raw_data_offset = header_offset;
  header_offset += static_cast<uint32_t>(compressed_raw.size());
  const uint64_t group_offset = header_offset;
  header_offset += static_cast<uint32_t>(compressed_groups.size());
  if (header_offset > header_size_) abort_write("header exceeds the reserved space");

  std::vector<uint8_t> header(kFileHeaderSize + kDiscHeaderSize, 0);
  std::memcpy(header.data(), is_rvz_ ? kRvzMagic : kWiaMagic, 4);
  put_be32(header.data() + 0x04, is_rvz_ ? kRvzVersion : kWiaVersion);
  put_be32(header.data() + 0x08, is_rvz_ ? kRvzWriteCompat : kWiaWriteCompat);
  put_be32(header.data() + 0x0C, static_cast<uint32_t>(kDiscHeaderSize));
  put_be64(header.data() + 0x24, disc_size_);
  put_be64(header.data() + 0x2C, file_position);

  uint8_t* disc = header.data() + kFileHeaderSize;
  put_be32(disc + 0x00, is_wii_ ? 2u : 1u);
  put_be32(disc + 0x04, static_cast<uint32_t>(compressor_.kind));
  put_be32(disc + 0x08, static_cast<uint32_t>(compressor_.level));
  put_be32(disc + 0x0C, opts_.chunk_size);
  std::memcpy(disc + 0x10, disc_head_.data(), kDiscHeadSize);
  put_be32(disc + 0x90, static_cast<uint32_t>(partitions_.size()));
  put_be32(disc + 0x94, static_cast<uint32_t>(kPartitionSize));
  put_be64(disc + 0x98, partition_offset);
  put_be32(disc + 0xB4, static_cast<uint32_t>(raw_data_.size()));
  put_be64(disc + 0xB8, raw_data_offset);
  put_be32(disc + 0xC0, static_cast<uint32_t>(compressed_raw.size()));
  put_be32(disc + 0xC4, group_count_);
  put_be64(disc + 0xC8, group_offset);
  put_be32(disc + 0xD0, static_cast<uint32_t>(compressed_groups.size()));
  disc[0xD4] = static_cast<uint8_t>(props.size());
  if (!props.empty()) std::memcpy(disc + 0xD5, props.data(), std::min<size_t>(props.size(), 7));

  const auto partition_hash = sha1_of(part_table.data(), part_table.size());
  std::memcpy(disc + 0xA0, partition_hash.data(), 20);
  const auto disc_hash = sha1_of(disc, kDiscHeaderSize);
  std::memcpy(header.data() + 0x10, disc_hash.data(), 20);
  const auto head_hash = sha1_of(header.data(), kFileHeaderSize - 20);
  std::memcpy(header.data() + 0x34, head_hash.data(), 20);

  std::vector<uint8_t> out;
  out.reserve(header_offset);
  out.insert(out.end(), header.begin(), header.end());
  out.insert(out.end(), nkit.begin(), nkit.end());
  out.insert(out.end(), part_table.begin(), part_table.end());
  out.insert(out.end(), compressed_raw.begin(), compressed_raw.end());
  out.insert(out.end(), compressed_groups.begin(), compressed_groups.end());
  if (out.size() != header_offset) abort_write("header size mismatch");

  if (std::fseek(f, 0, SEEK_SET) != 0) abort_write("seek failed");
  if (std::fwrite(out.data(), 1, out.size(), f) != out.size()) {
    abort_write("failed to write the final header");
  }
  if (std::fclose(f) != 0) fail("failed to finalise '" + out_path + "'");
}

}  // namespace

void write_wia_rvz(Disc& disc, const std::string& out_path, const WiaOptions& opts,
                   const ProgressFn& progress) {
  WiaWriter writer(disc, opts);
  writer.run(out_path, progress);
}

}  // namespace nintool
