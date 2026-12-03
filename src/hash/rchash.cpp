#include "nintool/hash.h"

#include "nintool/disc.h"

namespace nintool {

// RetroAchievements hashes are defined per platform by rcheevos
// (rc_hash_gc / rc_hash_wii). Reproducing them requires the exact region list
// and hashing order from that implementation; until it is ported this reports
// that the algorithm is unavailable rather than returning a wrong value.
bool rc_hash(const Disc& disc, std::string& out, std::string& why_not) {
  out.clear();
  why_not = disc.is_wii() ? "rcHash for Wii discs is not implemented yet"
                          : "rcHash for GameCube discs is not implemented yet";
  return false;
}

}  // namespace nintool
