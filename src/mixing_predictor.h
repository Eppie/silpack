#pragma once

#include <memory>
#include <vector>

#include "predictor.h"

namespace xmlpack {

// Context mixing: blends the predictions of several other predictors into one. The
// blend is a weighted sum of logits, ln(p / (1 - p)), which lets a confident input
// outvote an unsure one. The weights are trained after every bit to favour whichever
// inputs have been right.
class MixingPredictor final : public Predictor {
 public:
  explicit MixingPredictor(std::vector<std::unique_ptr<Predictor>> inputs);

  Probability p1() const override;
  void update(int bit) override;

 private:
  void mix();

  std::vector<std::unique_ptr<Predictor>> inputs_;
  std::vector<float> logits_;
  std::vector<float> weights_;
  float p_ = 0.5f;
};

}  // namespace xmlpack
