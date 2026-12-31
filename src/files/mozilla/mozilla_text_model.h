#pragma once

#include <cstdint>
#include <span>

#include "core/array.h"
#include "core/file_model.h"
#include "core/model/byte_network.h"
#include "core/symbols/value_history.h"
#include "core/text/text_state.h"
#include "files/mozilla/identifier_forecast.h"
#include "files/mozilla/mozilla_package.h"

namespace silpack::mozilla {

// Scripts and markup use the shared token, line and tag contexts.
// The network learns from these too, along with the bytes of the files.
class MozillaTextModel final : public FileModel {
 public:
  static Array<text::Section> sections(const Array<File*>& files);
  MozillaTextModel(const History& history, const Array<File*>& files);

  void next(std::uint8_t byte) override;
  Array<Context> contexts() const override;
  Array<Context> apmContexts() const override;
  Array<MixerContext> firstLayerMixerContexts() const override;
  Array<MixerContext> secondLayerMixerContexts() const override;
  bool calibrate() const override { return true; }
  std::size_t tableWays() const override { return 8; }
  LearningRates learningRates() const override;
  std::uint64_t currentUnit() const override { return state_.code().current(); }
  std::size_t byteForecasts() const override { return 3; }
  std::span<const float> byteForecast(std::size_t i) const override {
    if (i == 2) return spelling_.probabilities().empty() ? bytes_.probabilities() : spelling_.probabilities();
    return i ? words_.probabilities() : bytes_.probabilities();
  }

 private:
  std::size_t setting() const;
  text::TextState state_;
  IdentifierForecast words_;
  ValueHistory spelling_;
  ByteNetwork bytes_{{.tokenCount = 8192, .hiddenSize = 128, .bpttWindow = 64, .outputLearningRate = 0.017f}};
};

}  // namespace silpack::mozilla
