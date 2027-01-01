#include "files/xray/pixel_coder.h"

#include <algorithm>
#include <cmath>

#include "core/attributes.h"
#include "core/model/stretch_squash.h"

namespace silpack::xray {
namespace {

constexpr int kPixelValues = 1 << PixelCoder::kPixelBits;

constexpr float kShapeReach = 16.0f;
constexpr int kShapeSteps = 128;  // per unit

constexpr float kShapeExamples = 300.0f;  // that a learned shape starts from
constexpr float kShapeMemory = 100000.0f;
constexpr float kMinBin = 0.02f;

constexpr std::size_t kBrightnessLevels = 16;
constexpr std::size_t kSpreadLevels = 16;

constexpr float kMinShare = 1e-7f;  // of a distribution. Less than this says nothing
constexpr float kMaxInput = 12.0f;
constexpr float kBias = 0.3f;
constexpr float kRate = 0.0003f;
constexpr float kNewSetRate = 0.004f;  // extra, for weights that had little training
constexpr float kNewSetFade = 100.0f;
constexpr float kLastRate = 0.00015f;
constexpr float kNewLastRate = 0.001f;
constexpr double kMinProbability = 1e-6;

constexpr int kTail = 32;  // the step of the thresholds, far away from the estimate

std::size_t level(float value, std::size_t levels) {
  return static_cast<std::size_t>(std::clamp(value, 0.0f, static_cast<float>(levels - 1)));
}

float rate(const Mixer& mixer, float usual, float extra) {
  return usual + extra / (1.0f + static_cast<float>(mixer.timesTrained()) / kNewSetFade);
}

}  // namespace

template <typename Density>
PixelCoder::FixedShape::FixedShape(Density density) {
  constexpr int kPoints = 2 * static_cast<int>(kShapeReach) * kShapeSteps;
  double sum = 0.0;
  Array<double> sums = {0.0};
  for (int i = 0; i < kPoints; ++i) {
    sum += static_cast<double>(density((static_cast<float>(i) + 0.5f) / kShapeSteps - kShapeReach));
    sums.push_back(sum);
  }
  for (const double s : sums) below_.push_back(static_cast<float>(s / sum));
}

float PixelCoder::FixedShape::below(float z) const {
  const float position = (z + kShapeReach) * kShapeSteps;
  if (position <= 0.0f) return 0.0f;
  const auto i = static_cast<std::size_t>(position);
  if (i + 1 >= below_.size()) return 1.0f;
  return below_[i] + (below_[i + 1] - below_[i]) * (position - static_cast<float>(i));
}

PixelCoder::LearnedShape::LearnedShape(const FixedShape& start) {
  // Give each bin its share of the examples.
  constexpr int kPoints = 1 << 14;
  float last = 0.0f;
  std::array<float, kBins> share{};
  for (int i = 0; i < kPoints; ++i) {
    const float z = (static_cast<float>(i) + 0.5f) / kPoints * 2.0f * kShapeReach - kShapeReach;
    const float below = start.below(z);
    share[static_cast<std::size_t>(toBins(z))] += below - last;
    last = below;
  }
  for (std::size_t i = 0; i < kBins; ++i) weights_[i] = share[i] * kShapeExamples + kMinBin;
  addUp();
}

/// The bins are narrow in the middle.
float PixelCoder::LearnedShape::toBins(float z) {
  constexpr float kMiddle = kBins / 2;
  const float distance = std::abs(z);
  float bins = distance * 12.0f;
  if (distance > 3.0f) bins = 36.0f + 6.0f * (distance - 3.0f) / (1.0f + 0.5f * (distance - 3.0f));
  bins = std::min(bins, kMiddle - 0.001f);
  return z < 0.0f ? kMiddle - bins : kMiddle + bins;
}

float PixelCoder::LearnedShape::below(float z) const {
  const float position = toBins(z);
  const auto i = static_cast<std::size_t>(position);
  return below_[i] + (below_[i + 1] - below_[i]) * (position - static_cast<float>(i));
}

void PixelCoder::LearnedShape::learn(float z) {
  // Shared between the two nearest bins, for a smoother shape.
  const float position = std::clamp(toBins(z) - 0.5f, 0.0f, kBins - 1.001f);
  const auto i = static_cast<std::size_t>(position);
  const float share = position - static_cast<float>(i);
  weights_[i] += 1.0f - share;
  weights_[i + 1] += share;
  if (total_ > kShapeMemory) {
    for (float& weight : weights_) weight *= 0.5f;
  }
  addUp();
}

void PixelCoder::LearnedShape::addUp() {
  total_ = 0.0f;
  for (const float weight : weights_) total_ += weight;
  const float scale = 1.0f / total_;
  float sum = 0.0f;
  for (std::size_t i = 0; i < kBins; ++i) {
    below_[i] = sum * scale;
    sum += weights_[i];
  }
  below_[kBins] = 1.0f;
}

PixelCoder::PixelCoder(SymbolCoder& coder)
    : coder_(coder),
      normal_([](float z) { return exponential(-0.5f * z * z * (z * z < 150.0f)) * (z * z < 150.0f); }),
      logistic_([](float z) {
        const float odds = exponential(-1.8138f * std::abs(z));  // so that the variance is 1
        return odds / ((1.0f + odds) * (1.0f + odds));
      }),
      wide_([](float z) {
        const float x = 1.0f + z * z / 5.0f;
        return 1.0f / (x * x * x);
      }),
      byBrightness_(kBrightnessLevels, LearnedShape(normal_)),
      bySpread_(kSpreadLevels, LearnedShape(normal_)),
      byMirror_(Stage::kMirrors, LearnedShape(normal_)),
      lastMixer_(Mixer::kLanes, kSteps, 1.0f / kMixers) {
  for (std::size_t i = 1; i < cuts_.size(); ++i) {
    float low = -8.0f, high = 8.0f;
    for (int k = 0; k < 30; ++k) {
      const float middle = (low + high) / 2;
      (normal_.below(middle) < static_cast<float>(i) / static_cast<float>(cuts_.size()) ? low : high) =
          middle;
    }
    cuts_[i] = low;
  }

  std::array<float, kInputs> start{};
  std::fill_n(start.begin(), kExperts, 0.2f / kExperts);
  start[kExperts] = 0.2f;
  start[kExperts + 1] = start[kExperts + 2] = 0.1f;
  for (std::size_t i = kShapes - 3; i < kShapes; ++i) start[i] = 0.4f / 3;
  // The calibrated mixture already accounts for the local skew. Start
  // with most of the weight there and learn corrections slowly so that
  // random pixel noise has less influence on the next prediction.
  constexpr float calibrated = 0.65f;
  for (float& weight : start) weight *= 1.0f - calibrated;
  start[kExperts + 3] = calibrated;
  for (const std::size_t sets :
       {kSteps, kDepths * 32, kDepths * 32, kDepths * 32, kSteps * 8, kSteps * Stage::kMirrors}) {
    mixers_.emplace_back(start, sets);
  }
}

int PixelCoder::code(int pixel, Estimate estimate, Estimate uncorrected, const GaussianMixture& mixture,
                     std::span<const float, kExperts> others, std::size_t mirror) {
  estimate_ = estimate;
  uncorrected_ = uncorrected;
  mixture_ = mixture;
  std::copy(others.begin(), others.end(), others_.begin());
  const float logSpread = 2.0f * naturalLog(estimate.spread) - 3.0f;
  float disagreement = 0.1f;
  for (const float other : others)
    disagreement += (other - estimate.center) * (other - estimate.center) / kExperts;
  LearnedShape& shape0 = byBrightness_[level(estimate.center / 256.0f, kBrightnessLevels)];
  LearnedShape& shape1 = bySpread_[level(logSpread * 2.0f, kSpreadLevels)];
  LearnedShape& shape2 = byMirror_[mirror];
  learned_ = {&shape0, &shape1, &shape2};
  situations_ = {0,
                 level(estimate.center / 128.0f, 32),
                 level(logSpread * 3.5f, 32),
                 level((naturalLog(disagreement) + 1.0f) * 3.0f, 32),
                 level(estimate.center / 512.0f, 8),
                 mirror};
  ranges_.fill({});

  int low = 0;
  int high = kPixelValues;  // exclusive
  const auto ask = [&](int threshold, std::size_t step, std::size_t depth) {
    if (threshold <= low) return true;
    if (threshold >= high) return false;
    const bool answer = isAtLeast(threshold, pixel, step, depth);
    (answer ? low : high) = threshold;
    return answer;
  };
  std::size_t node = 1;
  for (int depth = 0; depth < kCuts; ++depth) {
    const std::size_t cut = (2 * node + 1) << (kCuts - 1 - depth) & (cuts_.size() - 1);
    const float threshold = std::ceil(estimate.center + estimate.spread * cuts_[cut]);
    const bool answer =
        ask(static_cast<int>(std::clamp(threshold, 0.0f, 4096.0f)), node, static_cast<std::size_t>(depth));
    node = 2 * node + answer;
  }
  std::size_t question = 0;
  while (high - low > 1) {
    int threshold = (low + high) / 2;
    if (high - low > 2 * kTail) {
      if (low == 0) threshold = std::max(high - kTail, 1);
      if (high == kPixelValues) threshold = std::min(low + kTail, kPixelValues - 1);
    }
    ask(threshold, cuts_.size() + std::min<std::size_t>(question, kSteps - cuts_.size() - 1),
        std::min<std::size_t>(kCuts + question, kDepths - 1));
    ++question;
  }

  const float z = (static_cast<float>(low) - estimate.center) / estimate.spread;
  for (LearnedShape* shape : {&shape0, &shape1, &shape2}) shape->learn(z);
  return low;
}

void PixelCoder::computeProbabilities(float threshold) {
  const float scale = 1.0f / estimate_.spread;
  const float z = (threshold - 0.5f - estimate_.center) * scale;
  Range* range = ranges_.data();
  for (const float other : others_)
    (range++)->belowThreshold = normal_.below((threshold - 0.5f - other) * scale);
  (range++)->belowThreshold = normal_.below(z);
  (range++)->belowThreshold = logistic_.below(z);
  (range++)->belowThreshold = wide_.below(z);
  const float raw = (threshold - 0.5f - uncorrected_.center) / uncorrected_.spread;
  float combined = 0;
  for (const auto& part : mixture_) combined += part.weight * normal_.below((raw - part.shift) / part.width);
  (range++)->belowThreshold = combined;
  (range++)->belowThreshold = normal_.below(z * 0.7f);
  (range++)->belowThreshold = normal_.below(raw);
  (range++)->belowThreshold = wide_.below(raw);
  for (const LearnedShape* shape : learned_) (range++)->belowThreshold = shape->below(z);
}

SILPACK_HOT_PATH bool PixelCoder::isAtLeast(int threshold, int pixel, std::size_t step, std::size_t depth) {
  computeProbabilities(static_cast<float>(threshold));
  for (std::size_t i = 0; i < kShapes; ++i) {
    const float above = std::max(ranges_[i].belowHigh - ranges_[i].belowThreshold, 0.0f) + kMinShare;
    const float below = std::max(ranges_[i].belowThreshold - ranges_[i].belowLow, 0.0f) + kMinShare;
    inputs_[i] = std::clamp(naturalLog(above / below), -kMaxInput, kMaxInput);
  }
  inputs_[kShapes] = kBias;

  const std::array<std::size_t, kMixers> sets = {step,
                                                 depth * 32 + situations_[1],
                                                 depth * 32 + situations_[2],
                                                 depth * 32 + situations_[3],
                                                 step * 8 + situations_[4],
                                                 step * Stage::kMirrors + situations_[5]};
  for (std::size_t i = 0; i < kMixers; ++i) results_[i] = mixers_[i].mix(inputs_, sets[i]);
  lastMixer_.mix(results_, step);
  const auto p = static_cast<double>(lastMixer_.probability());
  const bool answer =
      coder_.codeBit(pixel >= threshold,
                     static_cast<BitProbability32>(std::clamp(p, kMinProbability, 1.0 - kMinProbability) *
                                                   4294967296.0)) != 0;

  for (Mixer& mixer : mixers_) mixer.update(inputs_, answer, rate(mixer, kRate, kNewSetRate));
  lastMixer_.update(results_, answer, rate(lastMixer_, kLastRate, kNewLastRate));
  for (Range& range : ranges_) (answer ? range.belowLow : range.belowHigh) = range.belowThreshold;
  return answer;
}

}  // namespace silpack::xray
