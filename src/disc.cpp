#include "nintool/disc.h"

#include <algorithm>
#include <cstring>

namespace nintool {

std::string nod_error() {
  const char* msg = nod_error_message();
  return msg != nullptr ? std::string(msg) : std::string("unknown error");
}

size_t read_exact(NodHandle* h, void* buf, size_t len) {
  auto* p = static_cast<uint8_t*>(buf);
  size_t total = 0;
  while (total < len) {
    const int64_t n = nod_read(h, p + total, len - total);
    if (n < 0) fail("read failed: " + nod_error());
    if (n == 0) break;
    total += static_cast<size_t>(n);
  }
  return total;
}

Disc::Disc(const std::string& path, NodPartitionEncryption encryption, uint32_t preloader_threads) {
  NodDiscOptions opts{};
  opts.partition_encryption = encryption;
  opts.preloader_threads = preloader_threads;

  NodHandle* handle = nullptr;
  const NodResult result = nod_disc_open(path.c_str(), &opts, &handle);
  if (result != NOD_RESULT_OK || handle == nullptr) {
    fail("cannot open '" + path + "': " + nod_error());
  }
  h_ = handle;
}

NodDiscHeader Disc::header() const {
  NodDiscHeader out{};
  if (nod_disc_header(h_, &out) != NOD_RESULT_OK) fail("cannot read disc header: " + nod_error());
  return out;
}

DiscMetaInfo Disc::meta() const {
  NodDiscMeta m{};
  if (nod_disc_meta(h_, &m) != NOD_RESULT_OK) fail("cannot read disc metadata: " + nod_error());

  DiscMetaInfo out;
  out.format = m.format;
  out.compression = m.compression.kind;
  out.level = m.compression.level;
  out.block_size = m.block_size;
  out.decrypted = m.decrypted;
  out.needs_hash_recovery = m.needs_hash_recovery;
  out.lossless = m.lossless;
  out.disc_size = m.disc_size;
  out.crc32 = m.crc32;
  out.xxh64 = m.xxh64;
  std::memcpy(out.md5.data(), m.md5, out.md5.size());
  std::memcpy(out.sha1.data(), m.sha1, out.sha1.size());

  out.has_crc32 = m.crc32 != 0;
  out.has_xxh64 = m.xxh64 != 0;
  out.has_md5 = std::any_of(out.md5.begin(), out.md5.end(), [](uint8_t b) { return b != 0; });
  out.has_sha1 = std::any_of(out.sha1.begin(), out.sha1.end(), [](uint8_t b) { return b != 0; });
  return out;
}

uint64_t Disc::size() const { return nod_disc_size(h_); }

bool Disc::is_wii() const {
  const NodDiscHeader h = header();
  return magic_eq(h.wii_magic, kWiiMagic);
}

std::vector<PartitionEntry> Disc::partitions() const {
  const size_t count = nod_disc_partitions(h_, nullptr, 0);
  std::vector<NodPartitionInfo> raw(count);
  if (count > 0) nod_disc_partitions(h_, raw.data(), raw.size());

  std::vector<PartitionEntry> out;
  out.reserve(count);
  for (const auto& p : raw) {
    PartitionEntry entry;
    entry.index = p.index;
    entry.kind = p.kind;
    entry.data_size = p.data_size;
    entry.start_sector = p.start_sector;
    entry.data_start_sector = p.data_start_sector;
    entry.data_end_sector = p.data_end_sector;
    entry.has_encryption = p.has_encryption;
    entry.has_hashes = p.has_hashes;
    std::memcpy(entry.key.data(), p.key, entry.key.size());
    out.push_back(entry);
  }

  // GameCube images have no partition table; the disc root acts as partition 0.
  if (out.empty() && !is_wii()) {
    PartitionEntry entry;
    entry.index = 0;
    entry.kind = NOD_PARTITION_KIND_DATA;
    entry.data_size = size();
    out.push_back(entry);
  }
  return out;
}

uint64_t Disc::partition_fst_end(uint32_t index) const {
  Partition part = open_partition(index);
  const PartitionBlobs blobs = part.blobs();
  if (blobs.boot.size() < 0x440) return 0;
  // BB2 lives at 0x420; Wii stores the FST offset and size shifted right by 2.
  const uint32_t fst_offset = read_be32(blobs.boot.data() + 0x424) * 4u;
  const uint32_t fst_size = read_be32(blobs.boot.data() + 0x428) * 4u;
  return static_cast<uint64_t>(fst_offset) + fst_size;
}

Partition Disc::open_partition(uint32_t index) const {
  NodHandle* handle = nullptr;
  if (nod_disc_open_partition(h_, index, nullptr, &handle) != NOD_RESULT_OK || handle == nullptr) {
    fail("cannot open partition " + std::to_string(index) + ": " + nod_error());
  }
  return Partition(handle);
}

Partition Disc::open_partition_kind(uint32_t kind) const {
  NodHandle* handle = nullptr;
  if (nod_disc_open_partition_kind(h_, kind, nullptr, &handle) != NOD_RESULT_OK || handle == nullptr) {
    fail("cannot open partition kind " + std::to_string(kind) + ": " + nod_error());
  }
  return Partition(handle);
}

size_t Disc::read(void* buf, size_t len) { return read_exact(h_, buf, len); }

void Disc::seek(uint64_t offset) {
  if (nod_seek(h_, static_cast<int64_t>(offset), 0) < 0) fail("seek failed: " + nod_error());
}

bool Partition::is_wii() const { return nod_partition_is_wii(h_); }

PartitionBlobs Partition::blobs() const {
  NodPartitionMeta m{};
  if (nod_partition_meta(h_, &m) != NOD_RESULT_OK) {
    fail("cannot read partition metadata: " + nod_error());
  }
  auto copy = [](const NodBlob& b) {
    return b.data != nullptr ? std::vector<uint8_t>(b.data, b.data + b.size) : std::vector<uint8_t>();
  };
  PartitionBlobs out;
  out.boot = copy(m.raw_boot);
  out.bi2 = copy(m.raw_bi2);
  out.apploader = copy(m.raw_apploader);
  out.dol = copy(m.raw_dol);
  out.fst = copy(m.raw_fst);
  out.ticket = copy(m.raw_ticket);
  out.tmd = copy(m.raw_tmd);
  out.cert_chain = copy(m.raw_cert_chain);
  out.h3_table = copy(m.raw_h3_table);
  return out;
}

FstTable Partition::fst() const {
  const PartitionBlobs b = blobs();
  if (b.fst.empty()) fail("partition has no file system table");
  return parse_fst(b.fst.data(), b.fst.size());
}

uint32_t Partition::find(const std::string& path, bool* is_dir, uint32_t* size) const {
  NodNodeKind kind = NOD_NODE_KIND_FILE;
  uint32_t length = 0;
  const uint32_t index = nod_partition_find_file(h_, path.c_str(), &kind, &length);
  if (index == NOD_FST_STOP) return UINT32_MAX;
  if (is_dir != nullptr) *is_dir = (kind == NOD_NODE_KIND_DIRECTORY);
  if (size != nullptr) *size = length;
  return index;
}

Handle Partition::open_file(uint32_t index) const {
  NodHandle* handle = nullptr;
  if (nod_partition_open_file(h_, index, &handle) != NOD_RESULT_OK || handle == nullptr) {
    fail("cannot open FST node " + std::to_string(index) + ": " + nod_error());
  }
  return Handle(handle);
}

}  // namespace nintool
