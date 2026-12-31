#include "files/sao/proper_motion_model.h"

#include <algorithm>
#include <cmath>

#include "core/model/stretch_squash.h"
#include "files/sao/angles.h"

namespace silpack::sao {
namespace {

constexpr std::array<float, 8> kSizes = {5, 8, 12, 16, 20, 30, 60, 150};
constexpr std::size_t kHidden = 96;
constexpr int kLessons = 4;
constexpr std::int32_t kZero = 1 << (ProperMotionModel::kBits - 1);
constexpr double kStepsPerUnit = 2147483648.0 * kPi / (180 * 3600000.0);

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

float density(float z) {
  const float small = squash(-std::min(std::abs(z), 60.0f));
  return small * (1 - small);
}

}  // namespace

std::uint32_t ProperMotionModel::toCode(SignedNumber motion) {
  return static_cast<std::uint32_t>(kZero + motion.value - (motion.value < 0 || motion.isMinusZero));
}

SignedNumber ProperMotionModel::fromCode(std::uint32_t code) {
  const std::int32_t fromZero = static_cast<std::int32_t>(code) - kZero;
  return {.value = fromZero + (fromZero < 0), .isMinusZero = fromZero == -1};
}

ProperMotionModel::ProperMotionModel(std::uint32_t seed, float rate)
    : rate_(rate),
      network_({kInputs, kHidden, kHidden, 6 * kGroups}, seed),
      next_(network_.makeBatchShard(1)),
      batch_(network_.makeBatchShard(kBatch)),
      generator_(13579 * seed),
      history_(kHistory) {}

float ProperMotionModel::Distribution::probabilityBelow(std::int32_t code) const {
  // The counts of motions fit two stages of rounding, first to an integer in
  // units of 2^-31 radians per year, then to one of the decimal numbers in the
  // file. Count the integers below the boundary. An exact zero is positive.
  const std::int32_t fromZero = code - kZero;
  const double edge = fromZero > 0 ? fromZero - 0.5 : fromZero == 0 ? 0.0 : fromZero + 0.5;
  const double boundary = (std::ceil(edge * steps) - 0.5) / steps * unit;
  double p = 0;
  for (std::size_t i = 0; i < count; ++i) {
    const double z = (boundary - center[i]) * precision[i];
    p += weight[i] * squash(static_cast<float>(std::clamp(z, -60.0, 60.0)));
  }
  return static_cast<float>(std::min(p, 1.0));
}

ProperMotionModel::Groups ProperMotionModel::interpret(std::span<const float> output) {
  Groups groups;
  float total = 0;
  for (std::size_t i = 0; i < kGroups; ++i) {
    Group& group = groups[i];
    const float b = kSizes[i];
    const auto values = output.subspan(i * 6, 6);
    group.weight = exponential(std::clamp(values[0], -20.0f, 20.0f));
    total += group.weight;
    group.across = b * values[1];
    group.down = b * values[2];
    group.precisionAcross = exponential(-std::clamp(values[3], -3.0f, 4.0f)) / b;
    group.precisionDown = exponential(-std::clamp(values[4], -3.0f, 4.0f)) / b;
    group.slope = values[5];
  }
  for (Group& group : groups) group.weight /= total;
  return groups;
}

void ProperMotionModel::begin(const Star& star, const Star* companion) {
  auto& example = history_[count_ % kHistory];
  auto& in = example.inputs;
  in.fill(0);
  const double dec = static_cast<double>(star.declination) / kRightAngle * (kPi / 2);
  double turn = static_cast<double>(star.rightAscension) / kFullCircle * 2 * kPi;
  const double sign = turn > kPi / 2 && turn <= 3 * kPi / 2 ? -1 : 1;
  turn = turn <= kPi / 2 ? turn : turn <= 3 * kPi / 2 ? turn - kPi : turn - 2 * kPi;
  const auto a = static_cast<float>(sign * sine(turn));
  const auto b = static_cast<float>(sign * cosine(turn));
  const auto c = static_cast<float>(sine(dec));
  const auto d = static_cast<float>(cosine(dec));
  const auto mag = static_cast<float>(star.magnitude);
  // Absolute height above the Galactic plane, as a fraction of distance.
  const float height = std::abs(c * 0.4602f - d * (b * 0.8676f + a * 0.1884f));
  in[0] = a;
  in[1] = b;
  in[2] = c;
  in[3] = d;
  in[4] = a * b * 2;
  in[5] = b * b - a * a;
  in[6] = height;
  in[7] = exponential(-8 * height);
  in[8] = std::clamp((mag - 800) / 100, -4.0f, 4.0f);
  in[9] = std::clamp((mag - 700) / 150, -5.0f, 5.0f);
  in[10] = a * d;
  in[11] = b * d;
  in[12] = c * a;
  in[13] = c * b;
  in[14] = std::clamp((mag - 900) / 50, -1.0f, 1.0f);
  // Rounded brightnesses help tell which catalog measured the star.
  in[52] = star.magnitude % 100 == 0;
  in[53] = star.magnitude % 50 == 0;
  in[54] = star.magnitude > 1100;
  in[55] = mag == 900;
  in[56] = std::clamp((mag - 985) / 30, -1.0f, 1.0f);
  in[57] = std::clamp((mag - 750) / 50, -1.0f, 1.0f);
  in[58] = c * c;
  in[59] = std::sqrt(height);
  // The letter and digit give the temperature, in broad groups.
  kind_ = letterOf(star.spectrum[0]);
  const auto number = star.spectrum[1];
  const auto type = number >= '0' && number <= '9' ? number - '0' : 0;
  const float temp =
      kind_ == 0 || kind_ == 7 ? 0 : static_cast<float>(10 * static_cast<int>(kind_) + type - 35) / 10;
  in[60] = temp;
  in[61] = std::max(0.0f, temp - 1);
  in[62] = std::min(0.0f, temp + 1);
  in[63] = static_cast<float>(type) / 5 - 1;
  surprise_ = 0;
  in[15 + kind_] = 1;
  in[23 + (number >= '0' && number <= '9' ? number - std::size_t{'0'} : 10)] = 1;
  in[34 + std::min<std::size_t>(static_cast<std::size_t>(star.declination + kRightAngle) / 3600000, 17)] = 1;
  std::ranges::copy(in, next_.inputs().begin());
  network_.forward(next_);
  std::ranges::copy(interpret(next_.outputs()), groups_.begin());
  prediction_.unit = 1.5 * std::max(cosine(dec), 0.001);
  prediction_.steps = kStepsPerUnit * 1.5;
  prediction_.count = kGroups;
  if (companion) {
    // Stars in a pair often move together. Let the first component of
    // motion determine how strongly to rely on the companion for the second.
    const float share = companion->spectrum == star.spectrum ? 0.55f : 0.25f;
    for (std::size_t i = 0; i < kGroups; ++i) groups_[i].weight *= 1.0f - share;
    groups_[prediction_.count++] = {share,
                                    static_cast<float>(companion->motionRa.value * prediction_.unit),
                                    static_cast<float>(companion->motionDec.value),
                                    0.1f,
                                    0.1f,
                                    0};
  }
  for (std::size_t i = 0; i < prediction_.count; ++i) {
    const Group& group = groups_[i];
    prediction_.weight[i] = group.weight;
    prediction_.center[i] = group.across;
    prediction_.precision[i] = group.precisionAcross;
  }
}

void ProperMotionModel::learn(Coordinate coordinate, SignedNumber motion) {
  auto& example = history_[count_ % kHistory];
  if (coordinate == Coordinate::kRightAscension) {
    const auto code = static_cast<int>(ProperMotionModel::toCode(motion));
    const float p = (prediction_.probabilityBelow(code) + prediction_.probabilityBelow(code + 1)) * 0.5f;
    surprise_ =
        static_cast<std::size_t>(std::min(11.0f, -naturalLog(2 * std::max(0.0001f, std::min(p, 1 - p))) * 2));
    example.across = static_cast<float>(motion.value * prediction_.unit);
    // Condition the distribution of the motion in declination on the motion
    // in right ascension. Favor groups which best explained that motion and
    // use each group's slope to adjust its center.
    prediction_.unit = 1;
    prediction_.steps = kStepsPerUnit;
    double total = 0;
    for (std::size_t i = 0; i < prediction_.count; ++i) {
      const Group& group = groups_[i];
      const float dx = example.across - group.across;
      prediction_.weight[i] *= density(dx * group.precisionAcross) * group.precisionAcross;
      prediction_.center[i] = group.down + dx * group.slope;
      prediction_.precision[i] = group.precisionDown;
      total += prediction_.weight[i];
    }
    for (std::size_t i = 0; i < prediction_.count; ++i) prediction_.weight[i] /= total;
  } else {
    example.down = static_cast<float>(motion.value);
    if (++count_ % kBatch == 0) study();
  }
}

void ProperMotionModel::study() {
  std::array<const Case*, kBatch> cases;
  // Learn once from the latest batch, then sample from a longer history.
  for (int lesson = 0; lesson < kLessons; ++lesson) {
    for (std::size_t b = 0; b < kBatch; ++b) {
      cases[b] = &history_[lesson == 0 ? (count_ - kBatch + b) % kHistory
                                       : generator_() % std::min(count_, kHistory)];
      std::ranges::copy(cases[b]->inputs, batch_.inputs().subspan(b * kInputs).begin());
    }
    network_.forward(batch_);
    for (std::size_t b = 0; b < kBatch; ++b) {
      const std::size_t first = b * network_.outputs();
      const Groups groups = interpret(batch_.outputs().subspan(first));
      std::array<double, kGroups> likelihood;
      std::array<float, kGroups> x;
      std::array<float, kGroups> y;
      double total = 0;
      for (std::size_t i = 0; i < kGroups; ++i) {
        const Group& group = groups[i];
        const float dx = cases[b]->across - group.across;
        const float dy = cases[b]->down - group.down - dx * group.slope;
        x[i] = dx * group.precisionAcross;
        y[i] = dy * group.precisionDown;
        likelihood[i] = static_cast<double>(group.weight) * density(x[i]) * density(y[i]) *
                        group.precisionAcross * group.precisionDown;
        total += likelihood[i];
      }

      // Derivatives of the negative log likelihood of the mixture. The fraction
      // each group contributed tells us how much to adjust its parameters.
      for (std::size_t i = 0; i < kGroups; ++i) {
        const Group& group = groups[i];
        const float share = static_cast<float>(likelihood[i] / total);
        const float across = share * (2 * squash(std::clamp(x[i], -60.0f, 60.0f)) - 1);
        const float down = share * (2 * squash(std::clamp(y[i], -60.0f, 60.0f)) - 1);
        const float dy = down * group.precisionDown;
        auto slopes = batch_.outputGradientBuffer().subspan(first + i * 6, 6);
        slopes[0] = group.weight - share;
        slopes[1] = kSizes[i] * (group.slope * dy - across * group.precisionAcross);
        slopes[2] = -kSizes[i] * dy;
        slopes[3] = share - x[i] * across;
        slopes[4] = share - y[i] * down;
        slopes[5] = -(cases[b]->across - group.across) * dy;
        for (float& slope : slopes) slope = std::clamp(slope, -10.0f, 10.0f);
      }
    }
    network_.backward(batch_);
    network_.step(std::span(&batch_, 1), rate_, workers_);
  }
}

}  // namespace silpack::sao
