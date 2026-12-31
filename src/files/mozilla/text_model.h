#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "core/file_model.h"
#include "core/model/byte_network.h"
#include "core/symbols/value_history.h"
#include "core/text/text_state.h"
#include "files/mozilla/identifier_forecast.h"
#include "files/mozilla/package.h"

namespace silpack::mozilla {

// Scripts and markup use the shared token, line and tag contexts.
// The network learns from these too, along with the bytes of the files.
class TextModel final : public FileModel {
 public:
  static std::vector<text::Section> sections(const std::vector<File*>& files);
  TextModel(const History& history, const std::vector<File*>& files);

  void next(std::uint8_t byte) override;
  std::vector<Context> contexts() const override;
  std::vector<Context> refinerContexts() const override;
  std::vector<Aspect> aspects() const override;
  std::vector<Aspect> mainAspects() const override;
  bool calibrate() const override { return true; }
  std::size_t tableWays() const override { return 8; }
  LearningRates learningRates() const override;
  std::uint64_t currentUnit() const override { return state_.code().current(); }
  std::size_t byteForecasts() const override { return 3; }
  std::span<const float> byteForecast(std::size_t i) const override {
    if (i == 2) return spelling_.chances().empty() ? bytes_.chances() : spelling_.chances();
    return i ? words_.chances() : bytes_.chances();
  }

 private:
  std::size_t setting() const;
  text::TextState state_;
  IdentifierForecast words_;
  ValueHistory spelling_;
  ByteNetwork bytes_{{.tokens = 8192, .cells = 128, .horizon = 64, .outputRate = 0.017f}};
};

}  // namespace silpack::mozilla
