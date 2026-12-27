#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "core/file_model.h"
#include "core/model/byte_network.h"
#include "files/mozilla/identifier_forecast.h"
#include "files/mozilla/package.h"
#include "files/samba/text_state.h"

namespace silpack::mozilla {

// Scripts and markup use the token, line and tag contexts of the Samba sources.
// The network learns from these too, along with the bytes of the files.
class TextModel final : public FileModel {
 public:
  TextModel(const History& history, const std::vector<File*>& files);

  void next(std::uint8_t byte) override;
  std::vector<Context> contexts() const override;
  std::vector<Context> refinerContexts() const override;
  std::vector<Aspect> aspects() const override;
  std::vector<Aspect> mainAspects() const override;
  std::size_t tableWays() const override { return 8; }
  LearningRates learningRates() const override;
  std::uint64_t currentUnit() const override { return state_.code().current(); }
  std::size_t byteForecasts() const override { return 2; }
  std::span<const float> byteForecast(std::size_t i) const override {
    return i ? words_.chances() : bytes_.chances();
  }

 private:
  std::size_t setting() const;
  samba::TextState state_;
  IdentifierForecast words_;
  ByteNetwork bytes_{{.tokens = 8192, .cells = 144, .horizon = 64, .outputRate = 0.035f}};
};

}  // namespace silpack::mozilla
