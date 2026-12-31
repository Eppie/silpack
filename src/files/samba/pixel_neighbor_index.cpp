#include "files/samba/pixel_neighbor_index.h"

#include <algorithm>
#include <cstdlib>
#include <utility>

namespace silpack::samba {

PixelNeighborIndex::Matches PixelNeighborIndex::find(const Surroundings& surroundings,
                                                     std::span<const std::uint64_t, kKeys> keys) const {
  Matches best;
  std::array<std::uint32_t, kKeys * kPixelsPerKey> seen{};
  auto seenEnd = seen.begin();
  for (std::size_t i = 0; i < kKeys; ++i) {
    const Group& group = groups_[groupIndex(i, keys[i])];
    for (std::uint32_t age = 1; age <= std::min<std::uint32_t>(group.count, kPixelsPerKey); ++age) {
      const std::uint32_t pixel = group.pixels[(group.count - age) % kPixelsPerKey];
      if (std::find(seen.begin(), seenEnd, pixel) != seenEnd) continue;
      *seenEnd++ = pixel;
      const Surroundings& others = surroundings_[pixel];
      std::uint32_t sad = 0;
      for (std::size_t j = 0; j < others.size(); ++j) {
        sad += static_cast<std::uint32_t>(std::abs(int{surroundings[j]} - int{others[j]}));
      }
      Match match{shades_[pixel], sad};
      for (Match& better : best) {
        if (match.sad < better.sad) std::swap(match, better);
      }
    }
  }
  return best;
}

void PixelNeighborIndex::add(const Surroundings& surroundings, std::span<const std::uint64_t, kKeys> keys,
                             std::uint8_t shade) {
  for (std::size_t i = 0; i < kKeys; ++i) {
    Group& group = groups_[groupIndex(i, keys[i])];
    group.pixels[group.count++ % kPixelsPerKey] = static_cast<std::uint32_t>(shades_.size());
  }
  surroundings_.push_back(surroundings);
  shades_.push_back(shade);
}

}  // namespace silpack::samba
