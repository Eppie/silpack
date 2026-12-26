#include "files/sao/star_coder.h"

#include "core/hash.h"

namespace silpack::sao {
namespace {

constexpr std::int64_t kUnitsPerDegree = 360000;
constexpr std::uint32_t kOtherMagnitude = 255;

/// Contexts of different kinds must not be mixed up when they share a model.
enum Kind : std::uint64_t { kRa, kDec };

}  // namespace

void StarCoder::code(Star& star) {
  codePosition(star);
  codeSpectrum(star);
  codeMagnitude(star);
  codeMotion(star);
  last_ = star;
}

void StarCoder::codePosition(Star& star) {
  star.rightAscension =
      last_.rightAscension + step_.code(coder_, star.rightAscension - last_.rightAscension);

  const auto hour = static_cast<std::uint64_t>(star.rightAscension / (kFullCircle / 24));
  const auto fromPole = static_cast<std::uint32_t>(star.declination + kRightAngle);
  degree_ = coder_.code(degreeModel_, fromPole / kUnitsPerDegree, {0, hour});
  zone_ = degree_ / 5;
  // The place within the degree is about as random as it looks: 360,000 = 2^19 at most.
  std::uint32_t rest = fromPole % kUnitsPerDegree;
  const std::uint32_t high = coder_.code(withinDegree_, rest >> 12, {0});
  rest = high << 12 | coder_.codeEvenly(rest & 0xFFF, 12);
  star.declination = static_cast<std::int64_t>(degree_) * kUnitsPerDegree + rest - kRightAngle;
}

void StarCoder::codeSpectrum(Star& star) {
  std::uint8_t& letter = star.spectrum[0];
  letter = static_cast<std::uint8_t>(coder_.code(letter_, letter, {zone_, degree_, 0}));
  std::uint8_t& digit = star.spectrum[1];
  digit = static_cast<std::uint8_t>(
      coder_.code(digit_, digit, {letter, hashOf({letter, zone_}), hashOf({letter, degree_})}));
}

void StarCoder::codeMagnitude(Star& star) {
  const bool isUsual = star.magnitude >= 0 && star.magnitude % 10 == 0 && star.magnitude / 10 < 255;
  const std::uint64_t letter = star.spectrum[0];
  const std::uint32_t tenths =
      coder_.code(magnitude_, isUsual ? static_cast<std::uint32_t>(star.magnitude / 10) : kOtherMagnitude,
                  {zone_, degree_, hashOf({zone_, letter}), hashOf({letter, star.spectrum[1]})});
  star.magnitude = tenths == kOtherMagnitude
                       ? static_cast<std::int32_t>(otherMagnitude_.code(coder_, star.magnitude))
                       : static_cast<std::int32_t>(tenths) * 10;
}

void StarCoder::codeMotion(Star& star) {
  const std::uint64_t letter = star.spectrum[0];
  const auto brightness = static_cast<std::uint64_t>(star.magnitude / 50);
  const auto code = [&](NumberModel& model, SignedNumber& motion, std::uint64_t kind) {
    motion.value = static_cast<std::int32_t>(
        model.code(coder_, motion.value, zone_, hashOf({letter, brightness})));
    motion.isMinusZero = motion.value == 0 && coder_.code(zeroSign_, motion.isMinusZero, {kind});
  };
  code(motionRa_, star.motionRa, kRa);
  code(motionDec_, star.motionDec, kDec);
}

}  // namespace silpack::sao
