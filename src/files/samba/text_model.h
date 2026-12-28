#pragma once

#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

#include "core/file_model.h"
#include "core/text/text_state.h"
#include "files/samba/name_forecast.h"

namespace silpack::samba {

// What the shared model gets to know about the text in `samba`.
class TextModel final : public FileModel {
 public:
  TextModel(const History& history, std::vector<text::Section> sections)
      : FileModel(history), state_(history, std::move(sections), text::TextState::IdentifierMatch::kEnabled) {
    // Only the main stream contains source files. Skip the lists of
    // filenames, code pages and the short chunks of metadata.
    if (state_.size() >= kLongText) names_.emplace();
  }

  void next(std::uint8_t byte) override {
    state_.next(byte);
    if (names_) names_->next(byte, state_);
  }

  std::size_t byteForecasts() const override { return names_ ? 3 : 0; }
  std::span<const float> byteForecast(std::size_t i) const override {
    if (i == 2) return names_->wordChances();
    return i ? names_->scopeChances() : names_->chances();
  }

  int tableBits() const override;
  std::vector<Context> contexts() const override;
  std::vector<Aspect> aspects() const override;
  std::vector<Aspect> mainAspects() const override;
  std::uint64_t currentUnit() const override { return state_.code().current(); }

 private:
  /// What the text around us looks like: inside a comment, inside a tag, and so on.
  static constexpr std::size_t kSettings = 16;
  std::size_t setting() const;

  static constexpr std::size_t kLongText = 4'000'000;
  text::TextState state_;
  std::optional<NameForecast> names_;
};

}  // namespace silpack::samba
