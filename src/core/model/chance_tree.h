#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/memory.h"

namespace silpack {

// The chances of all values of a symbol, added up so that it is easy to tell how likely the next
// bit is after the ones so far. The number of values must be a power of 2.
class ChanceTree {
 public:
  void set(std::span<const float> chances) {
    nodes_.resize(chances.size() * 2);
    std::copy(chances.begin(), chances.end(), nodes_.begin() + static_cast<std::ptrdiff_t>(chances.size()));
    for (std::size_t half = chances.size() / 2; half > 0; half /= 2)
      addPairs(&nodes_[half * 2], &nodes_[half], half);
  }

  /// The chance of all values that begin with these bits, given after a leading 1.
  float startingWith(std::uint32_t bits) const { return nodes_[bits]; }

 private:
  static void addPairs(const float* __restrict from, float* __restrict to, std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) to[i] = from[2 * i] + from[2 * i + 1];
  }

  AlignedVector<float> nodes_;  // each is the sum of the two at twice its place and after that
};

}  // namespace silpack
