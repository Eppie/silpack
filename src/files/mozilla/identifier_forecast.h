#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/text/text_state.h"
#include "files/mozilla/field_compatibility_model.h"
#include "files/mozilla/field_scores.h"

namespace silpack::mozilla {

// Choose an identifier among the most recent names, taking into account where
// each name occurred and what surrounded it. The forecast is conditional on
// seeing another such name, so the mixers decide when to use it.
class IdentifierForecast {
 public:
  void next(const text::TextState& state, std::size_t setting);
  std::span<const float> probabilities() const { return probabilities_; }
  std::uint64_t part(std::size_t age) const { return parts_[age]; }

 private:
  void choose(const text::TextState& state, std::size_t setting);
  void remember(std::size_t end, std::uint8_t delimiter);

  static constexpr std::size_t kCandidates = 32;
  struct Word {
    std::uint64_t name = 0, previous = 0, earlier = 0;
    std::uint64_t bracket = 0, shape = 0, first = 0;
    std::size_t start = 0, length = 0, section = 0, clock = 0;
    std::uint32_t frequency = 0, kind = 0, setting = 0;
    std::uint8_t before = 0, after = 0;
  };
  FieldScores<kCandidates, 27> scores_;
  FieldCompatibilityModel<kCandidates> match_;
  std::span<const float> weights_;
  std::array<float, 256> probabilities_{};
  std::array<Word, kCandidates> words_{};
  std::size_t count_ = 0;
  std::size_t clock_ = 0;
  Word current_;
  std::array<std::uint64_t, 3> parts_{};
  bool lower_ = false;
};

}  // namespace silpack::mozilla
