#pragma once

#include <cstddef>
#include <vector>

#include "core/model/text_forecast.h"
#include "files/samba/text_state.h"

namespace silpack::samba {

// What the shared model gets to know about the text in `samba`.
class TextModel final : public TextForecast {
 public:
  TextModel(const History& history, std::vector<Section> sections)
      : TextForecast(history), state_(history, std::move(sections)) {}

  void next(std::uint8_t byte) override;
  std::vector<Context> refinerContexts() const override;

  int tableBits() const override;
  std::vector<Context> contexts() const override;
  std::vector<Aspect> aspects() const override;
  std::vector<Aspect> mainAspects() const override;
  std::uint64_t currentUnit() const override { return state_.code().current(); }

 private:
  /// What the text around us looks like: inside a comment, inside a tag, and so on.
  static constexpr std::size_t kSettings = 16;
  std::size_t setting() const;

  TextState state_;
};

}  // namespace silpack::samba
