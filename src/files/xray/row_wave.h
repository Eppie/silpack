#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <vector>

#include "files/xray/brightness_scale.h"
#include "files/xray/circle.h"
#include "files/xray/phase_forecast.h"

namespace silpack::xray {

// The scanner adds a faint periodic wave to each row, far too weak to be seen in a single pixel.
// Its shape is the same in all rows and its frequency nearly so, but where it begins is random.
//
// The shape is learned from all rows so far. For the row at hand, this keeps track of how likely
// each combination of frequency and phase is, given the pixels up to now.
class RowWave {
 public:
  static constexpr std::size_t kFrequencies = 8;

  struct Options {
    double firstFrequency;  // in cycles per pixel
    double frequencyStep;
    std::size_t phases;             // to tell apart, a multiple of 4
    std::span<const double> start;  // the strength of each harmonic, to begin with
  };

  RowWave(std::size_t width, const Options& options);

  /// The wave at the next pixel, as far as can be told.
  float predict(std::size_t x, float brightness);

  /// How far off that pixel was from what was expected without the wave, and how far it may be.
  void learn(float error, float spread);

  /// At the end of a row, this is the wave in it now that all pixels are known.
  std::span<const float> finishRow();

 private:
  static constexpr std::size_t kFineSteps = 8;  // from one phase to the next

  const float* waveFrom(std::size_t step) const {
    return &wave_[step % kFineSteps * 2 * phases_ + step / kFineSteps];
  }
  std::size_t stepAt(std::size_t frequency, std::size_t x) const;

  void findShares();
  void findRowWave();
  void learnShape();
  void drawShape();
  void expectNextRow();

  std::size_t phases_;
  std::array<double, kFrequencies> frequencies_{};
  std::array<float, kFrequencies> frequencyCounts_{};  // how many rows had it
  Circle circle_;                                      // each step is a fine step

  // The shape, as harmonics: these sums divided by the total.
  std::vector<Complex> harmonics_;
  double total_;
  std::vector<float> wave_;  // the same drawn out: for each fine step, the values at all phases, twice
  BrightnessScale scale_;
  PhaseForecast forecast_;  // of where the wave is at a certain column

  // For the row at hand, by frequency:
  std::vector<float> scores_;  // for each phase, the logarithm of how well it fits
  std::vector<float> shares_;  // how likely it is
  std::vector<float> sums_;    // for each step, the errors there
  double rowTotal_ = 0.0;
  std::vector<float> scales_;  // by column
  std::vector<float> rowWave_;

  // For the pixel at hand:
  std::size_t x_ = 0;
  float brightness_ = 0.0f;
  float expected_ = 0.0f;
};

}  // namespace silpack::xray
