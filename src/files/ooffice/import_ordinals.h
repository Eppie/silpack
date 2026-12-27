#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "core/symbols/symbol_coder.h"
#include "core/symbols/symbol_model.h"

namespace silpack::ooffice {

// An import entry may identify the function by a 16-bit number in its library.
// Nearby entries tend to use related numbers. A name or a null entry breaks the run.
class ImportOrdinals {
 public:
  std::optional<std::uint32_t> code(SymbolCoder& coder, std::uint32_t entry) {
    const bool ordinal = coder.code(kind_, (entry >> 16) == 0x8000, {0, recent_ & 7});
    recent_ = recent_ * 2 + ordinal;
    if (!ordinal) {
      first_ = true;
      return std::nullopt;
    }
    if (first_) {
      used_.assign(kCount, false);
      trend_.assign(kCount, 0);
      sums_.resize(kCount + 1);
    }
    // Start with a uniform density up to the largest ordinal encountered
    // in this library, with a decreasing tail beyond it. Add a peak around
    // the last entry and a moving average of peaks around recent entries.
    const double edge = std::max(256u, largest_);
    for (std::uint32_t i = 0; i < kCount; ++i) {
      const double scale = std::max(1.0, i / edge);
      double weight = 6.0 / (edge * scale * scale * scale * scale);
      if (!first_) {
        const double peak = 1.0 / (1 + (i > last_ ? i - last_ : last_ - i));
        trend_[i] = 0.8 * trend_[i] + 0.2 * peak;
        weight += 0.16 * peak + 1.5 * trend_[i];
        if (used_[i]) weight *= 0.001;
      }
      sums_[i + 1] = sums_[i] + weight;
    }
    last_ = static_cast<std::uint32_t>(coder.codeWeighted(sums_, entry & 0xFFFF));
    largest_ = first_ ? last_ : std::max(largest_, last_);
    first_ = false;
    used_[last_] = true;
    return 0x80000000u | last_;
  }

 private:
  static constexpr std::uint32_t kCount = 1u << 16;
  SymbolModel kind_{{.bits = 1, .contexts = 2}};
  std::uint32_t recent_ = 0;
  bool first_ = true;
  std::uint32_t last_ = 0, largest_ = 0;
  std::vector<double> sums_, trend_;
  std::vector<bool> used_;
};
}  // namespace silpack::ooffice
