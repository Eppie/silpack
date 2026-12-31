#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <vector>

#include "core/symbols/context_mixing_symbol_model.h"
#include "core/symbols/symbol_coder.h"

namespace silpack::mozilla {

// Codes numbers that can usually be worked out in one of several ways: first which of the guesses
// is right, and only if none is, the number itself.
class GuessedNumber {
 public:
  struct Options {
    std::size_t guesses = 1;   // at most 15
    std::size_t contexts = 1;  // how many come with every number
    int tableBits = 16;
  };
  using Guesses = std::initializer_list<std::optional<std::uint64_t>>;

  explicit GuessedNumber(const Options& options);

  /// The number has `bytes` bytes. Put the most reliable guesses first.
  std::uint64_t code(SymbolCoder& coder, std::uint64_t value, std::size_t bytes, Guesses guesses,
                     std::initializer_list<std::uint64_t> contexts);

  /// Only codes which guess is right. Returns nothing if none is.
  std::optional<std::uint64_t> codeGuess(SymbolCoder& coder, std::uint64_t value, Guesses guesses,
                                         std::initializer_list<std::uint64_t> contexts);

  /// Which guess was right the last time, counting from 1, or 0.
  std::size_t lastChoice() const { return recent_ & 15; }

 private:
  static constexpr int kChoiceBits = 4;

  std::uint64_t codeBytes(SymbolCoder& coder, std::uint64_t value, std::size_t bytes,
                          std::initializer_list<std::uint64_t> contexts);

  ContextMixingSymbolModel choice_;
  ContextMixingSymbolModel digits_;
  std::vector<std::optional<std::uint64_t>> contexts_;
  std::uint64_t recent_ = 0;    // the latest choices, 4 bits each
  std::uint64_t previous_ = 0;  // the latest number that had to be spelled out
};

}  // namespace silpack::mozilla
