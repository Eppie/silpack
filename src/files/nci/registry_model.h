#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <unordered_map>

#include "core/symbols/symbol_coder.h"

namespace silpack::nci {

// Parts of the catalog use nearby registry numbers. Mix the distribution
// over the whole catalog with several ranges around recent serials.
class RegistryModel {
 public:
  int code(SymbolCoder& coder, int serial) {
    // At most eight decimal digits after removing the check digit.
    // The leading one distinguishes prefixes of different lengths.
    double mass = 1;
    int prefix = 1;
    int low = 0;
    for (int half = 1 << 26; half; half /= 2) {
      const int mid = low + half;
      // The leading bits are well sampled. Most longer prefixes are rare,
      // so pull their estimates toward equal odds.
      const double prior = half >= (1 << 18) ? 0.5 : half < 64 ? 1.0 : 8.0;
      auto& counts = counts_[prefix];
      const double left = counts[0] + prior;
      const double right = counts[1] + prior;
      const double base = left / (left + right);
      const double lower = mass * base + nearby(low, mid);
      const double upper = mass * (1 - base) + nearby(mid, mid + half);
      const double probability = std::clamp(upper / (lower + upper), 1e-7, 1.0 - 1e-7);
      const int bit = coder.codeBit(serial >= mid, static_cast<BitProbability32>(probability * 4294967296.0));
      prefix = prefix * 2 + bit;
      ++counts[static_cast<std::size_t>(bit)];
      if (bit) low = mid;
      mass *= bit ? 1 - base : base;
    }
    std::move_backward(recent_.begin(), recent_.end() - 1, recent_.end());
    recent_[0] = low;
    return low;
  }

 private:
  double nearby(int low, int high) const {
    double result = 0;
    // Each previous serial contributes uniform distributions with different
    // widths. Only their overlap with the current interval counts.
    double share = 0.02;
    for (const int serial : recent_) {
      if (!serial) break;
      for (int radius : {1, 8, 64, 512, 4096, 32768, 262144}) {
        const int width = std::min(high, serial + radius + 1) - std::max(low, serial - radius);
        if (width > 0) result += share * width / (2 * radius + 1);
      }
      share *= 0.5;
    }
    return result;
  }

  std::unordered_map<int, std::array<unsigned, 2>> counts_;
  std::array<int, 8> recent_{};
};

}  // namespace silpack::nci
