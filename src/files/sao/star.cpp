#include "files/sao/star.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "files/sao/angles.h"

namespace silpack::sao {
namespace {

// The constants of the program that made the file. They must stay this inexact.
constexpr double kRadiansPerDegree = 0.0174532925199433;
constexpr double kSecondsPerRadian = 13750.987;     // of time
constexpr double kArcSecondsPerRadian = 206264.8;

/// Turns hours (or degrees), minutes and seconds into hours, with the rounding errors of the
/// original program. It got them as one number with the digits hh.mmssss and took that apart.
double toHours(std::int64_t units, std::int64_t unitsPerSecond) {
  const std::int64_t minutes = units / (60 * unitsPerSecond);
  const double seconds = static_cast<double>(units % (60 * unitsPerSecond)) / static_cast<double>(unitsPerSecond);
  const double digits =
      static_cast<double>(minutes / 60) + static_cast<double>(minutes % 60) / 100 + seconds / 10000;

  const double hour = std::floor(digits);
  const double rest = (digits - hour) * 100;
  const double minute = std::floor(rest + 1e-10);
  return hour + minute / 60 + (rest - minute) * 100 / 3600;
}

double rightAscension(std::int64_t units) { return toHours(units, 1000) * kRadiansPerDegree * 15; }
double declination(std::int64_t units) {
  const double size = toHours(std::abs(units), 100) * kRadiansPerDegree;
  return units < 0 ? -size : size;
}

double withSign(SignedNumber number) { return number.isMinusZero ? -0.0 : static_cast<double>(number.value); }
float motionRa(SignedNumber units) { return static_cast<float>(withSign(units) / 1e4 / kSecondsPerRadian); }
float motionDec(SignedNumber units) { return static_cast<float>(withSign(units) / 1e3 / kArcSecondsPerRadian); }

template <typename T>
T read(ByteView bytes, std::size_t at) {
  T value;
  std::memcpy(&value, bytes.data() + at, sizeof(T));
  return value;
}

template <typename T>
void write(T value, Bytes& output) {
  const auto* const bytes = reinterpret_cast<const std::uint8_t*>(&value);
  output.insert(output.end(), bytes, bytes + sizeof(T));
}

/// The nearest whole number, or nothing if it is not between -limit and limit.
std::optional<std::int64_t> toUnits(double value, std::int64_t limit) {
  const double rounded = std::floor(value + 0.5);
  if (!(std::abs(rounded) <= static_cast<double>(limit))) return {};
  return static_cast<std::int64_t>(rounded);
}

std::optional<SignedNumber> toSignedUnits(float value, double unitsPerRadian) {
  const auto units = toUnits(static_cast<double>(value) * unitsPerRadian, kMaxMotion);
  if (!units) return {};
  return SignedNumber{static_cast<std::int32_t>(*units), *units == 0 && std::signbit(value)};
}

}  // namespace

std::optional<Star> readStar(ByteView bytes) {
  if (bytes.size() < kStarSize) return {};
  const auto ra = toUnits(read<double>(bytes, 0) * (kFullCircle / (2 * kPi)), kFullCircle);
  const auto dec = toUnits(read<double>(bytes, 8) * (kRightAngle * 2 / kPi), kRightAngle);
  const auto raMotion = toSignedUnits(read<float>(bytes, 20), kSecondsPerRadian * 1e4);
  const auto decMotion = toSignedUnits(read<float>(bytes, 24), kArcSecondsPerRadian * 1e3);
  if (!ra || *ra < 0 || !dec || !raMotion || !decMotion) return {};

  Star star;
  star.rightAscension = *ra;
  star.declination = *dec;
  star.spectrum = {bytes[16], bytes[17]};
  star.magnitude = read<std::int16_t>(bytes, 18);
  star.motionRa = *raMotion;
  star.motionDec = *decMotion;

  Bytes written;
  writeStar(star, written);
  if (!std::equal(written.begin(), written.end(), bytes.begin())) return {};
  return star;
}

void writeStar(const Star& star, Bytes& output) {
  write(rightAscension(star.rightAscension), output);
  write(declination(star.declination), output);
  output.insert(output.end(), star.spectrum.begin(), star.spectrum.end());
  write(static_cast<std::int16_t>(star.magnitude), output);
  write(motionRa(star.motionRa), output);
  write(motionDec(star.motionDec), output);
}

}  // namespace silpack::sao
