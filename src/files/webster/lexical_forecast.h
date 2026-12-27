#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

#include "core/model/sequence_network.h"
#include "files/webster/entry_state.h"
#include "files/webster/word_roles.h"

namespace silpack::webster {

// A recurrent word model that forecasts the spelling of an entire word, letter by letter.
// It keeps the same state through the word, with different output weights for each prefix.
// E.g. after "th" it learns to choose among "e", "a", "i", " " and so on. This gives it
// a vocabulary that grows online, without evaluating every known word at each step.
class LexicalForecast {
 public:
  LexicalForecast();
  void next(std::uint8_t byte, const EntryState& state);
  std::span<const float> chances() const { return chances_; }

 private:
  struct Continuation {
    std::uint8_t byte;
    std::uint32_t item;
  };
  struct Prefix {
    std::vector<Continuation> known;
    std::uint32_t other = 0;
  };

  void learnLetter(std::uint8_t byte);
  void forecastLetter();
  void advance(std::uint8_t byte, const EntryState& state);
  void forecastStart();

  static constexpr std::uint32_t kPlace = 256;
  static constexpr std::uint32_t kWord = kPlace + EntryState::kPlaces;
  static constexpr std::uint32_t kEnding = kWord + 32768;
  static constexpr std::uint32_t kStem = kEnding + 4096;
  static constexpr std::uint32_t kSubject = kStem + 4096;
  static constexpr std::uint32_t kPart = kSubject + 1024;
  static constexpr std::uint32_t kRole = kPart + 256;
  static constexpr std::uint32_t kTokens = kRole + WordRoles::kRoles;

  SequenceNetwork network_{
      {.tokens = kTokens, .cells = 256, .horizon = 96, .rate = 0.002f, .outputRate = 0.03f}};
  WordRoles roles_;
  std::size_t output_ = network_.addOutput(256);
  std::array<float, 256> chances_{};
  std::unordered_map<std::uint64_t, Prefix> prefixes_;
  std::vector<std::uint32_t> items_;
  Prefix* prefix_ = nullptr;
  std::uint32_t nextItem_ = 1;
  std::uint64_t word_ = 0;
  std::size_t length_ = 0;
};

}  // namespace silpack::webster
