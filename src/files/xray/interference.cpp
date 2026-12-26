#include "files/xray/interference.h"

#include <algorithm>

namespace silpack::xray {
namespace {

constexpr float kMaxError = 4.0f;
constexpr float kUnit = 20.0f;  // levels of gray

constexpr double kToneKept = 0.97;  // from row to row
// At first, there is little reason to believe in a tone or in a pattern of columns.
constexpr double kToneStart = 2000.0;
constexpr float kColumnStart = 3000.0f;

// Rough guesses of how strong each harmonic is. The first rows show what the waves really look
// like, but the guess must not be zero everywhere: then there would be nothing to compare with.
constexpr std::array<double, 8> kFirstShape = {0.0, 0.0, 0.05, 0.0, 0.07};
constexpr std::array<double, 24> kSecondShape = {0.0,   0.0,   0.0,   0.0,   0.0,   0.0,   0.0,   0.0,
                                                 0.013, 0.013, 0.013, 0.013, 0.013, 0.013, 0.013, 0.013};

}  // namespace

SteadyTone::SteadyTone(double cyclesPerPixel, double cyclesPerRow)
    : cyclesPerPixel_(cyclesPerPixel), cyclesPerRow_(cyclesPerRow), circle_(4096) {}

float SteadyTone::predict(std::size_t x, std::size_t y, float brightness) {
  const double turns = cyclesPerPixel_ * static_cast<double>(x) + cyclesPerRow_ * static_cast<double>(y);
  angle_ = circle_[circle_.stepAfter(turns)];
  brightness_ = brightness;
  expected_ = static_cast<float>(2.0 * (sum_ * angle_).re / (total_ + kToneStart)) * kUnit;
  return expected_ * scale_.at(brightness);
}

void SteadyTone::learn(float error, float spread) {
  const float z = std::clamp(error / spread, -kMaxError, kMaxError);
  const float scale = scale_.at(brightness_) * kUnit / spread;
  rowSum_ = rowSum_ + angle_.conjugate() * static_cast<double>(z * scale);
  rowTotal_ += scale * scale;
  scale_.learn(brightness_, expected_ / spread, z);
}

void SteadyTone::finishRow() {
  sum_ = sum_ * kToneKept + rowSum_;
  total_ = total_ * kToneKept + rowTotal_;
  rowSum_ = {};
  rowTotal_ = 0.0;
}

Interference::Interference(std::size_t width)
    : waves_{
          RowWave(width,
                  {.firstFrequency = 0.177116, .frequencyStep = 21e-6, .phases = 96, .start = kFirstShape}),
          RowWave(
              width,
              {.firstFrequency = 0.020947, .frequencyStep = 37e-6, .phases = 240, .start = kSecondShape})},
      tone_(0.04, 0.38027),
      columns_(width),
      changes_(width) {}

float Interference::predict(std::size_t x, std::size_t y, float brightness) {
  x_ = x;
  for (std::size_t i = 0; i < waves_.size(); ++i) byWave_[i] = waves_[i].predict(x, brightness);
  byTone_ = tone_.predict(x, y, brightness);
  byColumn_ = columns_[x].sum / (columns_[x].total + kColumnStart) * kUnit;
  return byWave_[0] + byWave_[1] + byTone_ + byColumn_;
}

void Interference::learn(float error, float spread) {
  for (std::size_t i = 0; i < waves_.size(); ++i) waves_[i].learn(error + byWave_[i], spread);
  tone_.learn(error + byTone_, spread);
  const float scale = kUnit / spread;
  columns_[x_].sum += std::clamp((error + byColumn_) / spread, -kMaxError, kMaxError) * scale;
  columns_[x_].total += scale * scale;
  changes_[x_] = -byWave_[0] - byWave_[1];
}

std::span<const float> Interference::finishRow() {
  for (RowWave& wave : waves_) {
    const std::span<const float> inRow = wave.finishRow();
    for (std::size_t x = 0; x < changes_.size(); ++x) changes_[x] += inRow[x];
  }
  tone_.finishRow();
  return changes_;
}

}  // namespace silpack::xray
