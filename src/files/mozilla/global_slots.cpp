#include "files/mozilla/global_slots.h"

#include <algorithm>
#include <bit>

#include "core/hash.h"
#include "files/mozilla/alpha.h"
#include "files/mozilla/code_coder.h"

namespace silpack::mozilla {

using std::uint32_t;
using std::uint64_t;

// Only the mapping from identity to position and the usage of individual
// positions reset here. Learned scores and symbol sequences span libraries.
void GlobalSlots::beginLibrary(std::span<const GlobalSlot> slots) {
  slots_ = slots;
  slotOf_.clear();
  slotUse_.assign(slots.size(), {});
  recentSlots_.clear();
  possible_.assign(kNoPrefix + 1, {});
  const auto allow = [&](uint32_t id) {
    for (uint32_t high = (id >> 8) + 256; high; high >>= 1) possible_[kNoPrefix][high] = true;
    for (uint32_t low = (id & 255) + 256; low; low >>= 1) possible_[id >> 8][low] = true;
  };
  allow(kNoSlot);
  for (const auto& slot : slots) allow(slot.identity & 0xFFFF);
  for (std::size_t i = 0; i < slots.size(); ++i) slotOf_.emplace(slots[i].identity, static_cast<uint32_t>(i));
  isUsed_.assign(std::max<std::size_t>(slots.size(), 1), 0);
  lastFirstUse_ = 0;
  lastLocalSlot_ = 0;
}

uint64_t GlobalSlots::lastOwner() const {
  const auto last = slotOf_.find(lastSlots_[0]);
  return last == slotOf_.end() ? 0 : slots_[last->second].owner;
}

std::array<Hint, GlobalSlots::kGuesses> GlobalSlots::predict(const Load& load) {
  const uint32_t a = load.reg;
  // The slots are roughly in the order in which the linker came across them, or the other way
  // round. So where the code uses one for the first time, it is often next to the previous such one.
  std::array<Hint, kGuesses> guesses;
  const bool isCall = a == kProcedure;
  const auto isUnused = [&](std::size_t slot) { return slot < slots_.size() && !isUsed_[slot]; };
  const std::size_t recent = (firstUses_ & 63) + 64 * isCall;
  if (isUnused(lastFirstUse_ + 1)) guesses[0] = {slots_[lastFirstUse_ + 1].identity, recent};
  if (isUnused(lastFirstUse_ - 1)) guesses[1] = {slots_[lastFirstUse_ - 1].identity, recent};
  if (isUnused(lastLocalSlot_ + 1)) guesses[2] = {slots_[lastLocalSlot_ + 1].identity, recent};
  // Otherwise, the same names follow each other in many libraries, but not every library has them.
  situations_ = {hashOf({load.lastThree, a}), hashOf({load.lastTwo, a, 2}),
                 hashOf({lastSlots_[0], lastSlots_[1], isCall, 3}), hashOf({load.last, a, 4})};
  guesses[3] = followingSymbol();
  chooseCandidates(guesses);
  score(load, guesses);
  return guesses;
}

Hint GlobalSlots::followingSymbol() const {
  for (std::size_t i = 0; i < situations_.size(); ++i) {
    const auto known = slotsAfter_.find(situations_[i]);
    if (known == slotsAfter_.end()) continue;
    for (std::size_t k = 0; k < known->second.size(); ++k) {
      const auto slot = slotOf_.find(known->second[k]);
      if (slot == slotOf_.end()) continue;
      return {slot->first, (i * 4 + k) * 2 + (isUsed_[slot->second] != 0)};
    }
  }
  return {};
}

void GlobalSlots::chooseCandidates(std::span<const Hint> guesses) {
  candidates_.clear();
  const auto add = [&](std::size_t i) {
    if (i < slots_.size() && candidates_.size() < kCandidates && !slotUse_[i].included) {
      slotUse_[i].included = true;
      candidates_.push_back(i);
    }
  };
  for (const auto& guess : guesses) {
    if (!guess.value) continue;
    const auto found = slotOf_.find(*guess.value);
    if (found != slotOf_.end()) add(found->second);
  }
  for (std::size_t delta = 1; delta <= 8; ++delta) {
    add(lastFirstUse_ + delta);
    add(lastFirstUse_ - delta);
    add(lastLocalSlot_ + delta);
  }
  for (const std::size_t slot : recentSlots_) add(slot);
}

// A first use tends to be near the last first use. Repeated references tend to
// be to a few recent slots. Estimate both probabilities together, using the symbol's
// identity in other libraries too.
void GlobalSlots::score(const Load& load, std::span<const Hint> guesses) {
  const uint32_t a = load.reg;
  const uint64_t owner = load.previousOwner;
  const bool call = a == kProcedure;
  const auto score = [&](uint32_t i) {
    const std::size_t pos = candidates_[i];
    const auto& slot = slots_[pos];
    const auto& use = slotUse_[pos];
    const bool local = slot.identity >= GlobalSlot::kUnnamed;
    const auto id = slot.identity;
    const uint64_t gap = load.index - use.latest;
    const uint64_t age = use.count ? std::min<std::size_t>(gap, 20) : 21;
    const uint64_t level = use.count ? static_cast<uint64_t>(std::bit_width(gap)) : 30;
    const uint64_t count = static_cast<uint64_t>(std::bit_width(use.count));
    const uint64_t distance = pos - (local ? lastLocalSlot_ : lastFirstUse_);
    const uint64_t near = distance + 16 <= 32 ? distance + 16 : 33;
    const auto match = std::ranges::find(guesses, id, &Hint::value);
    const uint64_t predicted =
        match == guesses.end() ? 0 : static_cast<uint64_t>(match - guesses.begin()) + 1;
    slotScores_.score(i, {hashOf({id, call}),
                          hashOf({a, use.reg, local}),
                          hashOf({predicted, firstUses_ & 15, call}),
                          hashOf({call, local, near, count == 0}),
                          hashOf({call, level, count}),
                          hashOf({call, age}),
                          hashOf({call, slot.owner == owner, owner == 0}),
                          hashOf({call, local, level}),
                          hashOf({id, load.arguments}),
                          hashOf({id, lastSlots_[0]}),
                          hashOf({id, lastSlots_[1]}),
                          hashOf({id, load.first}),
                          hashOf({id, load.second}),
                          hashOf({id, load.previousOperation}),
                          hashOf({id, load.last}),
                          hashOf({id, load.method}),
                          hashOf({call, local, use.reg == a, count}),
                          hashOf({predicted, age}),
                          hashOf({call, age, load.arguments}),
                          hashOf({id, use.reg}),
                          hashOf({call, near, level}),
                          hashOf({predicted, call, use.reg == a}),
                          hashOf({call, predicted, count}),
                          hashOf({call, count, gap <= load.sinceStart})});
  };
  myTeam().run(candidates_.size() * slotScores_.kTime, [&](std::size_t share, std::size_t shares) {
    const Range some = shareOf(candidates_.size(), share, shares, 4);
    for (std::size_t i = some.begin; i < some.end; ++i) score(static_cast<uint32_t>(i));
    slotScores_.addWeights(some);
  });
  if (!candidates_.empty()) slotChances_ = slotScores_.probabilities(1, candidates_.size());
}

std::span<const float> GlobalSlots::forecast(uint32_t prefix) {
  slotForecast_.fill(0.0f);
  for (std::size_t i = 0; i < candidates_.size(); ++i) {
    const auto id = slots_[candidates_[i]].identity & 0xFFFF;
    if (prefix == kNoPrefix) {
      slotForecast_[id >> 8] += slotChances_[i];
    } else if (id >> 8 == prefix) {
      slotForecast_[id & 0xFF] += slotChances_[i];
    }
  }
  return slotForecast_;
}

std::size_t GlobalSlots::remember(const Load& load, uint32_t id) {
  for (uint32_t i = 0; i < candidates_.size(); ++i) {
    const std::size_t pos = candidates_[i];
    slotUse_[pos].included = false;
    if (slots_[pos].identity == id) slotScores_.learn(i, 0.15f);
  }
  const auto found = slotOf_.find(id);
  const std::size_t slot = found == slotOf_.end() ? 0 : found->second;
  if (found != slotOf_.end()) {
    SlotUse& use = slotUse_[slot];
    use.reg = load.reg;
    ++use.count;
    use.latest = load.index;
    if (use.count > 1) std::erase(recentSlots_, slot);
    recentSlots_.insert(recentSlots_.begin(), slot);
    if (recentSlots_.size() > kCandidates) recentSlots_.pop_back();
  }
  lastSlots_ = {id, lastSlots_[0], lastSlots_[1]};
  for (const uint64_t situation : situations_) {
    auto& known = slotsAfter_[situation];
    const auto old = std::find(known.begin(), known.end() - 1, id);
    std::shift_right(known.begin(), old + 1, 1);
    known[0] = id;
  }
  if (id != kNoSlot && !isUsed_[slot]) rememberFirstUse(slot, id);
  return slot;
}

void GlobalSlots::rememberFirstUse(std::size_t slot, uint32_t id) {
  isUsed_[slot] = 1;
  if (id >= GlobalSlot::kUnnamed) {
    lastLocalSlot_ = slot;
    return;
  }
  firstUses_ = firstUses_ << 2 | (slot == lastFirstUse_ + 1 ? 1 : slot == lastFirstUse_ - 1 ? 2 : 0);
  lastFirstUse_ = slot;
}

uint32_t CodeCoder::codeSlot(uint32_t value, uint32_t a) {
  const auto& slots = section_->slots;
  const uint64_t offset = section_->globalPointer + signExtend(value, 16) - section_->slotsAddress;
  const bool isSlot = offset % 8 == 0 && offset / 8 < slots.size();
  const uint32_t identity = isSlot ? slots[offset / 8].identity : GlobalSlots::kNoSlot;

  const GlobalSlots::Load load{.index = index(),
                               .reg = a,
                               .arguments = arguments_,
                               .first = values_[16],
                               .second = values_[17],
                               .previousOperation = past(1).operation,
                               .last = all_[1],
                               .lastTwo = all_[2],
                               .lastThree = all_[3],
                               .method = method_,
                               .previousOwner = slots_.lastOwner(),
                               .sinceStart = sinceStart_};
  const auto guesses = slots_.predict(load);
  const auto& recent = slots_.recent();
  const uint64_t owner = load.previousOwner;
  const auto codeByte = [&](Unit unit, uint32_t byte, uint64_t part) {
    const Past& p1 = past(1);
    contexts_.start({unit, a == kProcedure, part});
    contexts_.add({0});
    contexts_.add({a});
    contexts_.add({p1.operation});
    contexts_.add({all_[1]});
    contexts_.add({all_[2]});
    contexts_.add({all_[3]});
    contexts_.add({recent[0]});
    contexts_.add({recent[0], recent[1]});
    contexts_.add({recent[1]});
    contexts_.add({values_[16]});
    contexts_.add({values_[17]});
    contexts_.add({recent[0], recent[1], recent[2]});
    contexts_.add({arguments_, values_[16], a});
    contexts_.add({arguments_, recent[0]});
    contexts_.add({values_[17], arguments_, values_[16]});
    contexts_.add({values_[18], arguments_});
    contexts_.add({method_, recent[0]});
    contexts_.add({owner, arguments_});
    contexts_.add({sinceStart_ < 30 ? sinceStart_ : 30, frameSize_});
    contexts_.add({owner, recent[0], arguments_});
    std::array<Hint, kMatches + GlobalSlots::kGuesses> hints;
    std::ranges::copy(matchHints(unit), hints.begin());
    for (std::size_t i = 0; i < GlobalSlots::kGuesses; ++i) {
      if (!guesses[i].value) continue;
      const bool isHigh = unit == kSlotHigh;
      if (isHigh || *guesses[i].value >> 8 == part)
        hints[kMatches + i] = {isHigh ? *guesses[i].value >> 8 : *guesses[i].value & 0xFF, guesses[i].group};
    }
    return codeUnit(unit, byte, hints);
  };
  const uint32_t high = codeByte(kSlotHigh, identity >> 8, GlobalSlots::kNoPrefix);
  const uint32_t coded = high << 8 | codeByte(kSlotLow, identity & 0xFF, high);
  const std::size_t slot = slots_.remember(load, coded);
  if (coded == GlobalSlots::kNoSlot) return coder_.codeEvenly(value, 16);
  const uint64_t place = section_->slotsAddress + 8 * uint64_t{slot};
  return static_cast<uint32_t>(place - section_->globalPointer) & 0xFFFF;
}

}  // namespace silpack::mozilla
