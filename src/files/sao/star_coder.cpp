#include "files/sao/star_coder.h"

#include "core/hash.h"

namespace silpack::sao {
namespace {

constexpr std::int64_t kUnitsPerDegree = 360000;
constexpr std::size_t kDegrees = 181;
constexpr std::uint32_t kOtherMagnitude = 255;

constexpr GuidedModel::Options kMotionOptions = {.bits = MotionModel::kBits,
                                                 .expectations = MotionModel::kExpectations,
                                                 .contexts = 2,
                                                 .sets1 = MotionModel::kKinds,
                                                 .sets2 = MotionModel::kSurprises};

}  // namespace

StarCoder::StarCoder(SymbolCoder& coder)
    : coder_(coder),
      motionRa_(kMotionOptions),
      motionDec_(kMotionOptions),
      lastDigit_({.bits = 4, .sets1 = 2 * SourceGrid::kKinds, .sets2 = 2 * kDegrees}) {}

void StarCoder::code(Star& star) {
  // The last digits of the position come last. Until then, the star must not have them, or the
  // compressor would base predictions on something that the decompressor does not know yet.
  const std::array<int, 2> digits = {static_cast<int>(star.rightAscension % 10),
                                     static_cast<int>((star.declination + kRightAngle) % 10)};
  star.rightAscension -= digits[0];
  star.declination -= digits[1];
  codePosition(star);
  codeSpectrum(star);
  codeMagnitude(star);
  codeMotion(star);
  codeLastDigits(star, digits);
  last_ = star;
}

void StarCoder::codePosition(Star& star) {
  const std::int64_t lastRa = last_.rightAscension / 10;
  star.rightAscension = (lastRa + step_.code(coder_, star.rightAscension / 10 - lastRa)) * 10;

  const auto hour = static_cast<std::uint64_t>(star.rightAscension / (kFullCircle / 24));
  const auto fromPole = static_cast<std::uint32_t>(star.declination + kRightAngle);
  degree_ = coder_.code(degreeModel_, fromPole / kUnitsPerDegree, {0, hour});
  zone_ = degree_ / 5;
  // The place within the degree is random.
  std::uint32_t tens = fromPole % kUnitsPerDegree / 10;
  const std::uint32_t high = coder_.code(withinDegree_, tens >> 9, {0});
  tens = high << 9 | coder_.codeEvenly(tens & 0x1FF, 9);
  star.declination = static_cast<std::int64_t>(degree_) * kUnitsPerDegree + tens * 10 - kRightAngle;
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
    lastDigit_.begin({&grid_.expect(coordinate)}, {}, which * SourceGrid::kKinds + grid_.kind(),
                     which * kDegrees + degree_);
    const auto digit =
        static_cast<int>(coder_.codeWith(lastDigit_, static_cast<std::uint32_t>(digits[which])));
    grid_.learn(coordinate, digit);
    return digit;
  };
  star.rightAscension += code(Coordinate::kRightAscension);
  star.declination += code(Coordinate::kDeclination);
}

}  // namespace silpack::sao
