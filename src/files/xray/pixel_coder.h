#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <vector>

#include "core/model/mixer.h"
#include "core/symbols/symbol_coder.h"
#include "files/xray/calibration.h"
#include "files/xray/stage.h"

namespace silpack::xray {

// Codes a pixel, given what it is expected to be.
//
// It is found by asking whether it is at least as large as some threshold, over and over. The
// first thresholds cut the expected distribution into halves, quarters, and so on, down to
// 1/64. So the answers are always about as surprising, no matter where the pixel is expected.
// Several distributions say how likely each answer is, and mixers blend what they say.
class PixelCoder {
 public:
  static constexpr int kPixelBits = 12;
  static constexpr std::size_t kExperts = 5;

  explicit PixelCoder(SymbolCoder& coder);

  /// Takes the calibrated estimate, the original one and a few other predictions of the center.
  int code(int pixel, Estimate estimate, Estimate uncorrected, const GaussianMixture& mixture,
           std::span<const float, kExperts> others, std::size_t mirror);

 private:
  // How far from the center values are, in units of the spread, as the chance to be below.
  class FixedShape {
   public:
    template <typename Density>
    explicit FixedShape(Density density);
    float below(float z) const;

   private:
    std::vector<float> below_;
  };

  // The same, learned from the pixels so far.
  class LearnedShape {
   public:
    explicit LearnedShape(const FixedShape& start);
    float below(float z) const;
    void learn(float z);

   private:
    static constexpr std::size_t kBins = 96;
    static float toBins(float z);
    void addUp();

    std::array<float, kBins> weights_{};
    std::array<float, kBins + 1> below_{};
    float total_ = 0.0f;
  };

  static constexpr std::size_t kShapes = kExperts + 10;
  static constexpr std::size_t kInputs = Mixer::kLanes;
  static_assert(kShapes < kInputs);          // Leave room for the bias.
  static constexpr int kCuts = 6;            // how often the distribution is cut into halves
  static constexpr std::size_t kSteps = 80;  // different cuts, or questions after that
  static constexpr std::size_t kDepths = 10;
  static constexpr std::size_t kMixers = 6;

  // The chance to be below each limit, according to one distribution.
  struct Range {
    float belowLow = 0.0f;
    float belowHigh = 1.0f;
    float belowThreshold = 0.0f;
  };

  bool isAtLeast(int threshold, int pixel, std::size_t step, std::size_t depth);
  void computeProbabilities(float threshold);

  SymbolCoder& coder_;
  FixedShape normal_;
  FixedShape logistic_;
  FixedShape wide_;
  std::vector<LearnedShape> byBrightness_;
  std::vector<LearnedShape> bySpread_;
  std::vector<LearnedShape> byMirror_;
  std::array<float, 1 << kCuts> cuts_{};
  std::vector<Mixer> mixers_;
  Mixer lastMixer_;

  // For the pixel at hand:
  Estimate estimate_;
  Estimate uncorrected_;
  GaussianMixture mixture_;
  std::array<float, kExperts> others_{};
  std::array<const LearnedShape*, 3> learned_{};
  std::array<std::size_t, kMixers> situations_{};
  std::array<Range, kShapes> ranges_{};
  std::array<float, kInputs> inputs_{};
  std::array<float, Mixer::kLanes> results_{};
};

}  // namespace silpack::xray
