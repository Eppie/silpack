#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/symbols/context_mixing_symbol_model.h"
#include "core/symbols/symbol_coder.h"
#include "files/mozilla/field_compatibility_model.h"
#include "files/mozilla/field_scores.h"
#include "files/mozilla/gif.h"

namespace silpack::mozilla {

// Codes the pixels of pictures that have a palette, in either direction. Most of them are icons.
class PalettePixelCoder {
 public:
  explicit PalettePixelCoder(SymbolCoder& coder);

  /// Everything but the pixels must be there before.
  void code(GifFrame& frame);

 private:
  void codePixels(GifFrame& frame);

  using Colors = std::vector<std::uint32_t>;  // of a whole picture

  SymbolCoder& coder_;
  ContextMixingSymbolModel model_;
  FieldScores<256, 56> scores_;
  FieldCompatibilityModel<256> match_;
  // The latest picture of each size.
  std::map<std::pair<std::size_t, std::size_t>, Colors> latest_;
  // What came after the same surroundings before, in any picture.
  static constexpr std::size_t kMemories = 4;
  struct Memory {
    std::uint32_t color = 0;
    std::uint32_t timesRight = 0;
  };
  std::array<std::unordered_map<std::uint64_t, Memory>, kMemories> memories_;
};

}  // namespace silpack::mozilla
