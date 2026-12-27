#include "files/sao/star_coder.h"

#include <algorithm>
#include <bit>
#include <cmath>

#include "core/hash.h"
#include "core/model/logistic.h"
#include "files/sao/angles.h"

namespace silpack::sao {
namespace {

constexpr std::int64_t kUnitsPerDegree = 360000;
constexpr std::uint32_t kOtherMagnitude = 255;

constexpr GuidedModel::Options kMotionOptions = {.bits = MotionModel::kBits,
                                                 .expectations = MotionModel::kExpectations,
                                                 .contexts = 2,
                                                 .sets1 = MotionModel::kKinds,
                                                 .sets2 = MotionModel::kSurprises};

// Absolute latitude in the Galaxy, in bands that are narrower near its plane. Some
// types of stars are much more common there, and what we can see tends to be fainter.
// The Galactic north pole is at 192.25 and 27.4 degrees in the 1950 coordinate system.
std::uint64_t latitudeBand(const Star& star) {
  constexpr double kPole = 27.4 * kPi / 180;
  const double dec = static_cast<double>(star.declination) * (kPi / 2) / kRightAngle;
  const double hourAngle =
      static_cast<double>(star.rightAscension) * (2 * kPi) / kFullCircle - 192.25 * kPi / 180;
  const double half = hourAngle * 0.5;
  const double s = sine(half < -kPi / 2 ? -kPi - half : half);
  const double height = sine(dec) * sine(kPole) + cosine(dec) * cosine(kPole) * (1 - 2 * s * s);
  return static_cast<std::uint64_t>(std::sqrt(std::abs(height)) * 9);
}

}  // namespace

StarCoder::StarCoder(SymbolCoder& coder)
    : coder_(coder), motionRa_(kMotionOptions), motionDec_(kMotionOptions) {}

void StarCoder::code(Star& star) {
  // The last digits of the position come last. Until then, the star must not have them, or the
  // compressor would base predictions on something that the decompressor does not know yet.
  const std::array<int, 2> digits = {static_cast<int>(star.rightAscension % 10),
                                     static_cast<int>((star.declination + kRightAngle) % 10)};
  star.rightAscension -= digits[0];
  star.declination -= digits[1];
  codePosition(star);
  codeMagnitude(star);
  codeSpectrum(star);
  codeMotion(star);
  codeLastDigits(star, digits);
  last_ = star;
}

// Stars are nearly in order in each strip of sky. Random positions with a slowly changing
// density give geometric gaps. Their binary digits are independent: setting bit b multiplies
// the likelihood by exp(-2^b / meanStep_), whatever the other bits.
std::int64_t StarCoder::codeStep(std::int64_t step) {
  if (coder_.code(backwards_, step < 0, {0})) return reverseStep_.code(coder_, step);

  std::int64_t gap = 0;
  constexpr int kBits = static_cast<int>(std::bit_width(static_cast<std::uint64_t>(kFullCircle / 10)));
  for (int b = kBits - 1; b >= 0; --b) {
    const float size = static_cast<float>(1 << b);
    const float chance = logistic(-std::min(size / meanStep_, 16.0f));
    const auto p = static_cast<Probability>(static_cast<double>(chance) * 4294967296.0);
    gap = 2 * gap + coder_.codeBit(static_cast<int>((step >> b) & 1), p);
  }
  const float observation = std::min(static_cast<float>(gap), meanStep_ * 10.0f);
  meanStep_ = std::max(1.0f, meanStep_ + (observation - meanStep_) / 100);
  return gap;
}

void StarCoder::codePosition(Star& star) {
  const std::int64_t lastRa = last_.rightAscension / 10;
  star.rightAscension = (lastRa + codeStep(star.rightAscension / 10 - lastRa)) * 10;

  const auto hour = static_cast<std::uint64_t>(star.rightAscension / (kFullCircle / 24));
  const auto fromPole = static_cast<std::uint32_t>(star.declination + kRightAngle);
  degree_ = coder_.code(degreeModel_, fromPole / kUnitsPerDegree, {0, hour});
  zone_ = degree_ / 5;
  // The place within the degree is random.
  // There are 36,000 places, so code one of 1,125 equal groups, then five bits.
  static constexpr auto kGroups = [] {
    std::array<double, kUnitsPerDegree / 320 + 1> sums{};
    for (std::size_t i = 0; i < sums.size(); ++i) sums[i] = static_cast<double>(i);
    return sums;
  }();
  const std::uint32_t tens = fromPole % kUnitsPerDegree / 10;
  const auto group = static_cast<std::int64_t>(coder_.codeWeighted(kGroups, tens >> 5));
  const auto rest = coder_.codeEvenly(tens & 31, 5);
  star.declination =
      static_cast<std::int64_t>(degree_) * kUnitsPerDegree + (group * 32 + rest) * 10 - kRightAngle;
}

void StarCoder::codeSpectrum(Star& star) {
  // The star's brightness helps identify both its type and whether a catalog gave it one.
  const auto brightness = static_cast<std::uint64_t>(star.magnitude + 32768);
  const auto halfMagnitude = brightness / 50;
  std::uint8_t& letter = star.spectrum[0];
  letter = static_cast<std::uint8_t>(coder_.code(letter_, letter,
                                                 {zone_, degree_, 0, halfMagnitude, brightness / 10,
                                                  hashOf({halfMagnitude, zone_}), latitudeBand(star)}));
  std::uint8_t& digit = star.spectrum[1];
  digit = static_cast<std::uint8_t>(coder_.code(
      digit_, digit,
      {letter, hashOf({letter, zone_}), hashOf({letter, degree_}), hashOf({letter, halfMagnitude})}));
}

void StarCoder::codeMagnitude(Star& star) {
  const bool isUsual = star.magnitude >= 0 && star.magnitude % 10 == 0 && star.magnitude / 10 < 255;
  const std::uint32_t tenths =
      coder_.code(magnitude_, isUsual ? static_cast<std::uint32_t>(star.magnitude / 10) : kOtherMagnitude,
                  {zone_, degree_, 0});
  star.magnitude = tenths == kOtherMagnitude
                       ? static_cast<std::int32_t>(otherMagnitude_.code(coder_, star.magnitude))
                       : static_cast<std::int32_t>(tenths) * 10;
}

void StarCoder::codeMotion(Star& star) {
  motions_.begin(star);
  const auto code = [&](Coordinate coordinate, GuidedModel& model, SignedNumber& motion) {
    const auto expect = [&](std::size_t which) { return motions_.expect(coordinate, which); };
    model.begin({expect(0), expect(1), expect(2)}, {0, degree_}, motions_.kind(), motions_.surprise());
    motion = MotionModel::fromCode(coder_.codeWith(model, MotionModel::toCode(motion)));
    motions_.learn(coordinate, motion);
  };
  code(Coordinate::kRightAscension, motionRa_, star.motionRa);
  code(Coordinate::kDeclination, motionDec_, star.motionDec);
}

void StarCoder::codeLastDigits(Star& star, std::array<int, 2> digits) {
  grid_.begin(star);
  const auto code = [&](Coordinate coordinate) {
    const auto which = static_cast<std::size_t>(coordinate);
    const int digit = lastDigit_.code(coder_, grid_.expect(coordinate), coordinate, star, digits[which]);
    grid_.learn(coordinate, digit);
    return digit;
  };
  star.rightAscension += code(Coordinate::kRightAscension);
  star.declination += code(Coordinate::kDeclination);
}

}  // namespace silpack::sao
