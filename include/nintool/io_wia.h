#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace nintool {

class Disc;

// Compression identifiers as stored in the WIA/RVZ disc header.
enum class WiaCompression : uint32_t {
  None = 0,
  Bzip2 = 2,
  Lzma = 3,
  Lzma2 = 4,
  Zstd = 5,
};

struct WiaOptions {
  bool rvz = true;
  uint32_t chunk_size = 0x20000;
  WiaCompression compression = WiaCompression::Zstd;
  int level = 0;  // format default, already resolved by the caller
};

// Called after each group with the number of disc bytes processed so far.
using ProgressFn = std::function<void(uint64_t done, uint64_t total)>;

// Writes a WIA or RVZ container. Wii partition data is stored decrypted with
// the per-sector hashes stripped; the reader re-encrypts and regenerates them.
void write_wia_rvz(Disc& disc, const std::string& out_path, const WiaOptions& opts,
                   const ProgressFn& progress);

}  // namespace nintool
