#include "predictor.h"

#include <utility>
#include <vector>

#include "context_predictor.h"
#include "contexts/last_bytes.h"
#include "contexts/word_context.h"
#include "contexts/xml_context.h"
#include "mixing_predictor.h"
#include "weight_selector.h"

namespace xmlpack {

std::unique_ptr<Predictor> makePredictor() {
  std::vector<std::unique_ptr<Context>> contexts;
  for (int count = 1; count <= 8; ++count) contexts.push_back(std::make_unique<LastBytes>(count));
  for (const auto function :
       {xml::tagPosition, xml::tagHistory, xml::closingTag, xml::valueInField, xml::repeatField,
        xml::repeatPreceding, xml::repeatRecent, xml::repeatPlayer}) {
    contexts.push_back(std::make_unique<XmlContext>(function));
  }
  for (std::size_t previousWords = 0; previousWords <= WordContext::kMaxPreviousWords; ++previousWords) {
    contexts.push_back(std::make_unique<WordContext>(previousWords));
  }

  std::vector<std::unique_ptr<Predictor>> predictors;
  for (auto& context : contexts) {
    predictors.push_back(std::make_unique<ContextPredictor>(std::move(context)));
  }
  return std::make_unique<MixingPredictor>(std::move(predictors),
                                           std::make_unique<XmlPartSelector>());
}

}  // namespace xmlpack
