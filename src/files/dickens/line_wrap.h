#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "core/bytes.h"
#include "core/symbols/symbol_coder.h"
#include "core/symbols/symbol_model.h"

namespace silpack::dickens {

/// Joins the lines of each paragraph: takes out the line breaks that only wrap it. A break
/// after a space or a hyphen goes away, any other becomes a space. Short lines keep their
/// breaks, so that verse, lists and headings stay as they are. `text` has line feeds only.
Bytes unwrap(ByteView text);

// Codes where unwrap() took out line breaks. Nearly all of them follow from the width of the
// lines: a line ends where the next word would not fit anymore.
class WrapCoder {
 public:
  explicit WrapCoder(SymbolCoder& coder) : coder_(coder) {}

  /// Returns the text before unwrap(). When decoding, `original` is ignored.
  Bytes code(ByteView unwrapped, ByteView original, std::size_t maxSize);

 private:
  enum Choice : std::uint32_t { kKeep, kBreakInstead, kBreakAfter };

  /// The longest of the recent lines that unwrap() joined.
  std::int64_t width() const;

  SymbolCoder& coder_;
  SymbolModel model_{{.bits = 2, .contexts = 4, .tableBits = 14}};
  std::array<std::int64_t, 32> recentLengths_{};
  std::size_t lines_ = 0;
  std::uint32_t lastBreak_ = kKeep;
};

}  // namespace silpack::dickens
