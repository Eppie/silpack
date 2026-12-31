#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "core/file_model.h"
#include "core/text/text_state.h"
#include "files/samba/name_forecast.h"

namespace silpack::samba {

// What the shared model gets to know about the text in `samba`.
class SambaTextModel final : public FileModel {
 public:
  SambaTextModel(const History& history, std::vector<text::Section> sections)
      : FileModel(history), state_(history, std::move(sections), text::TextState::IdentifierMatch::kEnabled) {
    // Only the main stream contains source files. Skip the lists of
    // filenames, code pages and the short chunks of metadata.
    if (state_.size() >= kLongText) names_.emplace();
  }

  void next(std::uint8_t byte) override;

  bool calibrate() const override { return names_.has_value(); }
  // An identifier tends to have a different continuation in ordinary
  // code than in comments, directives, strings and documentation.
  std::size_t predictionRole() const override {
    if (!names_) return 0;
    return (setting() == 0 ? 1 : 5) + std::min<std::size_t>(3, state_.code().tokenLength());
  }
  std::size_t byteForecasts() const override { return names_ ? 3 : 0; }
  std::span<const float> byteForecast(std::size_t i) const override {
    if (i == 2) return names_->wordProbabilities();
    return i ? names_->scopeProbabilities() : names_->probabilities();
  }

  LearningRates learningRates() const override {
    if (!names_) return {};
    return {.first = 0.00125f,
            .firstLate = 0.00065f,
            .firstHalfway = 1500000.0f,
            .second = 0.0025f,
            .firstSetLate = 0.55f,
            .firstSetHalfway = 100000.0f,
            .apmRate = 0.015f,
            .feedbackFraction = 0.75f,
            .normalize = true};
  }
  int tableBits() const override;
  int tableBitsOf(std::string_view name) const override {
    if (name.starts_with("syntax")) return 20;
    if (name.starts_with("letters, no case")) return 21;
    return tableBits();
  }
  std::vector<Context> contexts() const override;
  std::vector<MixerContext> firstLayerMixerContexts() const override;
  std::vector<MixerContext> secondLayerMixerContexts() const override;
  std::uint64_t currentUnit() const override { return state_.code().current(); }

 private:
  /// What the text around us looks like: inside a comment, inside a tag, and so on.
  static constexpr std::size_t kSettings = 16;
  std::size_t setting() const;

  static constexpr std::size_t kLongText = 4'000'000;
  void splitWord();
  std::uint64_t prefix_ = 0, previous_ = 0;  // current and previous parts of a name
  std::uint64_t letters_ = 0;                // five bits per letter, one zero between parts
  bool wasLower_ = false;
  std::uint64_t shape_ = 0, style_ = 0, classes_ = 0;
  std::uint64_t runs_ = 0, punctuation_ = 0, separators_ = 0;
  std::uint8_t previousKind_ = 0;

  text::TextState state_;
  std::optional<NameForecast> names_;
};

}  // namespace silpack::samba
