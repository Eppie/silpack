#pragma once

#include <cstdint>

namespace silpack {

// One step of the 32-bit linear congruential generator used for weight initialization
// and training replay. Unsigned wraparound keeps the sequence identical during decoding.
constexpr std::uint32_t nextLcg32(std::uint32_t state) {
  return state * 1664525u + 1013904223u;
}

}  // namespace silpack
