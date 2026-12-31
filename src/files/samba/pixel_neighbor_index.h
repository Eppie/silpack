#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/bytes.h"

namespace silpack::samba {

// Approximate nearest-neighbor search over neighborhoods of previously coded pixels.
// The four closest matches in the candidate buckets supply likely shades for the new pixel.
// Similarity uses the sum of absolute differences (SAD).
class PixelNeighborIndex {
 public:
  // The shades around a pixel. The important ones, which are the closest, occur repeatedly.
  using Surroundings = std::array<std::uint8_t, 32>;

  struct Match {
    static constexpr std::uint32_t kNone = ~std::uint32_t{0};
    std::uint8_t shade = 0;
    std::uint32_t sad = kNone;  // sum of absolute differences
  };
  static constexpr std::size_t kMatches = 4;
  using Matches = std::array<Match, kMatches>;

  static constexpr std::size_t kKeys = 3;
  /// Each key is a hash of what similar surroundings should have in common. This looks at the
  /// latest pixels that have one of the keys, and returns the best ones, starting with the
  /// very best.
  Matches find(const Surroundings& surroundings, std::span<const std::uint64_t, kKeys> keys) const;
  void add(const Surroundings& surroundings, std::span<const std::uint64_t, kKeys> keys, std::uint8_t shade);

 private:
  static constexpr int kKeyBits = 16;
  static constexpr std::size_t kPixelsPerKey = 32;
  // The latest pixels with one key.
  struct Group {
    std::array<std::uint32_t, kPixelsPerKey> pixels{};
    std::uint32_t count = 0;
  };
  static std::size_t groupIndex(std::size_t i, std::uint64_t key) { return (i << kKeyBits) + (key >> (64 - kKeyBits)); }

  std::vector<Group> groups_ = std::vector<Group>(kKeys << kKeyBits);
  std::vector<Surroundings> surroundings_;
  Bytes shades_;
};

}  // namespace silpack::samba
