#include "files/sao/source_grid.h"

#include <algorithm>
#include <cmath>

#include "core/attributes.h"
#include "core/model/float32x16.h"
#include "core/model/stretch_squash.h"
#include "files/sao/angles.h"

namespace silpack::sao {
namespace {

constexpr double kFirstYear = 2.0;  // before 1950
constexpr double kYearStep = 0.05;
constexpr double kEntryStep = 0.1;  // in units of the last digit

constexpr double kWideYearZone = 5.0;  // degrees
constexpr double kYearZone = 1.0;
constexpr double kCurveZone = 0.5;
constexpr std::size_t kZones = 19;  // per equinox
constexpr double kOlderShift = 36;  // additional years for the 1900 grid

// The southern observations change epoch at about -56 and -52 degrees.
// Keep these two groups separate when pooling evidence over a wider strip.
std::size_t wideBand(double dec) {
  if (dec >= -60 && dec < -56) return 5;
  if (dec >= -56 && dec < -52) return 6;
  return static_cast<std::size_t>((dec + 90) / kWideYearZone);
}

// Approximate dates suggested by undoing the proper motion and looking for
// a coarser grid. These only set the prior. Return zero for a uniform prior.
double initialYear(int dec) {
  if (dec >= -65 && dec < -56) return 1946;
  if (dec >= -56 && dec < -52) return 1938;
  if (dec >= -52 && dec < -40) return dec < -45 ? 1903 : 1900;
  if (dec >= -40 && dec < -35) return 1936;
  if (dec >= -35 && dec < -30) return 1932;
  if ((dec >= 30 && dec < 50) || (dec >= 60 && dec < 85)) return 1930;
  return 0;
}

// How much each piece of knowledge fades with every star, because it may no longer be true.
constexpr float kYearDrift = 0.02f;       // the year is one step more or less
constexpr float kForgetWideYear = 0.05f;  // it is something else entirely
constexpr float kAdoptWideYear = 0.25f;   // it is what the wider zone says
constexpr float kForgetYear = 0.001f;
constexpr float kEntryDrift = 0.03f;
constexpr float kCurveDrift = 0.05f;
constexpr float kForgetCorrection = 1.2e-4f;

constexpr float kDoubt = 0.1f;            // added to all chances before learning from them
constexpr double kMaxSpreadTotal = 4000;  // stars. More are forgotten gradually

template <typename Probabilities>
void normalize(Probabilities& probabilities) {
  float sum = 0.0f;
  for (const float x : probabilities) sum += x;
  const float scale = 1.0f / sum;
  for (float& x : probabilities) x *= scale;
}

/// Splits an offset, in steps, from its multiples of 10 units.
std::size_t toSteps(double units, std::size_t stepsPerDigit) {
  const double rest = units - 10 * std::floor(units / 10);
  return static_cast<std::size_t>(rest * static_cast<double>(stepsPerDigit) + 0.5) % (10 * stepsPerDigit);
}

/// A chance for each offset that is highest for 0 and falls off on both sides.
template <typename Offsets>
void fillWithPeak(Offsets& offsets, double stepsPerDigit, double width, double height, double floor) {
  const std::size_t n = offsets.size();
  for (std::size_t i = 0; i < n; ++i) {
    const double distance = static_cast<double>(std::min(i, n - i)) / stepsPerDigit / width;
    offsets[i] = static_cast<typename Offsets::value_type>(
        floor + height * static_cast<double>(exponential(static_cast<float>(-distance * distance / 2))));
  }
}

/// Moves some of each chance to the ones next to it.
template <typename Probabilities>
void drift(Probabilities& probabilities, float share, bool wrapsAround) {
  const std::size_t n = probabilities.size();
  const float first = probabilities[0];
  float previous = wrapsAround ? probabilities[n - 1] : 0.0f;
  for (std::size_t i = 0; i < n; ++i) {
    const float next = i + 1 < n ? probabilities[i + 1] : wrapsAround ? first : 0.0f;
    const float current = probabilities[i];
    probabilities[i] = current * (1.0f - 2 * share) + share * (previous + next);
    previous = current;
  }
}

// The weights of the offsets, seen from any place: the one at `i` gets the weight of the
// distance from there to the place. A second copy makes each rotation contiguous.
template <typename T, std::size_t N>
class FromPlace {
 public:
  explicit FromPlace(const std::array<T, N>& weights) {
    for (std::size_t i = 0; i < 2 * N; ++i) repeated_[i] = weights[(2 * N - i) % N];
  }
  const T* operator()(std::size_t place) const { return &repeated_[N - place]; }

 private:
  std::array<T, 2 * N> repeated_;
};

// Convolve two distributions of offsets, or correlate them to infer one
// offset from their sum. A second copy makes each rotation contiguous, so
// the inner loop can update several offsets at once, in the same order.
template <std::size_t N>
std::array<float, N> combine(const std::array<float, N>& a, const std::array<float, N>& b, bool infer) {
  static_assert(N % Float32x4::kSize == 0);
  std::array<float, 2 * N> repeated;
  std::copy(b.begin(), b.end(), repeated.begin());
  std::copy(b.begin(), b.end(), repeated.begin() + N);
  constexpr std::size_t kLarge = N / Float32x16::kSize;
  constexpr std::size_t kSmall = N % Float32x16::kSize / Float32x4::kSize;
  std::array<Float32x16, kLarge> large;
  std::array<Float32x4, kSmall> small;
  large.fill(Float32x16::zero());
  small.fill(Float32x4::zero());
  for (std::size_t i = 0; i < N; ++i) {
    if (a[i] == 0.0f) continue;
    const float* const from = &repeated[infer ? i : N - i];
    for (std::size_t j = 0; j < kLarge; ++j) {
      large[j] = large[j].plusProduct(Float32x16::all(a[i]), Float32x16::load(from + j * Float32x16::kSize));
    }
    for (std::size_t j = 0; j < kSmall; ++j) {
      small[j] = small[j].plusProduct(
          Float32x4::all(a[i]), Float32x4::load(from + kLarge * Float32x16::kSize + j * Float32x4::kSize));
    }
  }
  std::array<float, N> result;
  for (std::size_t j = 0; j < kLarge; ++j) large[j].store(&result[j * Float32x16::kSize]);
  for (std::size_t j = 0; j < kSmall; ++j)
    small[j].store(&result[kLarge * Float32x16::kSize + j * Float32x4::kSize]);
  return result;
}

// A small change of angle, given its tangent. In the strip where we use this
// the changes are under 0.01 radians, so four terms suffice.
double smallAngle(double t) {
  const double square = t * t;
  return t * (1 - square * (1.0 / 3 - square * (1.0 / 5 - square / 7)));
}

// Newcomb precession from the 1950 equinox to 1900. Rotate around the pole,
// tilt the equator, and rotate around the new pole. Return just the changes
// in the two coordinates, in their respective units of the last digit.
std::array<double, 2> precession(double ra, double dec) {
  constexpr double arc = kPi / 648000;
  constexpr double century = -0.5;
  constexpr double first = (2304.25 + 1.396 * 0.5 + (0.302 + 0.018 * century) * century) * century * arc;
  constexpr double last = first + 0.791 * century * century * arc;
  constexpr double tilt = (2004.682 - 0.853 * 0.5 - (0.426 + 0.042 * century) * century) * century * arc;
  constexpr double across = 0.015 * arc;
  constexpr double down = 0.01 * arc;
  const double angle = ra * across + first;
  const double turn = std::floor(angle / kPi + 0.5);
  const double sign = turn == 1 ? -1.0 : 1.0;
  const double x = sign * cosine(angle - turn * kPi);
  const double y = sign * sine(angle - turn * kPi);
  const double z = sine(dec * down);
  const double radius = cosine(dec * down);
  const double newX = cosine(tilt) * x - sine(tilt) * z / radius;
  const double newZ = sine(tilt) * radius * x + cosine(tilt) * z;
  const double newRadius = std::sqrt(1 - newZ * newZ);
  const double deltaRa = smallAngle(y * (x - newX) / (x * newX + y * y));
  const double deltaDec = smallAngle((radius * newZ - z * newRadius) / (z * newZ + radius * newRadius));
  return {(first + deltaRa + last) / across, deltaDec / down};
}

// The catalog rounded twice. Several integer multiples of 2^-31 radians
// per year give the same printed motion. Use their midpoint, keeping the
// two signs of zero separate. Return the change in last digits per year.
double motionCenter(SignedNumber motion, double scale) {
  const auto [value, negative] = motion;
  const double lower = value != 0 || negative ? value - 0.5 : 0.0;
  const double upper = value != 0 || !negative ? value + 0.5 : 0.0;
  const double first = std::ceil(lower * scale);
  const double last = std::ceil(upper * scale) - 1;
  return (first + last) / (20 * scale);
}

}  // namespace

void SourceGrid::DigitDistribution::set(const std::array<float, 10>& probabilities) {
  float total = 0.0f;
  for (const float probability : probabilities) total += probability;
  float sum = 0.0f;
  for (std::size_t i = 0; i < 10; ++i) {
    below_[i] = sum / total;
    sum += probabilities[i];
  }
}

SILPACK_MINSIZE SourceGrid::SourceGrid()
    : zones_(2 * kZones),
      wideYears_(static_cast<std::size_t>(180 / kWideYearZone) + 1, Years(kYears, 1.0f / kYears)),
      years_(static_cast<std::size_t>(180 / kYearZone) + 1, Years(kYears, 1.0f / kYears)) {
  for (int dec = -90; dec < 90; ++dec) {
    const double date = initialYear(dec);
    if (date == 0) continue;
    const double center = 1950 - date - (date < 1920 ? kOlderShift : 0);
    Years& prior = years_[static_cast<std::size_t>(dec + 90)];
    for (std::size_t i = 0; i < kYears; ++i) {
      const double distance = (kFirstYear + static_cast<double>(i) * kYearStep - center) / 0.5;
      prior[i] = 0.001f + exponential(static_cast<float>(std::max(-30.0, -distance * distance / 2)));
    }
    normalize(prior);
    wideYears_[wideBand(dec)] = prior;
  }
  // A weak preference for a close fit helps a new region of sky where
  // few stars have yet supplied evidence about the errors.
  fillWithPeak(prior_, kStepsPerDigit, std::sqrt(0.5), 0.15, kDoubt);
  Offsets curve;
  fillWithPeak(curve, kStepsPerDigit, 2.0, 1.0, 1e-3);
  normalize(curve);
  Spread spread;
  fillWithPeak(spread.weights, kStepsPerDigit, 1.0, 5.0, 1.0);
  for (const double weight : spread.weights) spread.total += weight;
  for (std::size_t i = 0; i < 2; ++i) {
    curves_[i].assign(static_cast<std::size_t>(180 / kCurveZone) + 1, curve);
    spreads_[i].assign(2 * kZones * kKinds, spread);
  }
}

void SourceGrid::begin(const Star& star) {
  double ra = static_cast<double>(star.rightAscension);
  double dec = static_cast<double>(star.declination);
  position_ = {ra, dec};
  constexpr double perUnit = 2147483648.0 * kPi / (180 * 3600000.0);
  motion_ = {motionCenter(star.motionRa, 1.5 * perUnit), motionCenter(star.motionDec, perUnit)};
  // In this southern strip the spacing becomes visible in coordinates for
  // 1900. Estimate the old position to look up the correction in that grid.
  // The same range of observation dates now starts 36 years further back.
  baseShift_ = {};
  const double catalogDec = dec / 360000.0;
  const bool older = catalogDec >= -52 && catalogDec < -40;
  if (older) {
    const auto [across, down] = motion_;
    ra -= 50 * across;
    dec -= 50 * down;
    const auto change = precession(ra, dec);
    ra += change[0];
    dec += change[1];
    baseShift_ = {kOlderShift * across - change[0], kOlderShift * down - change[1]};
  }
  const double fromEquator = dec / 360000.0;
  degrees_ = fromEquator + 90;
  const std::int32_t magnitude = star.magnitude;
  kind_ = static_cast<std::size_t>(magnitude < 650   ? 0
                                   : magnitude < 750 ? 1
                                   : magnitude < 800 ? 2
                                                     : 3) *
              2 +
          (star.spectrum[0] == ' ');

  // A table entry is for the hour and the 10 degrees around it.
  // A correction in the old equinox is unrelated to one for 1950.
  zoneIndex_ = static_cast<std::size_t>(degrees_ / 10 + 0.5) + (older ? kZones : 0);
  zone_ = &zones_[zoneIndex_];
  const auto hour = static_cast<int>(ra / (kFullCircle / 24) + 0.5);
  if (zone_->hour != hour) {
    zone_->hour = hour;
    zone_->entryDec.fill(1.0f / kOffsets);
    zone_->entryRa.resize(kEntries);
    for (std::size_t i = 0; i < kEntries; ++i) {
      const double entry = (static_cast<double>(i) - kEntries / 2) * kEntryStep / 8;
      zone_->entryRa[i] = static_cast<float>(1 / (1 + entry * entry));
    }
    normalize(zone_->entryRa);
  }
  const double perArc = 1 / std::max(0.02, cosine(fromEquator * kPi / 180));
  for (std::size_t i = 0; i < kEntries; ++i) {
    shiftOfEntry_[i] = toSteps((static_cast<double>(i) - kEntries / 2) * kEntryStep * perArc, kStepsPerDigit);
  }

  wide_ = &wideYears_[wideBand(catalogDec)];
  narrow_ = &years_[static_cast<std::size_t>((catalogDec + 90) / kYearZone)];
  for (std::size_t i = 0; i < kYears; ++i) {
    float& wide = (*wide_)[i];
    float& narrow = (*narrow_)[i];
    wide = wide * (1.0f - kForgetWideYear) + kForgetWideYear / kYears;
    narrow = narrow * (1.0f - kAdoptWideYear - kForgetYear) + kAdoptWideYear * wide + kForgetYear / kYears;
  }
}

const DiscreteDistribution& SourceGrid::distribution(Coordinate coordinate) {
  const auto which = static_cast<std::size_t>(coordinate);
  const Offsets& curve = curves_[which][static_cast<std::size_t>(degrees_ / kCurveZone)];
  spread_ = &spreads_[which][zoneIndex_ * kKinds + kind_];

  if (coordinate == Coordinate::kRightAscension) {
    entryShift_.fill(0.0f);
    for (std::size_t i = 0; i < kEntries; ++i) entryShift_[shiftOfEntry_[i]] += zone_->entryRa[i];
  } else {
    entryShift_ = zone_->entryDec;
  }
  yearShift_.fill(0.0f);
  const double motion = motion_[which];
  for (std::size_t i = 0; i < kYears; ++i) {
    const double years = kFirstYear + static_cast<double>(i) * kYearStep;
    shiftOfYear_[i] = toSteps(baseShift_[which] + motion * years, kStepsPerDigit);
    yearShift_[shiftOfYear_[i]] += (*narrow_)[i];
  }

  // Add up the independent offsets.
  correction_ = combine(entryShift_, curve, false);
  total_ = combine(yearShift_, correction_, false);

  // DigitModel counts how many points on the 2^-26 radian grid give each
  // last digit. Locate that digit at the midpoint of the same points.
  constexpr double perHundredth = 67108864.0 / (57.2957795 * 360000.0);
  const double unit = perHundredth * (which == 0 ? 1.5 : 1.0);
  for (std::size_t i = 0; i < places_.size(); ++i) {
    const double angle = (position_[which] + static_cast<double>(i)) * unit;
    const double first = std::floor(angle - 0.5 * unit) + 1;
    const double last = std::floor(angle + 0.5 * unit);
    const double mid = (first + last) / 2;
    places_[i] = toSteps(static_cast<double>(i) + (mid - angle) / unit, kStepsPerDigit);
  }
  Offsets weights;
  std::ranges::transform(spread_->weights, weights.begin(), [](double w) { return static_cast<float>(w); });
  const FromPlace weightsFrom(weights);
  std::array<float, 10> probabilities;
  for (std::size_t digit = 0; digit < 10; ++digit) {
    probabilities[digit] = dotProduct(total_.data(), weightsFrom(places_[digit]), kOffsets);
  }
  distribution_.set(probabilities);
  return distribution_;
}

void SourceGrid::learn(Coordinate coordinate, int digit) {
  const auto which = static_cast<std::size_t>(coordinate);
  Offsets& curve = curves_[which][static_cast<std::size_t>(degrees_ / kCurveZone)];
  const std::size_t actual = places_[static_cast<std::size_t>(digit)];

  // How well each total offset explains the digit.
  Offsets fit;
  std::array<double, kOffsets> share;
  double shares = 0;
  const FromPlace weightsFrom(spread_->weights);
  const FromPlace priorsFrom(prior_);
  const double* const weights = weightsFrom(actual);
  const float* const priors = priorsFrom(actual);
  const double scale = kOffsets / spread_->total;
  for (std::size_t i = 0; i < kOffsets; ++i) {
    // Bright stars rarely follow the coarse grid. Learn their error
    // distribution but give them less influence over dates and offsets.
    fit[i] = static_cast<float>(weights[i] * scale) + priors[i] + (kind_ < 4 ? 10.0f : 0.0f);
    share[i] = static_cast<double>(total_[i]) * weights[i];
  }
  for (const double s : share) shares += s;

  // From that, how well each value of one part explains it, given what is known about the others.
  const Offsets fitOfYear = combine(correction_, fit, true);
  const Offsets fitOfCorrection = combine(yearShift_, fit, true);
  const Offsets fitOfEntry = combine(curve, fitOfCorrection, true);
  const Offsets fitOfCurve = combine(entryShift_, fitOfCorrection, true);

  for (Years* years : {wide_, narrow_}) {
    for (std::size_t i = 0; i < kYears; ++i) (*years)[i] *= fitOfYear[shiftOfYear_[i]];
    normalize(*years);
    if (coordinate == Coordinate::kDeclination) drift(*years, kYearDrift, false);
  }

  for (std::size_t i = 0; i < kOffsets; ++i) curve[i] *= fitOfCurve[i];
  normalize(curve);
  drift(curve, kCurveDrift, true);
  for (float& x : curve) x += kForgetCorrection;

  if (coordinate == Coordinate::kRightAscension) {
    Array<float>& entry = zone_->entryRa;
    for (std::size_t i = 0; i < kEntries; ++i) entry[i] *= fitOfEntry[shiftOfEntry_[i]];
    normalize(entry);
    drift(entry, kEntryDrift, false);
    for (float& x : entry) x += kForgetCorrection * kOffsets / kEntries;
  } else {
    Offsets& entry = zone_->entryDec;
    for (std::size_t i = 0; i < kOffsets; ++i) entry[i] *= fitOfEntry[i];
    normalize(entry);
    drift(entry, kEntryDrift, true);
    for (float& x : entry) x += kForgetCorrection;
  }

  // A printed digit covers ten grid cells. Share the evidence over half
  // that width so neighboring offsets can learn from the same observations.
  for (std::size_t i = 0; i < kOffsets; ++i) {
    const std::size_t center = (actual + kOffsets - i) % kOffsets;
    const double mass = share[i] / (5 * shares);
    for (std::size_t j = 0; j < 5; ++j) spread_->weights[(center + kOffsets - 2 + j) % kOffsets] += mass;
  }
  spread_->total += 1;
  if (spread_->total > kMaxSpreadTotal) {
    for (double& weight : spread_->weights) weight *= 0.5;
    spread_->total *= 0.5;
  }
}

}  // namespace silpack::sao
