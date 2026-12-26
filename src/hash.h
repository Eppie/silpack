#pragma once

#include <cstdint>
#include <initializer_list>
#include <string_view>

namespace xmlpack {

/// Hashes several values into one. Order matters.
inline std::uint64_t hashOf(std::initializer_list<std::uint64_t> values) {
  std::uint64_t hash = 1;
  for (const std::uint64_t value : values) {
    hash = (hash ^ value) * 0x9E3779B97F4A7C15;  // 2^64 / golden ratio
    hash ^= hash >> 29;
  }
  return hash;
}

inline std::uint64_t hashText(std::string_view text) {
  std::uint64_t hash = 0;
  for (const char c : text) hash = hashOf({hash, static_cast<std::uint8_t>(c)});
  return hash;
}

}  // namespace xmlpack
