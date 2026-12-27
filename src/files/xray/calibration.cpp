#include "files/xray/calibration.h"

#include <algorithm>
#include <span>

#include "core/model/logistic.h"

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
constexpr std::size_t kInputs = 8 + Stage::kMirrors + 3 * kNeighbors.size();
constexpr std::size_t kHidden = 64;
constexpr float kLearningRate = 0.002f;

}  // namespace

Calibration::Calibration(std::size_t width)
    : width_(width),
      pixels_(kRows * width),
      network_({kInputs, kHidden, kHidden, NeuralNet::kBlock}, 1),
      next_(network_.makeShard(1)),
      batch_(network_.makeShard(kBatch)) {}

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
  const float shift = std::clamp(next_.outputs()[0], -1.0f, 1.0f);
  const float logVariance = std::clamp(next_.outputs()[1], -2.0f, 4.0f);
  return {center + shift * spread, spread * exponential(logVariance * 0.5f)};
}

void Calibration::learn(float pixel) {
  const float error = (pixel - estimate_.center) / estimate_.spread;
  *current_ = {pixel, error, estimate_.spread};
  std::ranges::copy(next_.inputs(), batch_.inputs().subspan(count_ * kInputs, kInputs).begin());
  errors_[count_] = std::clamp(error, -5.0f, 5.0f);
  if (++count_ < kBatch) return;
  count_ = 0;
  network_.run(batch_);
  std::ranges::fill(batch_.slopes(), 0.0f);
  for (std::size_t i = 0; i < kBatch; ++i) {
    // Derivatives of the negative log likelihood of a normal distribution, by its
    // mean and the logarithm of its variance.
    const std::size_t at = i * network_.outputs();
    const float offset = batch_.outputs()[at] - errors_[i];
    const float precision = exponential(-std::clamp(batch_.outputs()[at + 1], -2.0f, 4.0f));
    batch_.slopes()[at] = std::clamp(offset * precision, -4.0f, 4.0f);
    batch_.slopes()[at + 1] = std::max(0.5f * (1 - offset * offset * precision), -8.0f);
  }
  network_.findGradients(batch_);
  network_.learn(std::span(&batch_, 1), kLearningRate, workers_);
  network_.publish();
}

}  // namespace silpack::xray
