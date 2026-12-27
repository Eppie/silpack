#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/input/word_state.h"
#include "core/model/text_forecast.h"

namespace silpack::reymont {

// What the shared model gets to know about the text of the novel.
class TextModel final : public TextForecast {
 public:
  explicit TextModel(const History& history) : TextForecast(history) { words_.next(true, '\n'); }

  void next(std::uint8_t byte) override;
  std::vector<Context> refinerContexts() const override;

  int tableBits() const override { return 21; }
  std::vector<Aspect> aspects() const override;
  std::vector<Aspect> mainAspects() const override;
  std::vector<Context> contexts() const override;
  std::uint64_t currentUnit() const override { return words_.current(); }

 private:
  WordState words_;
};

}  // namespace silpack::reymont
