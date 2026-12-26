#include "predictor.h"

#include "model/blended_predictor.h"

namespace xmlpack {

std::unique_ptr<Predictor> makePredictor() { return std::make_unique<BlendedPredictor>(); }

}  // namespace xmlpack
