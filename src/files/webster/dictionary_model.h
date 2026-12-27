#pragma once

#include <cstddef>
#include <string_view>
#include <vector>

#include "core/file_model.h"
#include "files/webster/entry_state.h"

namespace silpack::webster {

// What the shared model gets to know about the text of the dictionary.
class DictionaryModel final : public FileModel {
 public:
  explicit DictionaryModel(const History& history) : FileModel(history), state_(history) {}

  void next(std::uint8_t byte) override { state_.next(byte); }

  int tableBits() const override { return 22; }
  std::size_t tableWays() const override { return 16; }
  int tableBitsOf(std::string_view contextName) const override;
  // The text is long and much the same all through, so the mixers can settle down.
  LearningRates learningRates() const override {
    return {.first = 0.0015f, .firstLate = 0.0002f, .firstHalfway = 1500000.0f, .second = 0.0015f, .refiner = 0.01f,
            .firstSetLate = 0.25f, .firstSetHalfway = 100000.0f};
  }
  std::vector<Context> contexts() const override;
  std::vector<Context> refinerContexts() const override;
  std::vector<Aspect> aspects() const override;
  std::vector<Aspect> mainAspects() const override;
  std::uint64_t currentUnit() const override { return state_.words().current(); }
  const Bytes* plainText() const override { return &state_.plainText(); }
  bool insidePlainText() const override { return true; }

 private:
  EntryState state_;
};

}  // namespace silpack::webster
