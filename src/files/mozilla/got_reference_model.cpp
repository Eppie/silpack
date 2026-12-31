#include "files/mozilla/got_reference_model.h"

#include <algorithm>
#include <bit>

#include "core/hash.h"
#include "files/mozilla/alpha.h"
#include "files/mozilla/alpha_instruction_coder.h"

namespace silpack::mozilla {

using std::uint32_t;
using std::uint64_t;

// Only the mapping from identity to position and the usage of individual
// positions reset here. Learned scores and symbol sequences span libraries.
void GotReferenceModel::beginLibrary(std::span<const GotEntry> gotEntries) {
  gotEntries_ = gotEntries;
  slotOf_.clear();
  slotUse_.assign(gotEntries.size(), {});
  recentSlots_.clear();
  possible_.assign(kNoPrefix + 1, {});
  const auto allow = [&](uint32_t id) {
    for (uint32_t high = (id >> 8) + 256; high; high >>= 1) possible_[kNoPrefix][high] = true;
    for (uint32_t low = (id & 255) + 256; low; low >>= 1) possible_[id >> 8][low] = true;
  };
  allow(kNoSlot);
  for (const auto& slot : gotEntries) allow(slot.identity & 0xFFFF);
  for (std::size_t i = 0; i < gotEntries.size(); ++i)
    slotOf_.emplace(gotEntries[i].identity, static_cast<uint32_t>(i));
  isUsed_.assign(std::max<std::size_t>(gotEntries.size(), 1), 0);
  lastFirstUse_ = 0;
  lastLocalSlot_ = 0;
}

uint64_t GotReferenceModel::lastOwner() const {
  const auto last = slotOf_.find(lastSlots_[0]);
  return last == slotOf_.end() ? 0 : gotEntries_[last->second].classNameHash;
}

std::array<Hint, GotReferenceModel::kGuesses> GotReferenceModel::predict(const Load& load) {
  const uint32_t a = load.reg;
  // The slots are roughly in the order in which the linker came across them, or the other way
  // round. So where the code uses one for the first time, it is often next to the previous such one.
  std::array<Hint, kGuesses> guesses;
  const bool isCall = a == kProcedureValue;
  const auto isUnused = [&](std::size_t slot) { return slot < gotEntries_.size() && !isUsed_[slot]; };
  const std::size_t recent = (firstUses_ & 63) + 64 * isCall;
  if (isUnused(lastFirstUse_ + 1)) guesses[0] = {gotEntries_[lastFirstUse_ + 1].identity, recent};
  if (isUnused(lastFirstUse_ - 1)) guesses[1] = {gotEntries_[lastFirstUse_ - 1].identity, recent};
  if (isUnused(lastLocalSlot_ + 1)) guesses[2] = {gotEntries_[lastLocalSlot_ + 1].identity, recent};
  // Otherwise, the same names follow each other in many libraries, but not every library has them.
  situations_ = {hashOf({load.lastThree, a}), hashOf({load.lastTwo, a, 2}),
                 hashOf({lastSlots_[0], lastSlots_[1], isCall, 3}), hashOf({load.last, a, 4})};
  guesses[3] = followingSymbol();
  chooseCandidates(guesses);
  score(load, guesses);
  return guesses;
}

Hint GotReferenceModel::followingSymbol() const {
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

void GotReferenceModel::chooseCandidates(std::span<const Hint> guesses) {
  candidates_.clear();
  const auto add = [&](std::size_t i) {
    if (i < gotEntries_.size() && candidates_.size() < kCandidates && !slotUse_[i].included) {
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
void GotReferenceModel::score(const Load& load, std::span<const Hint> guesses) {
  const uint32_t a = load.reg;
  const uint64_t classNameHash = load.previousOwner;
  const bool call = a == kProcedureValue;
  const auto score = [&](uint32_t i) {
    const std::size_t pos = candidates_[i];
    const auto& slot = gotEntries_[pos];
    const auto& use = slotUse_[pos];
    const bool local = slot.identity >= GotEntry::kUnnamed;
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
                          hashOf({call, slot.classNameHash == classNameHash, classNameHash == 0}),
                          hashOf({call, local, level}),
                          hashOf({id, load.arguments}),
                          hashOf({id, lastSlots_[0]}),
                          hashOf({id, lastSlots_[1]}),
                          hashOf({id, load.first}),
                          hashOf({id, load.second}),
                          hashOf({id, load.previousOperation}),
                          hashOf({id, load.last}),
                          hashOf({id, load.methodNameHash}),
                          hashOf({call, local, use.reg == a, count}),
                          hashOf({predicted, age}),
                          hashOf({call, age, load.arguments}),
                          hashOf({id, use.reg}),
                          hashOf({call, near, level}),
                          hashOf({predicted, call, use.reg == a}),
                          hashOf({call, predicted, count}),
                          hashOf({call, count, gap <= load.sinceStart})});
  };
  if (candidates_.empty()) return;
  slotScores_.scoreAll(candidates_.size(), 0, score);
  slotProbabilities_ = slotScores_.probabilities(1);
}

std::span<const float> GotReferenceModel::forecast(uint32_t prefix) {
  slotForecast_.fill(0.0f);
  for (std::size_t i = 0; i < candidates_.size(); ++i) {
    const auto id = gotEntries_[candidates_[i]].identity & 0xFFFF;
    if (prefix == kNoPrefix) {
      slotForecast_[id >> 8] += slotProbabilities_[i];
    } else if (id >> 8 == prefix) {
      slotForecast_[id & 0xFF] += slotProbabilities_[i];
    }
  }
  return slotForecast_;
}

std::size_t GotReferenceModel::remember(const Load& load, uint32_t id) {
  for (uint32_t i = 0; i < candidates_.size(); ++i) {
    const std::size_t pos = candidates_[i];
    slotUse_[pos].included = false;
    if (gotEntries_[pos].identity == id) slotScores_.learn(i, 0.15f);
  }
  const auto found = slotOf_.find(id);
  const std::size_t slot = found == slotOf_.end() ? 0 : found->second;
  if (found != slotOf_.end()) {
    SlotUse& use = slotUse_[slot];
    use.reg = load.reg;
    ++use.count;
    use.latest = load.index;
    if (use.count > 1) eraseIf(recentSlots_, [slot](auto item) { return item == slot; });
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

void GotReferenceModel::rememberFirstUse(std::size_t slot, uint32_t id) {
  isUsed_[slot] = 1;
  if (id >= GotEntry::kUnnamed) {
    lastLocalSlot_ = slot;
    return;
  }
  firstUses_ = firstUses_ << 2 | (slot == lastFirstUse_ + 1 ? 1 : slot == lastFirstUse_ - 1 ? 2 : 0);
  lastFirstUse_ = slot;
}

uint32_t AlphaInstructionCoder::codeGotReference(uint32_t value, uint32_t a) {
  const auto& gotEntries = section_->gotEntries;
  const uint64_t offset = section_->globalPointer + signExtend(value, 16) - section_->gotAddress;
  const bool isSlot = offset % 8 == 0 && offset / 8 < gotEntries.size();
  const uint32_t identity = isSlot ? gotEntries[offset / 8].identity : GotReferenceModel::kNoSlot;

  const GotReferenceModel::Load load{.index = index(),
                                     .reg = a,
                                     .arguments = arguments_,
                                     .first = values_[16],
                                     .second = values_[17],
                                     .previousOperation = past(1).operationHash,
                                     .last = all_[1],
                                     .lastTwo = all_[2],
                                     .lastThree = all_[3],
                                     .methodNameHash = procedure_.methodNameHash,
                                     .previousOwner = gotReferences_.lastOwner(),
                                     .sinceStart = sinceStart_};
  const auto guesses = gotReferences_.predict(load);
  const auto& recent = gotReferences_.recent();
  const uint64_t classNameHash = load.previousOwner;
  const auto codeByte = [&](Unit unit, uint32_t byte, uint64_t part) {
    const Past& p1 = past(1);
    contexts_.start({unit, a == kProcedureValue, part});
    contexts_.add({0});
    contexts_.add({a});
    contexts_.add({p1.operationHash});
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
    contexts_.add({procedure_.methodNameHash, recent[0]});
    contexts_.add({classNameHash, arguments_});
    contexts_.add({sinceStart_ < 30 ? sinceStart_ : 30, frameSize_});
    contexts_.add({classNameHash, recent[0], arguments_});
    std::array<Hint, kMatches + GotReferenceModel::kGuesses> hints;
    std::ranges::copy(matchHints(unit), hints.begin());
    for (std::size_t i = 0; i < GotReferenceModel::kGuesses; ++i) {
      if (!guesses[i].value) continue;
      const bool isHigh = unit == kGotEntryHigh;
      if (isHigh || *guesses[i].value >> 8 == part)
        hints[kMatches + i] = {isHigh ? *guesses[i].value >> 8 : *guesses[i].value & 0xFF, guesses[i].group};
    }
    return codeUnit(unit, byte, hints);
  };
  const uint32_t high = codeByte(kGotEntryHigh, identity >> 8, GotReferenceModel::kNoPrefix);
  const uint32_t coded = high << 8 | codeByte(kGotEntryLow, identity & 0xFF, high);
  const std::size_t slot = gotReferences_.remember(load, coded);
  if (coded == GotReferenceModel::kNoSlot) return coder_.codeEvenly(value, 16);
  const uint64_t place = section_->gotAddress + 8 * uint64_t{slot};
  return static_cast<uint32_t>(place - section_->globalPointer) & 0xFFFF;
}

}  // namespace silpack::mozilla
