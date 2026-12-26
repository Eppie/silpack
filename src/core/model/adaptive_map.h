#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/model/logistic.h"

namespace silpack {

// Learns how often a 1 follows each of a number of situations. Used on top of another
// statistic, to find out what it is really worth.
class AdaptiveMap {
 public:
  /// Probabilities stay between `floor` and 1 - `floor`.
  explicit AdaptiveMap(std::size_t size, float floor = 1.0f / 16384) : floor_(floor), entries_(size) {}

  void set(std::size_t i, float p) { entries_[i].p = p; }
  float p1(std::size_t i) const { return entries_[i].p; }
  float logitAt(std::size_t i) const { return logit(entries_[i].p); }

  void update(std::size_t i, int bit) {
    Entry& entry = entries_[i];
    entry.p += (static_cast<float>(bit) - entry.p) / (static_cast<float>(entry.count) + 1.5f);
    entry.p = std::clamp(entry.p, floor_, 1.0f - floor_);
    if (entry.count < kCountLimit) ++entry.count;
  }

 private:
  static constexpr std::uint16_t kCountLimit = 1023;

  struct Entry {
    float p = 0.5f;
    std::uint16_t count = 0;
  };
  float floor_;
  std::vector<Entry> entries_;
};

}  // namespace silpack
