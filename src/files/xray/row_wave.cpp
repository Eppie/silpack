#include "files/xray/row_wave.h"

#include <algorithm>
#include <utility>

#include "core/model/float32x16.h"
#include "core/model/stretch_squash.h"
#include "files/xray/normal_equations.h"

namespace silpack::xray {
namespace {

constexpr float kUnit = 20.0f;  // the shape is in units of this many levels of gray
constexpr double kStartTotal = 5000.0;
constexpr double kShapeKept = 0.999;   // from row to row
constexpr std::size_t kInterval = 8;   // pixels between two looks at the scores
constexpr float kScoresKept = 0.998f;  // each time, because the frequency is not quite steady
constexpr float kMaxError = 4.0f;

}  // namespace

RowWave::RowWave(std::size_t width, const Options& options)
    : phases_(options.phases),
      circle_(options.phases * kFineSteps),
      total_(kStartTotal),
      wave_(kFineSteps * 2 * phases_),
      forecast_(phases_),
      scores_(kFrequencies * phases_),
      shares_(kFrequencies * phases_),
      sums_(kFrequencies * circle_.steps()),
      scales_(width),
      rowWave_(width) {
  for (std::size_t i = 0; i < kFrequencies; ++i) {
    frequencies_[i] = options.firstFrequency + options.frequencyStep * static_cast<double>(i);
  }
  frequencyCounts_.fill(1.0f);
  for (const double strength : options.start) harmonics_.push_back({strength * total_, 0.0});
  drawShape();
}

std::size_t RowWave::stepAt(std::size_t frequency, std::size_t x) const {
  return circle_.stepAfter(frequencies_[frequency] * static_cast<double>(x));
}

float RowWave::predict(std::size_t x, float brightness) {
  if (x % kInterval == 0) findShares();
  expected_ = 0.0f;
  for (std::size_t i = 0; i < kFrequencies; ++i) {
    expected_ += dotProduct(&shares_[i * phases_], waveFrom(stepAt(i, x)), phases_);
  }
  x_ = x;
  brightness_ = brightness;
  scales_[x] = scale_.at(brightness) * kUnit;
  return expected_ * scales_[x];
}

void RowWave::learn(float error, float spread) {
  const float z = std::clamp(error / spread, -kMaxError, kMaxError);
  const float scale = scales_[x_] / spread;
  for (std::size_t i = 0; i < kFrequencies; ++i) {
    const std::size_t step = stepAt(i, x_);
    const float* const wave = waveFrom(step);
    float* const scores = &scores_[i * phases_];
    for (std::size_t phase = 0; phase < phases_; ++phase) {
      const float expected = wave[phase] * scale;
      scores[phase] += expected * (z - 0.5f * expected);
    }
    sums_[i * circle_.steps() + step] += z * scale;
  }
  rowTotal_ += scale * scale;
  scale_.learn(brightness_, expected_ * kUnit / spread, z);
}

std::span<const float> RowWave::finishRow() {
  findShares();
  findRowWave();
  learnShape();
  drawShape();
  expectNextRow();
  std::fill(sums_.begin(), sums_.end(), 0.0f);
  rowTotal_ = 0.0;
  return rowWave_;
}

void RowWave::findShares() {
  float best = scores_[0];
  for (float& score : scores_) {
    score *= kScoresKept;
    best = std::max(best, score);
  }
  float total = 0.0f;
  for (std::size_t i = 0; i < scores_.size(); ++i) {
    shares_[i] = exponential(std::max(scores_[i] - best, -60.0f));
    total += shares_[i];
  }
  const float scale = 1.0f / total;
  for (float& share : shares_) share *= scale;
}

void RowWave::findRowWave() {
  std::fill(rowWave_.begin(), rowWave_.end(), 0.0f);
  std::vector<float> expected(circle_.steps());
  for (std::size_t i = 0; i < kFrequencies; ++i) {
    for (std::size_t step = 0; step < expected.size(); ++step) {
      expected[step] = dotProduct(&shares_[i * phases_], waveFrom(step), phases_);
    }
    for (std::size_t x = 0; x < rowWave_.size(); ++x) rowWave_[x] += expected[stepAt(i, x)] * scales_[x];
  }
}

void RowWave::learnShape() {
  total_ = total_ * kShapeKept + rowTotal_;
  for (std::size_t h = 0; h < harmonics_.size(); ++h) {
    harmonics_[h] = harmonics_[h] * kShapeKept;
    for (std::size_t i = 0; i < kFrequencies; ++i) {
      Complex inRow;
      for (std::size_t step = 0; step < circle_.steps(); ++step) {
        inRow = inRow + circle_[(h + 1) * step] * static_cast<double>(sums_[i * circle_.steps() + step]);
      }
      // Turn it to where it would be if the wave began at phase 0.
      Complex turn;
      for (std::size_t phase = 0; phase < phases_; ++phase) {
        turn =
            turn + circle_[(h + 1) * phase * kFineSteps] * static_cast<double>(shares_[i * phases_ + phase]);
      }
      harmonics_[h] = harmonics_[h] + (inRow * turn).conjugate();
    }
  }
}

void RowWave::drawShape() {
  for (std::size_t step = 0; step < circle_.steps(); ++step) {
    double sum = 0.0;
    for (std::size_t h = 0; h < harmonics_.size(); ++h) sum += (harmonics_[h] * circle_[(h + 1) * step]).re;
    const std::size_t at = step % kFineSteps * 2 * phases_ + step / kFineSteps;
    wave_[at] = wave_[at + phases_] = static_cast<float>(2.0 * sum / total_);
  }
}

void RowWave::expectNextRow() {
  const std::size_t column = scales_.size() * 3 / 8;
  std::vector<float> phases(phases_);
  float rows = 0.0f;
  for (std::size_t i = 0; i < kFrequencies; ++i) {
    const std::size_t passed = stepAt(i, column) / kFineSteps;
    for (std::size_t phase = 0; phase < phases_; ++phase) {
      const float share = shares_[i * phases_ + phase];
      phases[(phase + passed) % phases_] += share;
      frequencyCounts_[i] += share;
    }
    rows += frequencyCounts_[i];
  }

  forecast_.add(std::move(phases));
  for (std::size_t i = 0; i < kFrequencies; ++i) {
    const std::size_t passed = stepAt(i, column) / kFineSteps;
    const float usual = naturalLog(frequencyCounts_[i] / rows);
    for (std::size_t phase = 0; phase < phases_; ++phase) {
      scores_[i * phases_ + phase] = usual + forecast_.next()[(phase + passed) % phases_];
    }
  }
}

}  // namespace silpack::xray
