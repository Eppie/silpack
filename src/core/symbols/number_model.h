#pragma once

#include <cstddef>
#include <cstdint>

#include "core/symbols/symbol_coder.h"

namespace silpack {

// Predicts a whole number of any size, positive or negative. First comes its sign and
// length in bits, which the contexts should predict well, then the bits themselves.
class NumberModel {
 public:
  explicit NumberModel(int tableBits = 16)
      : size_({.bits = 7, .contexts = 3, .tableBits = tableBits}),
        digits_({.bits = 8, .contexts = 2, .tableBits = tableBits}) {}

  std::int64_t code(SymbolCoder& coder, std::int64_t value, std::uint64_t context1 = 0,
                    std::uint64_t context2 = 0);

  /// A nonnegative quantity that must fit its destination before conversion.
  std::size_t codeBounded(SymbolCoder& coder, std::size_t value, std::size_t maximum,
                          std::uint64_t context1 = 0, std::uint64_t context2 = 0);

 private:
  SymbolModel size_;
  SymbolModel digits_;
};

}  // namespace silpack
