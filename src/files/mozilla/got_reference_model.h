#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

#include "core/symbols/context_mixing_symbol_model.h"
#include "files/mozilla/field_scores.h"

namespace silpack::mozilla {

// What a slot of the global offset table stands for. Code reaches everything outside its own
// library through these.
struct GotEntry {
  /// The same for the same name in all libraries. Slots without a name have numbers from
  /// kUnnamed up, in order.
  std::uint32_t identity = 0;
  std::uint64_t value = 0;
  std::uint64_t classNameHash = 0;  // a hash of the class that the name belongs to
  static constexpr std::uint32_t kUnnamed = 0xF000;
};

// Predict a global offset table reference by symbol identity. Each library has
// different slot numbers, but the same names often follow one another.
class GotReferenceModel {
 public:
  static constexpr std::uint32_t kNoSlot = 0xFFFF;
  static constexpr std::uint32_t kNoPrefix = 256;  // predicting the high byte
  static constexpr std::size_t kGuesses = 4;

  void beginLibrary(std::span<const GotEntry> gotEntries);
  const auto& recent() const { return lastSlots_; }
  std::uint64_t lastOwner() const;

  struct Load {
    std::size_t index;
    std::uint32_t reg;
    std::uint32_t arguments;
    std::uint64_t first, second;  // contents of the first two argument registers
    std::uint64_t previousOperation;
    std::uint64_t last, lastTwo, lastThree;  // hashes of the preceding instructions
    std::uint64_t methodNameHash;
    std::uint64_t previousOwner;
    std::size_t sinceStart;
  };

  // Score entire identities once. For each byte, filter the scores and
  // legal values by the high byte already decoded, if any.
  std::array<Hint, kGuesses> predict(const Load& load);
  std::span<const float> forecast(std::uint32_t prefix);
  std::span<const bool> possible(std::uint32_t prefix) const { return possible_[prefix]; }
  std::size_t remember(const Load& load, std::uint32_t id);

 private:
  Hint followingSymbol() const;
  void chooseCandidates(std::span<const Hint> guesses);
  void score(const Load& load, std::span<const Hint> guesses);
  void rememberFirstUse(std::size_t slot, std::uint32_t id);

  std::span<const GotEntry> gotEntries_;
  std::unordered_map<std::uint32_t, std::uint32_t> slotOf_;  // by identity
  using Prefixes = std::array<bool, 512>;
  std::vector<Prefixes> possible_;
  std::array<std::uint64_t, 4> situations_{};
  static constexpr std::size_t kCandidates = 96;
  struct SlotUse {
    std::uint32_t reg = 32;
    std::size_t latest = 0, count = 0;
    bool included = false;
  };
  std::vector<SlotUse> slotUse_;
  std::vector<std::size_t> recentSlots_;
  std::vector<std::size_t> candidates_;
  FieldScores<kCandidates, 24> slotScores_;
  std::span<const float> slotProbabilities_;
  std::array<float, 256> slotForecast_{};
  std::array<std::uint32_t, 3> lastSlots_{};
  std::vector<char> isUsed_;       // for each slot: whether the code has used it
  std::size_t lastFirstUse_ = 0;   // the slot that was used for the first time most recently
  std::size_t lastLocalSlot_ = 0;  // the same for those without a name
  std::uint32_t firstUses_ = 0;    // whether the latest ones were next to each other
  std::unordered_map<std::uint64_t, std::array<std::uint32_t, 4>> slotsAfter_;  // by situation
};

}  // namespace silpack::mozilla
