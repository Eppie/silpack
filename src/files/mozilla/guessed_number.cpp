#include "files/mozilla/guessed_number.h"

#include <algorithm>
#include <array>

#include "core/hash.h"

namespace silpack::mozilla {
namespace {

constexpr std::size_t kChoiceContexts = 3;  // in addition to those of the caller
constexpr std::size_t kDigitContexts = 3;

}  // namespace

GuessedNumber::GuessedNumber(const Options& options)
    : choice_({.bits = kChoiceBits,
               .contexts = options.contexts + kChoiceContexts,
               .hints = 0,
               .mixerContextSizes = {16, 256},
               .tableBits = options.tableBits}),
      digits_({.bits = 8,
               .contexts = options.contexts + kDigitContexts,
               .hints = 1,
               .mixerContextSizes = {8},
               .tableBits = options.tableBits}) {}

std::uint64_t GuessedNumber::code(SymbolCoder& coder, std::uint64_t value, std::size_t bytes, Guesses guesses,
                                  std::initializer_list<std::uint64_t> contexts) {
  const auto guess = codeGuess(coder, value, guesses, contexts);
  return guess ? *guess : codeBytes(coder, value, bytes, contexts);
}

std::optional<std::uint64_t> GuessedNumber::codeGuess(SymbolCoder& coder, std::uint64_t value,
                                                      Guesses guesses,
                                                      std::initializer_list<std::uint64_t> contexts) {
  // A guess that is the same as an earlier one is never chosen.
  std::uint64_t useful = 0;
  std::uint32_t choice = 0;
  std::uint32_t number = 0;
  for (auto guess = guesses.begin(); guess != guesses.end(); ++guess) {
    ++number;
    if (!*guess || std::find(guesses.begin(), guess, *guess) != guess) continue;
    useful |= std::uint64_t{1} << number;
    if (choice == 0 && **guess == value) choice = number;
  }

  contexts_.assign(
      {hashOf({useful, recent_ & 0xF}), hashOf({useful, recent_ & 0xFFF}), hashOf({recent_ & 0xFFFFF})});
  for (const std::uint64_t context : contexts) contexts_.push_back(hashOf({context, useful}));
  const std::array<std::size_t, 2> mixerContexts = {recent_ & 15, hashOf({useful}) >> 56};
  choice_.begin(contexts_, {}, mixerContexts);
  choice = coder.codeWith(choice_, choice);
  recent_ = recent_ << kChoiceBits | choice;
  // The input of the decompressor may be damaged, so the choice need not make sense.
  if (choice == 0 || choice > guesses.size()) return std::nullopt;
  return (guesses.begin() + choice - 1)->value_or(0);
}

std::uint64_t GuessedNumber::codeBytes(SymbolCoder& coder, std::uint64_t value, std::size_t bytes,
                                       std::initializer_list<std::uint64_t> contexts) {
  std::uint64_t result = 0;
  for (std::size_t i = bytes; i-- > 0;) {
    const std::uint64_t before = hashOf({i, result});
    const bool sameSoFar = i + 1 == bytes || previous_ >> 8 * (i + 1) == result;
    const auto usual = static_cast<std::uint32_t>(previous_ >> 8 * i & 0xFF);
    contexts_.assign({before, hashOf({i, sameSoFar, usual}), hashOf({i, result & 0xFF})});
    for (const std::uint64_t context : contexts) contexts_.push_back(hashOf({context, before}));
    const std::array<Hint, 1> hints = {Hint{sameSoFar ? std::optional(usual) : std::nullopt, i}};
    const std::array<std::size_t, 1> mixerContexts = {i};
    digits_.begin(contexts_, hints, mixerContexts);
    result = result << 8 | coder.codeWith(digits_, static_cast<std::uint32_t>(value >> 8 * i & 0xFF));
  }
  previous_ = result;
  return result;
}

}  // namespace silpack::mozilla
