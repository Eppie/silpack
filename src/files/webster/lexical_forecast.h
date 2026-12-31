#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "core/model/word_prefix_predictor.h"
#include "files/webster/entry_state.h"
#include "files/webster/word_roles.h"

namespace silpack::webster {

// A recurrent word model that forecasts the spelling of an entire word, letter by letter.
// It keeps the same state through the word, with different output weights for each prefix.
// E.g. after "th" it learns to choose among "e", "a", "i", " " and so on. This gives it
// a vocabulary that grows online, without evaluating every known word at each step.
class LexicalForecast {
 public:
  void next(std::uint8_t byte, const EntryState& state);
  void beginBlock() { network_.beginBlock(); }
  void import(const LexicalForecast& other) { network_.import(other.network_); }
  GruPredictor& network() { return network_.network(); }
  std::span<const float> probabilities() const { return network_.probabilities(); }
  void continueFrom(LexicalForecast& other) {
    network_.continueFrom(other.network_);
    roles_.continueFrom(other.roles_);
    word_ = other.word_;
    length_ = other.length_;
  }

 private:
  void advance(std::uint8_t byte, const EntryState& state);

  static constexpr std::uint32_t kPlace = 256;
  static constexpr std::uint32_t kWord = kPlace + EntryState::kPlaces;
  static constexpr std::uint32_t kEnding = kWord + 32768;
  static constexpr std::uint32_t kStem = kEnding + 4096;
  static constexpr std::uint32_t kSubject = kStem + 4096;
  static constexpr std::uint32_t kPart = kSubject + 1024;
  static constexpr std::uint32_t kRole = kPart + 256;
  static constexpr std::uint32_t kTokens = kRole + WordRoles::kRoles;

  WordPrefixPredictor network_{{.tokenCount = kTokens,
                                .hiddenSize = 224,
                                .bpttWindow = 96,
                                .recurrentLearningRate = 0.0028f,
                                .outputLearningRate = 0.026f,
                                .tokenBeta1 = 0.58f}};
  WordRoles roles_;
  std::uint64_t word_ = 0;
  std::size_t length_ = 0;
};

}  // namespace silpack::webster
