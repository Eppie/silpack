#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "core/bytes.h"

namespace silpack::sao {

enum class Coordinate { kRightAscension, kDeclination };

/// A small number whose zero has a sign. The file has zeros of both kinds.
struct SignedNumber {
  std::int32_t value = 0;
  bool isMinusZero = false;

  bool operator==(const SignedNumber&) const = default;
};

// One star. The file has its position in radians and its motion in radians per year, but all
// of these came from a printed catalog. Here they are as printed, in whole numbers of the last
// digit.
struct Star {
  std::int64_t rightAscension = 0;  // in 0.001 s, from 0 to 24 h
  std::int64_t declination = 0;     // in 0.01", from -90 to 90 degrees
  std::array<std::uint8_t, 2> spectrum{};
  std::int32_t magnitude = 0;  // in 0.01
  SignedNumber motionRa;       // in 0.0001 s per year
  SignedNumber motionDec;      // in 0.001" per year
};

inline constexpr std::int64_t kFullCircle = 24 * 3600 * 1000;  // in units of right ascension
inline constexpr std::int64_t kRightAngle = 90 * 3600 * 100;   // in units of declination
inline constexpr std::int32_t kMaxMotion = 8191;

inline constexpr std::size_t kStarSize = 28;  // bytes

/// Reads the star that takes up the first kStarSize bytes. Returns nothing if writeStar() would not
/// produce exactly the same bytes.
std::optional<Star> readStar(ByteView bytes);

void writeStar(const Star& star, Bytes& output);

}  // namespace silpack::sao
