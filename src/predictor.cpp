#include "predictor.h"

#include <vector>

#include "context_predictor.h"
#include "contexts/last_bytes.h"
#include "mixing_predictor.h"

namespace xmlpack {

std::unique_ptr<Predictor> makePredictor() {
  std::vector<std::unique_ptr<Predictor>> predictors;
  for (int count = 1; count <= 8; ++count) {
    predictors.push_back(std::make_unique<ContextPredictor>(std::make_unique<LastBytes>(count)));
  }
  return std::make_unique<MixingPredictor>(std::move(predictors));
}

}  // namespace xmlpack
