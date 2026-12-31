#include "files/ooffice/jump_table_coder.h"

#include <algorithm>

#include "core/hash.h"

namespace silpack::ooffice {

using std::uint64_t;
using Guess = FieldModel::Guess;

JumpTableCoder::JumpTableCoder(FieldCoder& coder, const X86InstructionState& state)
    : coder_(coder),
      state_(state),
      places_({.features = kFeatures, .situations = 4, .tableBits = 14}),
      size_({.name = "table size", .sets = {2}, .tableBits = 14}),
      case_({.name = "table case", .sets = {4}, .tableBits = 16, .scorer = &places_}),
      index_({.name = "table index", .sets = {1}, .tableBits = 16}) {}

void JumpTableCoder::begin(std::uint32_t defaultCase) {
  last_ = beforeLast_ = most_ = count_ = 0;
  defaultCase_ = defaultCase;
  uses_.assign(state_.casePlaces.size(), 0);
}

std::uint32_t JumpTableCoder::codeSize(std::uint32_t size, std::uint32_t expected) {
  std::uint32_t result = 0;
  for (int i = 1; i >= 0; --i) {
    const uint64_t s = hashOf({result, static_cast<uint64_t>(i)});
    Guess guess;
    if (i == 1 || expected >> 8 == result) guess = {static_cast<int>(expected >> (8 * i) & 0xFF), 0};
    result = result << 8 | coder_.code(size_, size >> (8 * i) & 0xFF,
                                       {.contexts = {s, hashOf({s, expected})},
                                        .guesses = {guess},
                                        .sets = {static_cast<std::size_t>(i)}});
  }
  return result;
}

void JumpTableCoder::describePlaces() {
  if (coder_.isDryRun()) return;
  candidates_.clear();
  features_.clear();
  const auto& places = state_.casePlaces;
  // Cases mostly come in order: count the places from the last case on, and only the new ones.
  const std::uint32_t last = state_.functionStart + last_;
  std::int64_t index = 0, fresh = 0;
  for (std::size_t i = 0; i < places.size(); ++i) {
    if (places[i].position > last) break;
    --index;
    if (uses_[i] == 0 && !places[i].isLabel) --fresh;
  }
  const uint64_t isFirst = count_ == 0;
  const auto near = [](std::int64_t distance) {
    return static_cast<uint64_t>(std::clamp<std::int64_t>(distance, -8, 8));
  };
  for (std::size_t i = 0; i < places.size(); ++i) {
    const X86InstructionState::CasePlace& place = places[i];
    const uint64_t isNew = uses_[i] == 0 && !place.isLabel;
    index += place.position != last || count_ == 0;
    const uint64_t kind = hashOf({place.isAfterFlowEnd, place.isLabel, atMost(uses_[i], 3)});
    const uint64_t isDefault = place.position == defaultCase_, isLast = place.position == last && !isFirst;
    const uint64_t isBeforeLast = count_ > 1 && place.position == state_.functionStart + beforeLast_;
    candidates_.push_back(place.position - state_.functionStart);
    features_.insert(features_.end(),
                     {
                         hashOf({kind, isDefault, isLast}),
                         hashOf({kind, near(index), isFirst}),
                         hashOf({kind, near(fresh), isNew, isFirst}),
                         hashOf({kind, isDefault, isLast, isBeforeLast, last_ == beforeLast_}),
                         hashOf({kind, near(fresh), isDefault, isLast, isNew}),
                         hashOf({near(index), near(fresh), kind, isDefault}),
                         hashOf({kind, isDefault, isLast, state_.functionStart}),
                         hashOf({near(fresh), isNew, last_ == beforeLast_,
                                 state_.functionStart + last_ == defaultCase_, isDefault, isLast}),
                     });
    fresh += isNew;
  }
  places_.describe(candidates_, features_, 24, atMost(count_, 3));
  places_.begin();
}

std::uint32_t JumpTableCoder::codeCase(std::uint32_t offset) {
  describePlaces();
  std::uint32_t result = 0;
  for (int i = 2; i >= 0; --i) {
    const uint64_t s = hashOf({result, static_cast<uint64_t>(i)});
    const auto guess = [&](std::uint32_t value) -> Guess {
      if (value >> (8 * i + 8) != result) return {};
      return {static_cast<int>(value >> (8 * i) & 0xFF), 0};
    };
    result = result << 8 | coder_.code(case_, offset >> (8 * i) & 0xFF,
                                       {.contexts = {s, hashOf({s, last_}), hashOf({s, last_, beforeLast_}),
                                                     hashOf({s, state_.functionStart}),
                                                     hashOf({s, state_.functionStart, last_})},
                                        .guesses = {guess(last_), guess(beforeLast_)},
                                        .sets = {static_cast<std::size_t>(i)}});
  }
  for (std::size_t i = 0; i < uses_.size(); ++i) {
    if (state_.casePlaces[i].position == state_.functionStart + result) ++uses_[i];
  }
  beforeLast_ = last_;
  last_ = result;
  ++count_;
  return result;
}

std::uint8_t JumpTableCoder::codeIndex(std::uint8_t index) {
  Guess guess;
  if (count_ > 0) guess = {static_cast<int>(std::min(most_ + 1, 255u)), last_ == most_};
  const std::uint32_t result =
      coder_.code(index_, index,
                  {.contexts = {last_, hashOf({last_, beforeLast_}), hashOf({last_, most_}),
                                hashOf({last_ == most_, most_}), hashOf({most_, last_, beforeLast_})},
                   .guesses = {guess},
                   .sets = {0}});
  beforeLast_ = last_;
  last_ = result;
  most_ = std::max(most_, result);
  ++count_;
  return static_cast<std::uint8_t>(result);
}

}  // namespace silpack::ooffice
