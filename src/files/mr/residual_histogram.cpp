#include "files/mr/residual_histogram.h"

#include "core/model/stretch_squash.h"

namespace silpack::mr {
namespace {

constexpr float kFirstWeight = 30.0f;
constexpr float kFirstSteepness = 1.4f;
constexpr float kMinWeight = 0.02f;
constexpr float kBlur = 0.5f;         // bins to each side
constexpr float kMaxTotal = 3000.0f;  // then old errors count half

}  // namespace

ResidualHistogram::ResidualHistogram() {
  for (std::size_t i = 0; i < kBins; ++i) {
    const float position = (static_cast<float>(i) + 0.5f) / (kBins / 2) - 1.0f;
    const float fromEnd = 1.0f - std::abs(position);
    const float x = position / fromEnd;
    weights_[i] =
        kFirstWeight * exponential(-std::abs(x) * kFirstSteepness) / (fromEnd * fromEnd) + kMinWeight;
  }
  rebuildCdf();
}

void ResidualHistogram::rebuildCdf() {
  total_ = 0.0f;
  for (const float weight : weights_) total_ += weight;
  const float scale = 1.0f / total_;
  float sum = 0.0f;
  for (std::size_t i = 0; i < kBins; ++i) {
    cdf_[i] = sum * scale;
    sum += weights_[i];
  }
  cdf_[kBins] = 1.0f;
}

void ResidualHistogram::learn(float low, float high) {
  const float from = toBins(low) - kBlur;
  const float to = toBins(high) + kBlur;
  const float density = 1.0f / (to - from);
  const auto first = static_cast<std::size_t>(std::max(from, 0.0f));
  const auto last = std::min(static_cast<std::size_t>(std::max(to, 0.0f)), kBins - 1);
  for (std::size_t i = first; i <= last; ++i) {
    const float overlap = std::min(to, static_cast<float>(i + 1)) - std::max(from, static_cast<float>(i));
    if (overlap > 0.0f) weights_[i] += density * overlap;
  }
  if (total_ > kMaxTotal) {
    for (float& weight : weights_) weight *= 0.5f;
  }
  rebuildCdf();
}

}  // namespace silpack::mr
