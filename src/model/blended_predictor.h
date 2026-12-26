#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "document/document.h"
#include "model/context_predictor.h"
#include "model/match_model.h"
#include "model/mixer.h"
#include "model/refiner.h"
#include "predictor.h"

namespace xmlpack {

// The whole model. For each bit:
//
//   1. Every context, and every match model, says what it expects.
//   2. Several mixers blend all of that. They see the same inputs, but each picks its
//      weights by a different aspect of the situation.
//   3. A second layer of mixers blends the results of the first, and is averaged.
//   4. Refiners correct the outcome, and a last mixer weighs their opinions.
class BlendedPredictor final : public Predictor {
 public:
  BlendedPredictor();

  Probability p1() const override;
  void update(int bit) override;

 private:
  static constexpr std::size_t kFirstLayer = 14;
  static constexpr std::size_t kSecondLayer = 4;
  static constexpr std::size_t kRefiners = 4;

  void beginByte();
  void predict();
  void gatherInputs();
  /// 0 if no match model expects anything for this bit, otherwise 1 + the expected bit.
  std::size_t matchedBit() const;
  std::array<std::size_t, kFirstLayer> firstLayerSets(std::size_t matched) const;
  std::array<std::size_t, kSecondLayer> secondLayerSets(std::size_t matched) const;
  std::array<std::size_t, kRefiners> refinerSituations() const;

  Document document_;
  std::vector<ContextPredictor> contexts_;
  std::vector<MatchModel> matches_;           // over all bytes, from short to long
  std::vector<MatchModel> plainTextMatches_;  // over the text without tags, from long to short

  std::vector<float> inputs_;
  std::vector<Mixer> firstLayer_;
  std::array<float, Mixer::kLanes> firstResults_{};
  std::vector<Mixer> secondLayer_;
  std::vector<Refiner> refiners_;
  std::array<float, Mixer::kLanes> opinions_{};
  Mixer lastMixer_;
  float p_ = 0.5f;

  std::uint32_t partialByte_ = 1;  // the bits of the current byte so far, after a leading 1
  std::size_t bitsSeen_ = 0;       // how many bits that is

  // Aspects of the situation that stay the same for a whole byte.
  std::size_t part_ = 0;
  std::size_t elementClass_ = 0;
  std::size_t wordClass_ = 0;
  std::size_t knownLengths_ = 0;  // how many of the last-bytes contexts have occurred before
};

}  // namespace xmlpack
