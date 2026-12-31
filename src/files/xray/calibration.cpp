#include "files/xray/calibration.h"

#include <algorithm>
#include <cmath>
#include <span>

#include "core/model/stretch_squash.h"

namespace silpack::xray {
namespace {

struct Neighbor {
  int left;
  int up;
};
constexpr std::array<Neighbor, 22> kNeighbors = {{
    {1, 0},  {2, 0}, {3, 0},  {4, 0}, {8, 0},  {12, 0}, {20, 0}, {0, 1},  {1, 1}, {-1, 1}, {2, 1},
    {-2, 1}, {4, 1}, {-4, 1}, {8, 1}, {-8, 1}, {0, 2},  {1, 2},  {-1, 2}, {0, 3}, {0, 4},  {0, 8},
}};
constexpr std::size_t kInputs = 10 + Stage::kMirrors + 3 * kNeighbors.size();
constexpr std::size_t kHidden = 128;
constexpr float kLearningRate = 0.001f;

GaussianMixture mixtureOf(std::span<const float> output) {
  // Different starting points let each part specialize as the network learns.
  constexpr GaussianMixture kInitial = {{{0.2f, -0.9f, 1.0f}, {0.5f, 0.0f, 0.9f}, {0.3f, 0.6f, 0.75f}}};
  GaussianMixture result;
  float total = 0;
  for (std::size_t i = 0; i < result.size(); ++i) {
    auto& part = result[i];
    const auto v = output.subspan(i * 3, 3);
    part.weight = kInitial[i].weight * exponential(std::clamp(v[0], -10.0f, 10.0f));
    total += part.weight;
    part.shift = kInitial[i].shift + std::clamp(v[1], -2.0f, 2.0f);
    part.width = kInitial[i].width * exponential(std::clamp(v[2], -1.5f, 2.0f));
  }
  for (auto& part : result) part.weight /= total;
  return result;
}

}  // namespace

Calibration::Calibration(std::size_t width)
    : width_(width),
      pixels_(kRows * width),
      network_({kInputs, kHidden, kHidden, DenseNetwork::kBlock}, 1),
      next_(network_.makeBatchShard(1)),
      batch_(network_.makeBatchShard(kBatch)) {}

Estimate Calibration::predict(std::size_t x, std::size_t y, Estimate estimate, float start,
                              float interference) {
  current_ = &pixels_[(y % kRows) * width_ + x];
  estimate_ = estimate;
  const auto [center, spread] = estimate;
  const float scale = 1 / spread;
  auto input = next_.inputs().begin();
  *input++ = (center - 1900) / 900;
  *input++ = std::clamp(center - 3400, 0.0f, 300.0f) / 150;
  *input++ = std::clamp(center - 3630, -30.0f, 60.0f) / 30;
  *input++ = std::clamp(center - 3700, -40.0f, 40.0f) / 20;
  *input++ = std::clamp(center - 3730, -20.0f, 20.0f) / 10;
  *input++ = 2 * naturalLog(spread / 20);
  *input++ = (start - center) * scale;
  *input++ = interference * scale * 4;
  *input++ = static_cast<float>(y) / 1000 - 1;
  *input++ = 2 * static_cast<float>(x) / static_cast<float>(width_) - 1;
  for (std::size_t i = 0; i < Stage::kMirrors; ++i) *input++ = i == y % Stage::kMirrors ? 2.0f : 0.0f;
  for (const auto [left, up] : kNeighbors) {
    const auto column = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(x) - left);
    const auto row = y - static_cast<std::size_t>(up);
    if (column >= width_ || row > y) {
      input = std::fill_n(input, 3, 0.0f);
      continue;
    }
    const Previous& previous = pixels_[(row % kRows) * width_ + column];
    *input++ = (previous.pixel - center) * scale;
    *input++ = previous.error;
    *input++ = 4 * naturalLog(previous.spread * scale);
  }
  for (float& value : next_.inputs()) value = std::clamp(value, -4.0f, 4.0f);
  network_.predict(next_);
  mixture_ = mixtureOf(next_.outputs());
  float shift = 0, variance = 0;
  for (const auto& part : mixture_) shift += part.weight * part.shift;
  for (const auto& part : mixture_) {
    const float delta = part.shift - shift;
    variance += part.weight * (part.width * part.width + delta * delta);
  }
  return {center + shift * spread, spread * std::sqrt(variance)};
}

void Calibration::learn(float pixel) {
  const float error = (pixel - estimate_.center) / estimate_.spread;
  *current_ = {pixel, error, estimate_.spread};
  std::ranges::copy(next_.inputs(), batch_.inputs().subspan(count_ * kInputs, kInputs).begin());
  errors_[count_] = std::clamp(error, -5.0f, 5.0f);
  if (++count_ < kBatch) return;
  count_ = 0;
  network_.forward(batch_);
  std::ranges::fill(batch_.outputGradientBuffer(), 0.0f);
  for (std::size_t i = 0; i < kBatch; ++i) {
    const std::size_t at = i * network_.outputs();
    const auto mixture = mixtureOf(batch_.outputs().subspan(at));
    std::array<float, mixture.size()> z;
    std::array<float, mixture.size()> likelihood;
    float total = 0;
    for (std::size_t k = 0; k < mixture.size(); ++k) {
      const auto& part = mixture[k];
      z[k] = (part.shift - errors_[i]) / part.width;
      likelihood[k] = part.weight * exponential(std::max(-60.0f, -0.5f * z[k] * z[k])) / part.width;
      total += likelihood[k];
    }
    // Derivatives of the negative log likelihood by log weight, shift and
    // log width. A component learns in proportion to its share of the density.
    for (std::size_t k = 0; k < mixture.size(); ++k) {
      const float share = likelihood[k] / total;
      batch_.outputGradientBuffer()[at + k * 3] = mixture[k].weight - share;
      batch_.outputGradientBuffer()[at + k * 3 + 1] =
          std::clamp(share * z[k] / mixture[k].width, -4.0f, 4.0f);
      batch_.outputGradientBuffer()[at + k * 3 + 2] = std::max(share * (1 - z[k] * z[k]), -8.0f);
    }
  }
  network_.backward(batch_);
  // Average over roughly 100 batches. This smooths out pixel noise while
  // still tracking changes in brightness across the image.
  network_.step(std::span(&batch_, 1), kLearningRate, workers_, 0.99f);
  network_.publishWeights();
}

}  // namespace silpack::xray
