#include "files/sao/motion_model.h"

#include <algorithm>
#include <cmath>

#include "files/sao/angles.h"

namespace silpack::sao {
namespace {

constexpr std::int32_t kZero = 1 << (MotionModel::kBits - 1);

constexpr double kFirstWidth = 25.0;
constexpr double kTail = 6.0;             // how much less far-off values count
constexpr double kMaxExamples = 3000.0;   // for a width. Older ones are forgotten gradually
constexpr double kPriorExamples = 6.0;    // how much a more general width counts
constexpr double kRidge = 20.0;           // keeps the weights of a flow small at first
constexpr int kSolveEvery = 64;
constexpr double kMaxShapeTotal = 60000.0;

constexpr std::size_t kLetters = MotionModel::kKinds;
constexpr std::size_t kDigits = 11;
constexpr std::size_t kBrightnesses = 12;
constexpr std::size_t kBands = 37;

std::size_t letterOf(std::uint8_t letter) {
  switch (letter) {
    case 'B': return 1;
    case 'A': return 2;
    case 'F': return 3;
    case 'G': return 4;
    case 'K': return 5;
    case 'M': return 6;
    case ' ': return 7;
    default: return 0;
  }
}

}  // namespace

std::uint32_t MotionModel::toCode(SignedNumber motion) {
  return static_cast<std::uint32_t>(kZero + motion.value - (motion.value < 0 || motion.isMinusZero));
}

SignedNumber MotionModel::fromCode(std::uint32_t code) {
  const std::int32_t fromZero = static_cast<std::int32_t>(code) - kZero;
  return {.value = fromZero + (fromZero < 0), .isMinusZero = fromZero == -1};
}

double MotionModel::Flow::at(const Terms& terms) const {
  double sum = 0;
  for (std::size_t i = 0; i < kTerms; ++i) sum += weights[i] * terms[i];
  return sum;
}

void MotionModel::Flow::learn(const Terms& terms, double target, double importance) {
  for (std::size_t i = 0; i < kTerms; ++i) {
    const double scaled = terms[i] * importance;
    for (std::size_t j = 0; j <= i; ++j) products[i][j] += scaled * terms[j];
    targets[i] += scaled * target;
  }
  if (++examples % kSolveEvery == 0) solve();
}

// Solves products * weights = targets, by splitting the matrix into a triangular one times its
// mirror image.
void MotionModel::Flow::solve() {
  std::array<Terms, kTerms> l{};
  for (std::size_t i = 0; i < kTerms; ++i) {
    for (std::size_t j = 0; j <= i; ++j) {
      double sum = products[i][j] + (i == j ? kRidge : 0.0);
      for (std::size_t k = 0; k < j; ++k) sum -= l[i][k] * l[j][k];
      l[i][j] = i == j ? std::sqrt(sum) : sum / l[j][j];
    }
  }
  for (std::size_t i = 0; i < kTerms; ++i) {
    double sum = targets[i];
    for (std::size_t k = 0; k < i; ++k) sum -= l[i][k] * weights[k];
    weights[i] = sum / l[i][i];
  }
  for (std::size_t i = kTerms; i-- > 0;) {
    double sum = weights[i];
    for (std::size_t k = i + 1; k < kTerms; ++k) sum -= l[k][i] * weights[k];
    weights[i] = sum / l[i][i];
  }
}

MotionModel::Shape::Shape() {
  for (std::size_t i = 0; i < kBins; ++i) {
    // A distribution with long tails to start with.
    const double position = (static_cast<double>(i) + 0.5) / (kBins / 2) - 1;
    const double x = position / (1 - std::abs(position));
    const double density = 1 / ((1 + x * x / kTail) * (1 + x * x / kTail));
    weights_[i] = 100 * density / ((1 - std::abs(position)) * (1 - std::abs(position))) + 0.1;
  }
  addUp();
}

void MotionModel::Shape::addUp() {
  total_ = 0;
  for (const double weight : weights_) total_ += weight;
  double sum = 0;
  for (std::size_t i = 0; i < kBins; ++i) {
    below_[i] = static_cast<float>(sum / total_);
    sum += weights_[i];
  }
  below_[kBins] = 1.0f;
}

double MotionModel::Shape::toBins(double x) { return (x / (1 + std::abs(x)) + 1) * (kBins / 2); }

float MotionModel::Shape::below(double x) const {
  const double position = toBins(x);
  const auto bin = std::min(static_cast<std::size_t>(position), kBins - 1);
  const auto rest = static_cast<float>(position - static_cast<double>(bin));
  return below_[bin] + (below_[bin + 1] - below_[bin]) * rest;
}

void MotionModel::Shape::learn(double x) {
  // The value and its mirror image, each spread over the bins around it.
  for (const double side : {x, -x}) {
    const auto bin = static_cast<std::ptrdiff_t>(toBins(side));
    for (std::ptrdiff_t i = -1; i <= 1; ++i) {
      const auto at = static_cast<std::size_t>(std::clamp<std::ptrdiff_t>(bin + i, 0, kBins - 1));
      weights_[at] += i == 0 ? 0.25 : 0.125;
    }
  }
  if (total_ > kMaxShapeTotal) {
    for (double& weight : weights_) weight *= 0.5;
  }
  addUp();
}

float MotionModel::MotionExpectation::below(std::int32_t code) const {
  // Each number stands for everything that is rounded to it. For the two zeros, that is only half
  // as much.
  const std::int32_t fromZero = code - kZero;
  const double edge = fromZero > 0 ? fromZero - 0.5 : fromZero == 0 ? 0.0 : fromZero + 0.5;
  // The counts of motions fit two rounds of rounding, first in units of 2^-31
  // radians per year, then to one of the decimal numbers in the file. Count the
  // integers that would round to less than the code. An exact zero is positive.
  constexpr double kPerThousandth = 2147483648.0 * kPi / (180 * 3600000.0);
  const double steps = kPerThousandth * (unit != 1.0 ? 1.5 : 1.0);
  const double boundary = (std::ceil(edge * steps) - 0.5) / steps;
  return shape->below((boundary * unit - center) / width);
}

MotionModel::MotionModel() {
  for (std::size_t i = 0; i < 2; ++i) {
    byKind_[i].resize(kLetters);
    byStar_[i].resize(kLetters * kDigits * kBrightnesses);
    byPlace_[i].resize(kLetters * kBands);
  }
  bySurprise_.resize(kLetters * kSurprises);
}

void MotionModel::begin(const Star& star) {
  kind_ = letterOf(star.spectrum[0]);
  const std::uint8_t digit = star.spectrum[1];
  const std::size_t subtype = digit >= '0' && digit <= '9' ? digit - std::size_t{'0'} : 10;
  const auto brightness = static_cast<std::size_t>(std::clamp((star.magnitude - 450) / 50, 0, 11));
  const double declination = static_cast<double>(star.declination) / kRightAngle * (kPi / 2);
  const auto band = static_cast<std::size_t>(star.declination + kRightAngle) / (5 * 360000);

  // The terms are products of simple waves in both directions.
  const double sineDec = sine(declination);
  const double cosineDec = cosine(declination);
  double turn = static_cast<double>(star.rightAscension) / kFullCircle * 2 * kPi;
  // sine() and cosine() take up to a right angle.
  const double sign = turn > kPi / 2 && turn <= 3 * kPi / 2 ? -1 : 1;
  turn = turn <= kPi / 2 ? turn : turn <= 3 * kPi / 2 ? turn - kPi : turn - 2 * kPi;
  const double sineRa = sign * sine(turn);
  const double cosineRa = sign * cosine(turn);
  const std::array<double, 5> waves = {1, cosineRa, sineRa, cosineRa * cosineRa - sineRa * sineRa,
                                       2 * sineRa * cosineRa};
  for (std::size_t i = 0; i < waves.size(); ++i) {
    terms_[3 * i] = waves[i];
    terms_[3 * i + 1] = waves[i] * sineDec;
    terms_[3 * i + 2] = waves[i] * cosineDec;
  }

  unitRa_ = 1.5 * std::max(cosineDec, 0.001);
  surprise_ = 0;
  for (std::size_t i = 0; i < 2; ++i) {
    widths_[i] = {&byKind_[i][kind_], &byStar_[i][(kind_ * kDigits + subtype) * kBrightnesses + brightness],
                  &byPlace_[i][kind_ * kBands + band]};
  }
  expectAll(Coordinate::kRightAscension);
}

void MotionModel::expectAll(Coordinate coordinate) {
  const auto which = static_cast<std::size_t>(coordinate);
  const auto& widths = widths_[which];
  const double flow = flows_[which][kind_].at(terms_);

  // Stars that move fast in one direction often do so in the other.
  factor_ = 1;
  if (coordinate == Coordinate::kDeclination) {
    const Width& factor = bySurprise_[kind_ * kSurprises + surprise_];
    factor_ = (factor.square + 5) / (factor.examples + 5);
  }

  // Where there are few examples, a width is close to the more general one.
  double square = kFirstWidth * kFirstWidth;
  double general = 0;
  for (std::size_t i = 0; i < kExpectations; ++i) {
    const double prior = i == 0 ? square : general;
    square = (widths[i]->square + prior * kPriorExamples) / (widths[i]->examples + kPriorExamples);
    if (i == 0) general = square;
    MotionExpectation& expectation = expectations_[which][i];
    expectation.unit = coordinate == Coordinate::kRightAscension ? unitRa_ : 1;
    expectation.center = std::sqrt(square) * flow;
    expectation.width = std::sqrt(square * factor_);
    expectation.shape = &shapes_[which][i];
  }
}

void MotionModel::learn(Coordinate coordinate, SignedNumber motion) {
  const auto which = static_cast<std::size_t>(coordinate);
  const double value =
      motion.value * (coordinate == Coordinate::kRightAscension ? unitRa_ : 1.0);

  for (std::size_t i = 0; i < kExpectations; ++i) {
    const MotionExpectation& expectation = expectations_[which][i];
    const double distance = value - expectation.center;
    const double relative = distance / expectation.width;
    const double importance = (kTail + 1) / (kTail + relative * relative);
    shapes_[which][i].learn(relative);

    Width& width = *widths_[which][i];
    if (width.examples > kMaxExamples) {
      width.square *= 0.5;
      width.examples *= 0.5;
    }
    width.square += importance * distance * distance / factor_;
    width.examples += 1;

    if (i == 1) {
      const double widthAlone = expectation.width / std::sqrt(factor_);
      flows_[which][kind_].learn(terms_, value / widthAlone, importance);
      if (coordinate == Coordinate::kRightAscension) {
        const double size = std::abs(relative) * 3;
        surprise_ = std::min(static_cast<std::size_t>(size), kSurprises - 1);
      } else {
        Width& factor = bySurprise_[kind_ * kSurprises + surprise_];
        factor.square += importance * relative * relative * factor_;
        factor.examples += 1;
      }
    }
  }
  if (coordinate == Coordinate::kRightAscension) expectAll(Coordinate::kDeclination);
}

}  // namespace silpack::sao
