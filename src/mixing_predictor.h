#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "predictor.h"
#include "weight_selector.h"

namespace xmlpack {

// Context mixing: blends the predictions of several other predictors into one. The
// blend is a weighted sum of logits, ln(p / (1 - p)), which lets a confident input
// outvote an unsure one. There are several sets of weights, and the selector picks one
// for each byte. The set in use is trained after every bit to favor whichever inputs
// have been right.
class MixingPredictor final : public Predictor {
 public:
  MixingPredictor(std::vector<std::unique_ptr<Predictor>> inputs,
                  std::unique_ptr<WeightSelector> selector);

  Probability p1() const override;
  void update(int bit) override;

 private:
  void mix();

  std::vector<std::unique_ptr<Predictor>> inputs_;
  std::vector<float> logits_;
  std::unique_ptr<WeightSelector> selector_;
  std::vector<std::vector<float>> weightSets_;
  std::size_t currentSet_ = 0;
  std::uint32_t partialByte_ = 1;  // the bits of the current byte so far, after a leading 1
  float p_ = 0.5f;
};

}  // namespace xmlpack
