#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/input/english_words.h"
#include "core/input/letter_match.h"
#include "core/model/prefix_network.h"
#include "core/model/text_forecast.h"
#include "files/xml/xml_document.h"

namespace silpack::xml {

// What the shared model gets to know about `xml`.
class XmlModel final : public TextForecast {
 public:
  explicit XmlModel(const History& history) : TextForecast(history), document_(history) {}

  std::size_t byteForecasts() const override { return 2; }
  std::span<const float> byteForecast(std::size_t which) const override {
    if (which == 0) return TextForecast::byteForecast(0);
    if (insideText()) return spelling_.chances();
    static const auto flat = [] {
      std::array<float, 256> p;
      p.fill(1.0f / 256);
      return p;
    }();
    return flat;
  }

  void next(std::uint8_t byte) override;
  std::vector<Context> refinerContexts() const override;

  std::vector<Context> contexts() const override;
  std::vector<Aspect> aspects() const override;
  std::vector<Aspect> mainAspects() const override;

  std::uint64_t currentUnit() const override;
  const Bytes* plainText() const override { return &document_.words().plainText(); }
  bool insidePlainText() const override { return insideText(); }

 private:
  bool insideText() const { return document_.part() == XmlDocument::Part::kText; }
  std::size_t part() const { return static_cast<std::size_t>(document_.part()); }
  std::size_t fileKind() const { return static_cast<std::size_t>(document_.tar().fileKind()); }
  std::size_t elementClass() const;
  std::size_t placeInUnit() const;

  // Only the prose, including the brackets at each end of a stretch of text.
  // The next letter often comes from a different edition of the same document.
  void readText(std::uint8_t byte);
  static constexpr std::uint32_t kWord = 256;
  static constexpr std::uint32_t kEnding = kWord + 16384;
  static constexpr std::uint32_t kSetting = kEnding + 4096;
  static constexpr std::uint32_t kTokens = kSetting + 4096;

  XmlDocument document_;
  EnglishWords forms_;
  PrefixNetwork spelling_{{.tokens = kTokens, .cells = 160, .horizon = 64, .outputRate = .04f}};
  LetterMatch match_{12, 5};
};

}  // namespace silpack::xml
