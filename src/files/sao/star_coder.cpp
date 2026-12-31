#include "files/sao/star_coder.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>
#include <utility>

#include "core/hash.h"
#include "core/model/stretch_squash.h"
#include "files/sao/angles.h"

namespace silpack::sao {
namespace {

constexpr std::int64_t kUnitsPerDegree = 360000;
constexpr std::uint32_t kOtherMagnitude = 255;

constexpr CdfSymbolModel::Options kMotionOptions = {.bits = ProperMotionModel::kBits,
                                                    .distributions = 2,
                                                    .contexts = 2,
                                                    .sets1 = ProperMotionModel::kKinds,
                                                    .sets2 = ProperMotionModel::kSurprises};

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
  // The digit model indexes a fixed set of declination bands.
  if (star.declination < -kRightAngle || star.declination > kRightAngle)
    throw std::runtime_error("invalid SAO declination");
  codeMagnitude(star);
  codeSpectrum(star);
  codeMotion(star);
  codeLastDigits(star, digits);
  if (star.declination > kRightAngle || star.rightAscension > kFullCircle)
    throw std::runtime_error("invalid SAO position");
  std::move_backward(recent_.begin(), recent_.end() - 1, recent_.end());
  recent_[0] = star;
  known_ = std::min(known_ + 1, recent_.size());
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
    const float probability = squash(-std::min(size / meanStep_, 16.0f));
    const auto p = static_cast<BitProbability32>(static_cast<double>(probability) * 4294967296.0);
    gap = 2 * gap + coder_.codeBit(static_cast<int>((step >> b) & 1), p);
  }
  const float observation = std::min(static_cast<float>(gap), meanStep_ * 10.0f);
  meanStep_ = std::max(1.0f, meanStep_ + (observation - meanStep_) / 128);
  return gap;
}

// The catalog crosses the sky in ten-degree strips from north to south. At the
// end of a strip the right ascension wraps around. Other orders work too.
std::uint32_t StarCoder::codeDegree(const Star& star) {
  const auto degree = static_cast<std::uint32_t>((star.declination + kRightAngle) / kUnitsPerDegree);
  auto strip = static_cast<std::uint32_t>((recent_[0].declination + kRightAngle) / (10 * kUnitsPerDegree));
  if (strip && star.rightAscension + kFullCircle / 2 < recent_[0].rightAscension) --strip;
  if (!known_ || strip >= 18 || coder_.code(otherStrip_, degree / 10 != strip, {0})) {
    return coder_.code(otherDegree_, degree, {0});
  }

  if (strip != strip_) {
    // The same arc on the sky spans a longer interval in right ascension
    // near the poles. Carry the estimated density across adjacent strips.
    if (strip_ == strip + 1 && strip_ < 18) {
      const auto width = [](std::uint32_t band) { return cosine((band * 10.0 - 85) * kPi / 180); };
      meanStep_ *= static_cast<float>(width(strip_) / width(strip));
    }
    strip_ = strip;
    nearby_.fill(0.0);
    // A degree covers less sky near the poles. Start with counts in proportion to area.
    double area = 0.0;
    for (std::size_t i = 0; i < 10; ++i) {
      const double middle = static_cast<double>(strip * 10 + i) + 0.5 - 90;
      wholeStrip_[i] = cosine(middle * kPi / 180);
      area += wholeStrip_[i];
    }
    for (double& count : wholeStrip_) count *= 800 / area;
  }

  // A local count fades over 500 stars. Use the frequencies over the whole strip
  // as another 400 examples.
  double total = 0;
  for (double count : wholeStrip_) total += count;
  std::array<double, 11> sums{};
  for (std::size_t i = 0; i < 10; ++i) {
    sums[i + 1] = sums[i] + nearby_[i] + 400 * wholeStrip_[i] / total;
    nearby_[i] *= 0.998;
  }
  const auto place = coder_.codeWeighted(sums, static_cast<std::size_t>(degree % 10));
  nearby_[place] += 1;
  wholeStrip_[place] += 1;
  return static_cast<std::uint32_t>(strip * 10 + place);
}

void StarCoder::codePosition(Star& star) {
  const std::int64_t lastRa = recent_[0].rightAscension / 10;
  const auto step = codeStep(star.rightAscension / 10 - lastRa);
  if (step < -lastRa || step > kFullCircle / 10 - lastRa)
    throw std::runtime_error("invalid SAO right ascension");
  star.rightAscension = (lastRa + step) * 10;

  if (codeCompanion(star)) {
    degree_ = static_cast<std::uint64_t>(star.declination + kRightAngle) / kUnitsPerDegree;
    zone_ = degree_ / 5;
    return;
  }
  const auto fromPole = static_cast<std::uint32_t>(star.declination + kRightAngle);
  degree_ = codeDegree(star);
  zone_ = degree_ / 5;
  // The place within the degree is random.
  // There are 36,000 places, so code one of 1,125 equal groups, then five bits.
  // Build these sums and the companion peaks on first use. That keeps
  // 158,304 bytes of doubles out of the executable.
  struct Groups {
    std::array<double, kUnitsPerDegree / 320 + 1> sums;
    Groups() noexcept {
      for (std::size_t i = 0; i < sums.size(); ++i) sums[i] = static_cast<double>(i);
    }
  };
  static const Groups groups;
  const std::uint32_t tens = fromPole % kUnitsPerDegree / 10;
  const auto group = static_cast<std::int64_t>(coder_.codeWeighted(groups.sums, tens >> 5));
  const auto rest = coder_.codeEvenly(tens & 31, 5);
  star.declination =
      static_cast<std::int64_t>(degree_) * kUnitsPerDegree + (group * 32 + rest) * 10 - kRightAngle;
}

// Close doubles are more common than chance alignment would suggest. Once the
// right ascension is known, ask whether the declination is near a recent star.
bool StarCoder::codeCompanion(Star& star) {
  constexpr int kRadius = 30;           // arc seconds in either direction
  constexpr int kReach = 10 * kRadius;  // the last digit of the position is still unknown
  constexpr int kPlaces = 2 * kReach + 1;
  using Sums = std::array<double, kPlaces + 1>;
  // A uniform density of unrelated stars, plus a peak that falls off roughly
  // with the square of the distance. Tabulate the peak at each horizontal offset.
  struct Peaks {
    std::array<Sums, kRadius + 1> rows;
    Peaks() noexcept {
      for (std::size_t i = 0; i < rows.size(); ++i) {
        const double east = static_cast<double>(i);
        rows[i][0] = 0;
        for (std::size_t j = 0; j < kPlaces; ++j) {
          const double north = (static_cast<double>(j) - kReach) / 10;
          rows[i][j + 1] = rows[i][j] + 1 / (49 + east * east + north * north);
        }
      }
    }
  };
  static const Peaks peaks;

  companion_ = nullptr;
  for (std::size_t i = 0; i < known_; ++i) {
    const Star& near = recent_[i];
    const double scale = cosine(static_cast<double>(near.declination) * (kPi / 2) / kRightAngle);
    const double east = static_cast<double>(star.rightAscension - near.rightAscension) * 0.015 * scale;
    if (std::abs(east) > kRadius) continue;
    const Sums& peak = peaks.rows[static_cast<std::size_t>(std::abs(east) + 0.5)];

    // Pairs stand out in sparse parts of the sky, and for the brightest stars.
    const int mag = near.magnitude;
    const double strength = mag < 600    ? 6500
                            : mag < 750  ? 3500
                            : mag < 800  ? 2000
                            : mag < 900  ? 1100
                            : mag < 1000 ? 1800
                            : mag < 1200 ? 5500
                                         : 1700;
    const double weight = strength * std::clamp(meanStep_ * 0.15 * scale / 50, 0.3, 3.0);
    const double extra = weight * peak.back();
    const double probability = (kPlaces + extra) / (kUnitsPerDegree + extra);  // per 10-degree strip
    const auto center = (near.declination + kRightAngle) / 10 - kRightAngle / 10;
    const auto offset = star.declination / 10 - center;
    if (!coder_.codeBit(std::abs(offset) <= kReach,
                        static_cast<BitProbability32>(probability * 4294967296.0)))
      continue;

    Sums sums;
    for (std::size_t j = 0; j < sums.size(); ++j) sums[j] = static_cast<double>(j) + weight * peak[j];
    const auto index = coder_.codeWeighted(sums, static_cast<std::size_t>(offset + kReach));
    const auto delta = static_cast<std::int64_t>(index) - kReach;
    star.declination = (center + delta) * 10;
    const double north = static_cast<double>(delta) / 10;
    distance_ = static_cast<std::uint64_t>(std::sqrt(east * east + north * north) / 10);
    companion_ = &near;
    return true;
  }
  return false;
}

void StarCoder::codeSpectrum(Star& star) {
  if (companion_) {
    const auto mag = static_cast<std::uint64_t>(std::clamp((star.magnitude - 700) / 100, 0, 4));
    if (coder_.code(sameType_, star.spectrum == companion_->spectrum,
                    {0, distance_, companion_->spectrum[0], mag})) {
      star.spectrum = companion_->spectrum;
      return;
    }
  }
  // The star's brightness helps identify both its type and whether a catalog gave it one.
  const auto brightness = static_cast<std::uint64_t>(star.magnitude + 32768);
  const auto halfMagnitude = brightness / 50;
  // The spectrum mix at a given magnitude changes with Galactic latitude.
  const auto latitude = latitudeBand(star);
  std::uint8_t& letter = star.spectrum[0];
  letter = static_cast<std::uint8_t>(
      coder_.code(letter_, letter,
                  {zone_, degree_, 0, halfMagnitude, brightness / 10, hashOf({halfMagnitude, zone_}),
                   latitude, companion_ != nullptr, hashOf({halfMagnitude, latitude})}));
  std::uint8_t& digit = star.spectrum[1];
  digit = static_cast<std::uint8_t>(coder_.code(
      digit_, digit,
      {letter, hashOf({letter, zone_}), hashOf({letter, degree_}), hashOf({letter, halfMagnitude}),
       hashOf({letter, latitude}), zone_, hashOf({letter, brightness / 10})}));
}

void StarCoder::codeMagnitude(Star& star) {
  const bool isUsual = star.magnitude >= 0 && star.magnitude % 10 == 0 && star.magnitude / 10 < 255;
  // Split at magnitude 8.5 on the first bit. The remaining bits distinguish
  // stars of similar brightness within each half. Rotate the escape code too.
  constexpr std::uint32_t kShift = 128 - 85;
  const auto value = isUsual ? static_cast<std::uint32_t>(star.magnitude / 10) : kOtherMagnitude;
  const auto code = coder_.code(magnitude_, (value + kShift) & 255u, {zone_, degree_, 0});
  const auto tenths = (code - kShift) & 255u;
  const auto magnitude = tenths == kOtherMagnitude ? otherMagnitude_.code(coder_, star.magnitude)
                                                   : static_cast<std::int64_t>(tenths) * 10;
  if (!std::in_range<std::int16_t>(magnitude)) throw std::runtime_error("invalid SAO magnitude");
  star.magnitude = static_cast<std::int32_t>(magnitude);
}

// Small patches of sky show systematic errors even after conditioning on
// position and spectral type. Smooth the errors of earlier stars on a scale
// of 1.5 degrees. Give extra weight to very close pairs and stars of similar
// brightness, which are more likely to share a motion or measurement bias.
std::array<StarCoder::Error, 2> StarCoder::localErrors(const Neighbor& here) const {
  std::array<Error, 2> result{};
  double total = 18;  // prior weight of zero error
  const double scale = cosine(here.dec * kPi / 180);
  for (std::size_t i = 0; i < knownNeighbors_; ++i) {
    const Neighbor& other = neighbors_[i];
    const double down = other.dec - here.dec;
    const double across = (other.ra - here.ra) * scale;
    const double square = down * down + across * across;
    if (square > 16) continue;
    const double radius = 1 + square / (1.5 * 1.5);
    const double close = 1 + 4 / (1 + 300 * square);
    const double similar = std::abs(here.magnitude - other.magnitude) < 60 ? 1.5 : 0.5;
    const double weight = similar * close / (radius * radius);
    total += weight;
    for (std::size_t j = 0; j < result.size(); ++j) {
      result[j].shift += weight * other.errors[j].shift;
      result[j].tails += weight * other.errors[j].tails;
    }
  }
  for (Error& error : result) {
    error.shift *= 3 / total;
    error.tails *= 2.5 / total;
    // The two functions being weighted range from -1 to 1. Leave a
    // positive weight even if both corrections oppose the prediction.
    const double divisor = std::max(1.0, (std::abs(error.shift) + std::abs(error.tails)) / 0.9);
    error.shift /= divisor;
    error.tails /= divisor;
  }
  return result;
}

// An ordered motion occupies an interval of the predictor's cumulative
// distribution. A calibrated forecast is uniform on that scale. Correct
// its density by adding a multiple of each of the first two nonconstant
// Legendre polynomials. Their averages over an interval are exact, even
// when a common motion takes a wide interval.
StarCoder::Error StarCoder::codeComponent(CdfSymbolModel& model, SignedNumber& motion, Error correction) {
  const auto measure = [](double low, double width) {
    const double shift = 2 * low + width - 1;
    return Error{shift, (3 * shift * shift + width * width - 1) / 2};
  };
  const auto weight = [&](double low, double width) {
    const Error averages = measure(low, width);
    return 1 + correction.shift * averages.shift + correction.tails * averages.tails;
  };

  const auto code = ProperMotionModel::toCode(motion);
  std::uint32_t actual = 0;
  double low = 0;
  double width = 1;
  for (int b = model.bits() - 1; b >= 0; --b) {
    const double p = model.p1() / 4294967296.0;
    const double left = width * (1 - p);
    const double right = width * p;
    const double probability = p * weight(low + left, right) / weight(low, width);
    const auto scaled =
        static_cast<BitProbability32>(std::clamp(probability * 4294967296.0, 1.0, 4294967295.0));
    const int bit = coder_.codeBit(static_cast<int>((code >> b) & 1), scaled);
    model.update(bit);
    actual = (actual << 1) | static_cast<std::uint32_t>(bit);
    if (bit) low += left;
    width = bit ? right : left;
  }
  motion = ProperMotionModel::fromCode(actual);
  return measure(low, width);
}

void StarCoder::codeMotion(Star& star) {
  Neighbor here{static_cast<double>(star.rightAscension) / 240000,
                static_cast<double>(star.declination) / kUnitsPerDegree, star.magnitude};
  const auto correction = localErrors(here);
  motions_.begin(star, companion_);
  gradual_.begin(star, companion_);
  const auto code = [&](Coordinate coordinate, CdfSymbolModel& model, SignedNumber& motion) {
    model.begin({motions_.distribution(), gradual_.distribution()}, {0, degree_}, motions_.kind(),
                motions_.surprise());
    const auto index = static_cast<std::size_t>(coordinate);
    here.errors[index] = codeComponent(model, motion, correction[index]);
    motions_.learn(coordinate, motion);
    gradual_.learn(coordinate, motion);
  };
  code(Coordinate::kRightAscension, motionRa_, star.motionRa);
  code(Coordinate::kDeclination, motionDec_, star.motionDec);
  neighbors_[nextNeighbor_] = here;
  nextNeighbor_ = (nextNeighbor_ + 1) % neighbors_.size();
  knownNeighbors_ = std::min(knownNeighbors_ + 1, neighbors_.size());
}

void StarCoder::codeLastDigits(Star& star, std::array<int, 2> digits) {
  grid_.begin(star);
  const auto code = [&](Coordinate coordinate) {
    const auto which = static_cast<std::size_t>(coordinate);
    const int digit =
        lastDigit_.code(coder_, grid_.distribution(coordinate), coordinate, star, digits[which]);
    grid_.learn(coordinate, digit);
    return digit;
  };
  star.rightAscension += code(Coordinate::kRightAscension);
  star.declination += code(Coordinate::kDeclination);
}

}  // namespace silpack::sao
