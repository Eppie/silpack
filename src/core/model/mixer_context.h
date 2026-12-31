#pragma once

#include <cstddef>
#include <functional>
#include <string_view>

namespace silpack {

// One way to tell situations apart when choosing a mixer's weights. Which inputs deserve
// trust depends on where we are, so a mixer keeps separate weights for each situation.
struct MixerContext {
  /// What to tell apart from bit to bit, on top of `value`. "Match" is the bit that the
  /// match models expect, if any.
  enum class Detail { kNone, kPosition, kBitsSoFar, kMatch, kMatchAndPosition, kMatchAndBitsSoFar };

  std::string_view name;
  std::size_t count;                   // value() is always less than this
  std::function<std::size_t()> value;  // asked once per byte
  Detail detail = Detail::kPosition;
};

}  // namespace silpack
