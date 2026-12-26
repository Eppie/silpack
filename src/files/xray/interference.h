#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <vector>

#include "files/xray/brightness_scale.h"
#include "files/xray/circle.h"
#include "files/xray/row_wave.h"

namespace silpack::xray {

// A faint tone that goes on steadily from row to row, but slowly changes.
class SteadyTone {
 public:
  SteadyTone(double cyclesPerPixel, double cyclesPerRow);

  float predict(std::size_t x, std::size_t y, float brightness);
  void learn(float error, float spread);
  void finishRow();

 private:
  double cyclesPerPixel_;
  double cyclesPerRow_;
  Circle circle_;
  Complex sum_;  // divided by the total: how strong the tone is, and where it begins
  double total_ = 0.0;
  Complex rowSum_;
  double rowTotal_ = 0.0;
  BrightnessScale scale_;

  // For the pixel at hand:
  Complex angle_;
  float brightness_ = 0.0f;
  float expected_ = 0.0f;
};

// Finds what the scanner added to the image: two kinds of waves that start anew in each row, a
// steady tone, and something that is the same in all pixels of a column. Without this, the pixels
// are easier to predict, and those around them say more.
class Interference {
 public:
  explicit Interference(std::size_t width);

  /// What was likely added to the pixel at (x, y), which has about this brightness.
  float predict(std::size_t x, std::size_t y, float brightness);

  /// How far off that pixel was in the end, and how far it may be.
  void learn(float error, float spread);

  /// To be called at the end of a row. Then more is known about all its pixels: this much should
  /// be added to what predict() said.
  std::span<const float> finishRow();

 private:
  struct Column {
    float sum = 0.0f;
    float total = 0.0f;
  };

  std::array<RowWave, 2> waves_;
  SteadyTone tone_;
  std::vector<Column> columns_;
  std::vector<float> changes_;

  // For the pixel at hand:
  std::size_t x_ = 0;
  std::array<float, 2> byWave_{};
  float byTone_ = 0.0f;
  float byColumn_ = 0.0f;
};

}  // namespace silpack::xray
