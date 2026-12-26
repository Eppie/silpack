#pragma once

#include <cstdint>
#include <vector>

#include "core/file_model.h"
#include "core/input/word_state.h"

namespace silpack::mozilla {

// What the shared model gets to know about the scripts, style sheets, pages and other text.
class TextModel final : public FileModel {
 public:
  explicit TextModel(const History& history) : FileModel(history) {}

  void next(std::uint8_t byte) override { words_.next(true, byte); }

  std::vector<Context> contexts() const override;
  std::vector<Aspect> aspects() const override;
  int tableBits() const override { return 21; }

  std::uint64_t currentUnit() const override { return words_.current(); }

 private:
  WordState words_;
};

}  // namespace silpack::mozilla
