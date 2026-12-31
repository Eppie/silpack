#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>

namespace silpack::samba {

// Equal odds for every bit leave the mixer's prediction unchanged.
inline constexpr auto kNeutralOdds = [] {
  std::array<float, 256> p{};
  p.fill(1.0f / 256);
  return p;
}();

// The mixer gets the spelling forecast separately. Give it only the
// change in odds for each bit. For example, the first bit compares
// the total probability of 0..127 with that of 128..255. Multiply
// the new odds by the old odds inverted, then normalize the result.
inline void correctOdds(std::span<const float> base, std::array<float, 256>& probabilities) {
  std::array<float, 512> old{}, adjusted{}, result{};
  for (std::size_t i = 0; i < 256; ++i) {
    old[i + 256] = base[i];
    adjusted[i + 256] = probabilities[i];
  }
  for (std::size_t i = 255; i > 0; --i) {
    old[i] = old[i * 2] + old[i * 2 + 1];
    adjusted[i] = adjusted[i * 2] + adjusted[i * 2 + 1];
  }
  result[1] = 1.0f;
  for (std::size_t i = 1; i < 256; ++i) {
    const float left = adjusted[2 * i] * old[2 * i + 1];
    const float right = adjusted[2 * i + 1] * old[2 * i];
    const float sum = left + right;
    const float fraction = sum > 1e-20f ? left / sum : 0.5f;
    result[2 * i] = result[i] * std::clamp(fraction, 0.01f, 0.99f);
    result[2 * i + 1] = result[i] - result[2 * i];
  }
  std::copy_n(result.begin() + 256, 256, probabilities.begin());
}

}  // namespace silpack::samba
