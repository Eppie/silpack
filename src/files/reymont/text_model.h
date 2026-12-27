#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/file_model.h"
#include "core/input/word_state.h"

namespace silpack::reymont {

// What the shared model gets to know about the text of the novel.
class TextModel final : public FileModel {
 public:
  explicit TextModel(const History& history) : FileModel(history) { words_.next(true, '\n'); }

  void next(std::uint8_t byte) override { words_.next(true, byte); }

  int tableBits() const override { return 22; }
  std::vector<Context> contexts() const override;
  std::uint64_t currentUnit() const override { return words_.current(); }

 private:
  WordState words_;
};

}  // namespace silpack::reymont
