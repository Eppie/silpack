#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

#include "core/array.h"
#include "files/xray/local_average.h"
#include "files/xray/pixel_history.h"
#include "files/xray/regression.h"
#include "files/xray/residual_scale_model.h"

namespace silpack::xray {

/// What a pixel is expected to be: about `center`, give or take `spread`.
struct Estimate {
  float center = 0.0f;
  float spread = 1.0f;
};

// One way to correct an estimate.
struct ExpertOptions {
  // What to learn from: the pixels nearby, or all of similar brightness, or all.
  enum class Kind : std::uint8_t { kLocal, kByClass, kNetwork };
  Kind kind = Kind::kLocal;

  // What the correction is based on:
  std::uint8_t pixels = 12;  // this many of the nearest pixels
  std::uint8_t blocks = 21;  // the averages of this many blocks of pixels farther away
  std::uint8_t errors = 8;   // how far off the estimates of the last pixels were
  float limit = 5.0f;        // for all of these, relative to the spread

  LocalRegression::Options local{};

  // For kByClass:
  std::uint8_t levels = 16;  // of brightness
  bool byMirror = false;     // learn only from rows that were scanned by the same mirror
  float memory = 100000.0f;
  float ridge = 300.0f;
};

// Improves on an estimate of each pixel. Several experts predict how far off the estimate is,
// each in its own way, and the stage blends their opinions.
class Stage {
 public:
  Stage(std::size_t width, std::span<const ExpertOptions> experts, std::size_t extraTerms,
        float maxCorrection);

  /// The extra terms are more numbers that the correction can be based on: other predictions of the
  /// same pixel.
  Estimate improve(const PixelHistory& image, Estimate estimate, std::span<const float> extraTerms);
  void learn(float pixel);

  /// What must end each row. The stage has to stay where it is.
  void listRegressions(Array<Regression*>& all);

  /// The predictions of the experts for the pixel at hand.
  std::span<const float> predictions() const { return predictions_; }

  static constexpr std::size_t kMirrors = 4;  // of the scanner. Each scans every fourth row

 private:
  static constexpr std::size_t kMaxErrors = 93;

  struct Expert {
    ExpertOptions options;
    std::unique_ptr<Regression> regression;
    ClassRegression* byClass = nullptr;  // the same, if it is one
    LocalAverage squares;                // of its errors
    float activity = 0.0f;               // the mean square of the first terms
    float correction = 0.0f;
  };

  void findTerms(const PixelHistory& image, std::span<const float> extraTerms);
  void consult(Expert& expert, const PixelHistory& image);

  float maxCorrection_;
  Array<Expert> experts_;
  LocalRegression blend_;
  ResidualScaleModel spread_;

  // For the pixel at hand:
  std::size_t x_ = 0;
  Estimate before_;
  Estimate after_;
  Array<float> pixelTerms_;
  Array<float> blockTerms_;
  Array<float> extraTerms_;
  std::array<float, 3> situation_{};
  Array<float> predictions_;
  float average_ = 0.0f;

  Array<float> errors_;  // of the estimates in this row, after some zeros
};

}  // namespace silpack::xray
