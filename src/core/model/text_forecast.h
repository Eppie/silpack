#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <initializer_list>

#include "core/file_model.h"
#include "core/hash.h"
#include "core/input/word_state.h"
#include "core/model/byte_network.h"

namespace silpack {

// Shared predictions for text with words. Each format supplies the setting it has
// already recognized, such as an XML element or the shape of a token in C.
class TextForecast : public FileModel {
 public:
  explicit TextForecast(const History& history, std::size_t hiddenSize = 192)
      : FileModel(history),
        network_(
            {.tokenCount = 16384, .hiddenSize = hiddenSize, .bpttWindow = 64, .outputLearningRate = 0.04f}) {}

  std::size_t byteForecasts() const override { return 1; }
  std::span<const float> byteForecast(std::size_t) const override { return network_.probabilities(); }
  std::size_t tableWays() const override { return 8; }
  LearningRates learningRates() const override {
    return {.first = 0.0015f,
            .firstLate = 0.00035f,
            .firstHalfway = 1500000.0f,
            .second = 0.002f,
            .firstSetLate = 0.35f,
            .firstSetHalfway = 100000.0f,
            .apmRate = 0.012f};
  }

 protected:
  void advance(std::uint8_t byte, const WordState& words, std::uint64_t setting) {
    // Give each hint its own range of token numbers.
    const std::array<std::uint32_t, 3> hints = {static_cast<std::uint32_t>(words.current() >> 51),
                                                8192u + static_cast<std::uint32_t>(words.previous(1) >> 52),
                                                12288u + static_cast<std::uint32_t>(setting >> 52)};
    network_.next(byte, hints);
  }

  std::vector<Context> textApmContexts(const WordState& words, Context setting) const {
    return {
        {"word so far, word before", [&words] { return hashOf({words.current(), words.previous(1)}); }},
        setting,
        {"forecast of the next byte",
         [this] {
           const auto p = network_.probabilities();
           const auto best = std::max_element(p.begin(), p.end());
           return hashOf(
               {static_cast<std::uint64_t>(best - p.begin()), static_cast<std::uint64_t>(*best * 8)});
         }},
    };
  }

 private:
  ByteNetwork network_;
};

}  // namespace silpack
