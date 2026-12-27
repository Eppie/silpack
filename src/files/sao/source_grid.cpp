#include "files/sao/source_grid.h"

#include <algorithm>
#include <cmath>

#include "core/model/logistic.h"
#include "files/sao/angles.h"

namespace silpack::sao {
namespace {

constexpr double kFirstYear = 2.0;   // before 1950
constexpr double kYearStep = 0.05;
constexpr double kEntryStep = 0.1;   // in units of the last digit

constexpr double kWideYearZone = 5.0;  // degrees
constexpr double kYearZone = 1.0;
constexpr double kCurveZone = 0.5;

// How much each piece of knowledge fades with every star, because it may no longer be true.
constexpr float kYearDrift = 0.04f;       // the year is one step more or less
constexpr float kForgetWideYear = 0.05f;  // it is something else entirely
constexpr float kAdoptWideYear = 0.25f;   // it is what the wider zone says
constexpr float kForgetYear = 0.001f;
constexpr float kEntryDrift = 0.01f;
constexpr float kCurveDrift = 0.02f;
constexpr float kForgetCorrection = 3e-4f;

constexpr float kDoubt = 0.005f;           // added to all chances before learning from them
constexpr double kMaxSpreadTotal = 4000;  // stars. More are forgotten gradually

template <typename Chances>
void normalize(Chances& chances) {
  float sum = 0.0f;
  for (const float x : chances) sum += x;
  const float scale = 1.0f / sum;
  for (float& x : chances) x *= scale;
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
template <typename Chances>
void drift(Chances& chances, float share, bool wrapsAround) {
  const std::size_t n = chances.size();
  const float first = chances[0];
  float previous = wrapsAround ? chances[n - 1] : 0.0f;
  for (std::size_t i = 0; i < n; ++i) {
    const float next = i + 1 < n ? chances[i + 1] : wrapsAround ? first : 0.0f;
    const float current = chances[i];
    chances[i] = current * (1.0f - 2 * share) + share * (previous + next);
    previous = current;
  }
}

}  // namespace

void SourceGrid::DigitExpectation::set(const std::array<float, 10>& chances) {
  float total = 0.0f;
  for (const float chance : chances) total += chance;
  float sum = 0.0f;
  for (std::size_t i = 0; i < 10; ++i) {
    below_[i] = sum / total;
    sum += chances[i];
  }
}

SourceGrid::SourceGrid()
    : zones_(19),
      wideYears_(static_cast<std::size_t>(180 / kWideYearZone) + 1, Years(kYears, 1.0f / kYears)),
      years_(static_cast<std::size_t>(180 / kYearZone) + 1, Years(kYears, 1.0f / kYears)) {
  Offsets curve;
  fillWithPeak(curve, kStepsPerDigit, 2.0, 1.0, 1e-3);
  normalize(curve);
  Spread spread;
  fillWithPeak(spread.weights, kStepsPerDigit, 1.0, 5.0, 1.0);
  for (const double weight : spread.weights) spread.total += weight;
  for (std::size_t i = 0; i < 2; ++i) {
    curves_[i].assign(static_cast<std::size_t>(180 / kCurveZone) + 1, curve);
    spreads_[i].assign(19 * kKinds, spread);
  }
}

void SourceGrid::begin(const Star& star) {
  const double fromEquator = static_cast<double>(star.declination) / 360000.0;
  degrees_ = fromEquator + 90;
  motion_ = {star.motionRa, star.motionDec};
  const std::int32_t magnitude = star.magnitude;
  kind_ = static_cast<std::size_t>(magnitude < 650 ? 0 : magnitude < 750 ? 1 : magnitude < 800 ? 2 : 3) * 2 +
          (star.spectrum[0] == ' ');

  // A table entry is for the hour and the 10 degrees around it.
  const auto zone = static_cast<std::size_t>(degrees_ / 10 + 0.5);
  zone_ = &zones_[zone];
  const auto hour = static_cast<int>(static_cast<double>(star.rightAscension) / (kFullCircle / 24) + 0.5);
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

  wide_ = &wideYears_[static_cast<std::size_t>(degrees_ / kWideYearZone)];
  narrow_ = &years_[static_cast<std::size_t>(degrees_ / kYearZone)];
  for (std::size_t i = 0; i < kYears; ++i) {
    float& wide = (*wide_)[i];
    float& narrow = (*narrow_)[i];
    wide = wide * (1.0f - kForgetWideYear) + kForgetWideYear / kYears;
    narrow = narrow * (1.0f - kAdoptWideYear - kForgetYear) + kAdoptWideYear * wide + kForgetYear / kYears;
  }
}

const Expectation& SourceGrid::expect(Coordinate coordinate) {
  const auto which = static_cast<std::size_t>(coordinate);
  const Offsets& curve = curves_[which][static_cast<std::size_t>(degrees_ / kCurveZone)];
  spread_ = &spreads_[which][static_cast<std::size_t>(degrees_ / 10 + 0.5) * kKinds + kind_];

  if (coordinate == Coordinate::kRightAscension) {
    entryShift_.fill(0.0f);
    for (std::size_t i = 0; i < kEntries; ++i) entryShift_[shiftOfEntry_[i]] += zone_->entryRa[i];
  } else {
    entryShift_ = zone_->entryDec;
  }
  yearShift_.fill(0.0f);
  const double motion = static_cast<double>(motion_[which].value) / 10;
  for (std::size_t i = 0; i < kYears; ++i) {
    shiftOfYear_[i] = toSteps(motion * (kFirstYear + static_cast<double>(i) * kYearStep), kStepsPerDigit);
    yearShift_[shiftOfYear_[i]] += (*narrow_)[i];
  }

  // Add up the independent offsets.
  const auto sumOf = [](const Offsets& a, const Offsets& b) {
    Offsets sum{};
    for (std::size_t i = 0; i < kOffsets; ++i) {
      if (a[i] == 0.0f) continue;
      for (std::size_t j = 0; j < kOffsets; ++j) sum[(i + j) % kOffsets] += a[i] * b[j];
    }
    return sum;
  };
  correction_ = sumOf(entryShift_, curve);
  total_ = sumOf(yearShift_, correction_);

  std::array<float, 10> chances{};
  for (std::size_t digit = 0; digit < 10; ++digit) {
    double sum = 0;
    for (std::size_t i = 0; i < kOffsets; ++i) {
      sum += static_cast<double>(total_[i]) * spread_->weights[(digit * kStepsPerDigit + kOffsets - i) % kOffsets];
    }
    chances[digit] = static_cast<float>(sum);
  }
  expectation_.set(chances);
  return expectation_;
}

void SourceGrid::learn(Coordinate coordinate, int digit) {
  const auto which = static_cast<std::size_t>(coordinate);
  Offsets& curve = curves_[which][static_cast<std::size_t>(degrees_ / kCurveZone)];
  const std::size_t actual = static_cast<std::size_t>(digit) * kStepsPerDigit;

  // How well each total offset explains the digit.
  Offsets fit;
  std::array<double, kOffsets> share;
  double shares = 0;
  for (std::size_t i = 0; i < kOffsets; ++i) {
    const double weight = spread_->weights[(actual + kOffsets - i) % kOffsets];
    fit[i] = static_cast<float>(weight / spread_->total * kOffsets) + kDoubt;
    share[i] = static_cast<double>(total_[i]) * weight;
    shares += share[i];
  }

  // From that, how well each value of one part explains it, given what is known about the others.
  const auto fitGiven = [](const Offsets& known, const Offsets& fitOfSum) {
    Offsets result{};
    for (std::size_t i = 0; i < kOffsets; ++i) {
      for (std::size_t j = 0; j < kOffsets; ++j) result[i] += known[j] * fitOfSum[(i + j) % kOffsets];
    }
    return result;
  };
  const Offsets fitOfYear = fitGiven(correction_, fit);
  const Offsets fitOfCorrection = fitGiven(yearShift_, fit);
  const Offsets fitOfEntry = fitGiven(curve, fitOfCorrection);
  const Offsets fitOfCurve = fitGiven(entryShift_, fitOfCorrection);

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
    std::vector<float>& entry = zone_->entryRa;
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

  for (std::size_t i = 0; i < kOffsets; ++i) {
    spread_->weights[(actual + kOffsets - i) % kOffsets] += share[i] / shares;
  }
  spread_->total += 1;
  if (spread_->total > kMaxSpreadTotal) {
    for (double& weight : spread_->weights) weight *= 0.5;
    spread_->total *= 0.5;
  }
}

}  // namespace silpack::sao
