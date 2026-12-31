#include "files/mozilla/branches.h"

#include <algorithm>

#include "core/hash.h"
#include "files/mozilla/alpha.h"
#include "files/mozilla/alpha_instruction_coder.h"

namespace silpack::mozilla {
namespace {

using std::uint32_t;
using std::uint64_t;

// Entries that skip the global pointer setup are usually four instructions in.
constexpr uint32_t kEntryUnit = 2;

}  // namespace

void CallTargets::beginLibrary() {
  callees_.assign(1, {});
  called_.clear();
  uncalled_.clear();
  coming_.clear();
  calleeAfter_.clear();
}

// Only the encoder knows the targets of forward calls. The decoder will
// replace choice, age and entry with the coded values.
CallTargets::Call CallTargets::describe(std::span<const uint64_t> procedures, uint64_t address,
                                        uint32_t distance) const {
  constexpr uint32_t kMaxEntry = 3;
  const uint64_t target = address + 4 + 4 * signExtend(distance, 21);
  const auto after = std::ranges::upper_bound(procedures, target);
  const uint64_t start = after == procedures.begin() ? 0 : *(after - 1);
  const uint32_t entry = static_cast<uint32_t>(std::min<uint64_t>((target - start) / 4, 0xFFFF));
  Call call{start, kElsewhere, 0, entry / kEntryUnit};
  if (start == 0 || entry % kEntryUnit != 0 || call.entry > kMaxEntry) return call;

  const auto isTarget = [&](std::size_t number) { return callees_[number].address == start; };
  const auto rank = static_cast<std::size_t>(std::ranges::find_if(called_, isTarget) - called_.begin());
  const auto uncalled = std::ranges::find_if(uncalled_, isTarget);
  if (rank < called_.size()) {
    if (rank < kMaxRank) call.choice = static_cast<uint32_t>(rank) + kFirstRank;
  } else if (uncalled != uncalled_.end()) {
    call.age = static_cast<uint32_t>(uncalled_.end() - uncalled) - 1;
    if (call.age < 0xFFFF) call.choice = kUncalled;
  } else if (start > address && coming_.size() < kElsewhere) {
    call.choice = kNew;
  }
  return call;
}

Hint CallTargets::hint(std::size_t guess, uint64_t situation) const {
  if (guess == 0) {
    const auto found = calleeAfter_.find(situation);
    if (found == calleeAfter_.end()) return {};
    guess = found->second;
  }
  const auto rank = static_cast<std::size_t>(std::ranges::find(called_, guess) - called_.begin());
  if (rank >= kMaxRank) return {};
  return {static_cast<uint32_t>(rank) + kFirstRank, std::min<std::size_t>(rank, 63)};
}

std::size_t CallTargets::select(const Call& call, std::span<const uint64_t> situations) {
  std::size_t number = 0;
  if (call.choice == kNew) {
    number = callees_.size();
    callees_.push_back({.address = call.start, .isComing = true, .calls = {}});
    coming_.push_back(number);
  } else if (call.choice == kUncalled) {
    if (call.age >= uncalled_.size()) return 0;  // only if the input is damaged
    const auto place = uncalled_.end() - 1 - static_cast<std::ptrdiff_t>(call.age);
    number = *place;
    uncalled_.erase(place);
  } else {
    if (call.choice - kFirstRank >= called_.size()) return 0;
    const auto place = called_.begin() + static_cast<std::ptrdiff_t>(call.choice - kFirstRank);
    number = *place;
    called_.erase(place);
  }
  called_.insert(called_.begin(), number);
  for (const uint64_t situation : situations) calleeAfter_[situation] = number;
  return number;
}

uint32_t CallTargets::recordCall(std::size_t number, uint32_t entry, uint64_t address, std::size_t index) {
  Callee& callee = callees_[number];
  callee.entry = entry + 1;
  if (callee.isComing) {
    callee.calls.push_back(index);
    return entry * kEntryUnit;  // the rest is added when the procedure comes up
  }
  return static_cast<uint32_t>((callee.address + 4 * uint64_t{entry} * kEntryUnit - address - 4) / 4) &
         0x1FFFFF;
}

uint32_t CallTargets::choiceAt(uint64_t address) const {
  const auto found =
      std::ranges::find_if(coming_, [&](std::size_t i) { return callees_[i].address == address; });
  return static_cast<uint32_t>(coming_.end() - found);
}

bool CallTargets::beginProcedure(uint32_t choice, uint64_t address, CodeSection& section) {
  if (choice == 0 || choice > coming_.size()) {
    uncalled_.push_back(callees_.size());
    callees_.push_back({.address = address, .calls = {}});
    return false;
  }
  const auto place = coming_.end() - static_cast<std::ptrdiff_t>(choice);
  Callee& callee = callees_[*place];
  coming_.erase(place);
  callee.address = address;
  callee.isComing = false;
  for (const std::size_t call : callee.calls) {
    uint32_t& word = section.words[call];
    const uint64_t from = section.address + 4 * call + 4;
    word =
        (word & ~0x1FFFFFu) | (field(word, 0, 21) + static_cast<uint32_t>((address - from) / 4)) % 0x200000;
  }
  callee.calls.clear();
  return true;
}

// A branch forward does not say where it leads. When the place comes up, it gets a label, and
// then the branches that lead there are picked from those still pending. This is cheaper,
// because labels are where one would expect them, such as behind another jump.
void AlphaInstructionCoder::codeLabels() {
  if (pending_.empty()) return;
  const std::size_t here = index();
  const auto leadsHere = [&](std::size_t branch) {
    return branch + 1 + field(section_->words[branch], 0, 21) == here;
  };
  const Past& last = past(1);
  const uint64_t count = std::min<std::size_t>(pending_.size(), 6);
  const uint64_t age = std::min<std::size_t>(here - pending_.back(), 63);
  const uint32_t branch = section_->words[pending_.back()] >> 21;

  contexts_.start({kLabel});
  contexts_.add({last.operationHash});
  contexts_.add({operations_[2], here % 4});
  contexts_.add({count, age});
  contexts_.add({count, last.operationHash, here % 4});
  for (std::size_t length = 1; length <= 4; ++length) contexts_.add({all_[length]});
  contexts_.add({age, last.operationHash});
  contexts_.add({branch, age});
  contexts_.add({operations_[3], here % 4});
  contexts_.add({arguments_, std::min<std::size_t>(sinceCall_, 12)});
  contexts_.add({branch, age, operations_[2]});
  contexts_.add({last.operationHash, last.registers, branch});
  current_.isLabel = static_cast<std::uint8_t>(codeUnit(kLabel, std::ranges::any_of(pending_, leadsHere)));
  if (!current_.isLabel) return;

  // Goes through the pending branches, latest first, in steps from one that leads here to the
  // next. 0 ends the list.
  constexpr uint32_t kFar = 15;
  uint64_t found = 0;
  for (std::size_t left = pending_.size(); left > 0;) {
    std::size_t next = left;
    while (next > 0 && !leadsHere(pending_[next - 1])) --next;
    const auto step = static_cast<uint32_t>(next == 0 ? 0 : std::min<std::size_t>(left - next + 1, kFar));
    const uint64_t waiting = std::min<std::size_t>(left, 16);
    contexts_.start({kResolved, found});
    contexts_.add({waiting});
    contexts_.add({last.operationHash, waiting});
    contexts_.add({operations_[2]});
    contexts_.add({all_[2]});
    contexts_.add({all_[3]});
    contexts_.add({std::min<std::size_t>(here - pending_[left - 1], 64)});
    contexts_.add({section_->words[pending_[left - 1]] >> 21, waiting});
    contexts_.add({all_[2], waiting});
    const uint32_t coded = codeUnit(kResolved, step);
    if (coded == 0) break;
    if (coded == kFar) {
      left -= std::min<std::size_t>(left, kFar - 1);
      continue;
    }
    left -= std::min<std::size_t>(left, coded);
    if (found++ == 0) current_.resolved = static_cast<std::uint8_t>(coded);
    uint32_t& word = section_->words[pending_[left]];
    word = (word & ~0x1FFFFFu) | static_cast<uint32_t>(here - pending_[left] - 1);
    pending_.erase(pending_.begin() + static_cast<std::ptrdiff_t>(left));
  }
}

uint32_t AlphaInstructionCoder::codeBranch(uint32_t distance, uint32_t operation, uint32_t a) {
  const Past& p1 = past(1);
  const auto addAll = [&](uint64_t part) {
    const uint64_t start = std::min<std::size_t>(sinceStart_, 20);
    contexts_.add({part});
    contexts_.add({part, a});
    contexts_.add({part, p1.operationHash});
    contexts_.add({part, operations_[2]});
    contexts_.add({part, a, all_[1]});
    contexts_.add({part, a, all_[2]});
    contexts_.add({part, a, all_[3]});
    contexts_.add({part, a, all_[4]});
    contexts_.add({part, start});
    contexts_.add({part, values_[a]});
    contexts_.add({part, address_ % 16});
    contexts_.add({part, operations_[3]});
  };
  if (operation == kBranchToSubroutine) {
    if (const auto coded = codeCall(distance)) return *coded;
  } else {
    constexpr uint32_t kFarthest = 0x2000;
    const bool deferred =
        distance > 0 && distance < kFarthest && index() + 1 + distance < section_->words.size();
    contexts_.start({kForward, operation});
    addAll(0);
    if (codeUnit(kForward, deferred)) {
      pending_.push_back(index());
      return distance;
    }
  }
  contexts_.start({kBranchHigh, operation});
  addAll(0);
  uint32_t coded = codeUnit(kBranchHigh, distance >> 16);
  contexts_.start({kBranchMiddle, operation});
  addAll(coded);
  coded = coded << 8 | codeUnit(kBranchMiddle, field(distance, 8, 8));
  contexts_.start({kBranchLow, operation});
  addAll(coded);
  return coded << 8 | codeUnit(kBranchLow, field(distance, 0, 8));
}

// Calls inside a library mostly go to procedures that were called before, and soon again. If a
// procedure is still to come, the call is completed when it does.
std::optional<uint32_t> AlphaInstructionCoder::codeCall(uint32_t distance) {
  auto call = calls_.describe(section_->procedures, address_, distance);
  const Past& last = past(1);
  const std::size_t previous = calls_.previous();
  const std::array<uint64_t, 4> situations = {hashOf({all_[2], libraryStart_}), hashOf({all_[1], previous}),
                                              hashOf({arguments_, last.operationHash}),
                                              hashOf({previous, last.operationHash, arguments_})};
  std::array<Hint, kMatches> hints;
  for (std::size_t i = 0; i < kMatches; ++i) {
    const std::size_t match = matches_[i ^ 1].position;
    hints[i] = calls_.hint(match > libraryStart_ ? history_[match].callee : 0, situations[i]);
  }
  contexts_.start({kCallee});
  contexts_.add({recentRanks_ & 0xFF});
  contexts_.add({last.operationHash, arguments_});
  contexts_.add({recentRanks_ & 0xFFFF});
  contexts_.add({previous});
  contexts_.add({previous, arguments_});
  contexts_.add({arguments_, std::min<std::size_t>(sinceCall_, 12)});
  contexts_.add({all_[2]});
  contexts_.add({calls_.coming(), std::min<std::size_t>(calls_.called(), 20)});
  contexts_.add({procedure_.methodNameHash != 0, recentRanks_ & 0xFF});
  call.choice = codeUnit(kCallee, call.choice, hints);
  recentRanks_ = recentRanks_ << 8 | call.choice;
  if (call.choice == CallTargets::kElsewhere) return std::nullopt;
  if (call.choice == CallTargets::kUncalled) {
    const auto codeAge = [&](uint32_t byte, uint64_t part) {
      contexts_.start({kRare, kCallee, part});
      contexts_.add({0});
      contexts_.add({all_[1]});
      contexts_.add({last.operationHash});
      contexts_.add({calls_.uncalled()});
      return codeUnit(kRare, byte);
    };
    const uint32_t high = codeAge(call.age >> 8, 0x100);
    call.age = high << 8 | codeAge(call.age & 0xFF, high);
  }

  const std::size_t number = calls_.select(call, situations);
  if (number == 0) return 0;  // only if the input is damaged
  current_.callee = number;
  const uint32_t previousEntry = calls_.previousEntry(number);
  const uint32_t kind = std::min(call.choice, CallTargets::kFirstRank);
  contexts_.start({kEntry});
  contexts_.add({previousEntry, kind});
  contexts_.add({number});
  contexts_.add({previousEntry, recentEntries_ & 0xFF, kind});
  const uint32_t entry = codeUnit(kEntry, call.entry);
  recentEntries_ = recentEntries_ << 2 | entry;
  return calls_.recordCall(number, entry, address_, index());
}

// Complete the calls that were waiting for this procedure.
void AlphaInstructionCoder::codeCalledHere() {
  uint32_t choice = 0;
  const std::size_t count = calls_.coming();
  if (count != 0) {
    contexts_.start({kCalledHere});
    contexts_.add({count});
    contexts_.add({functionChoices_ & 15});
    contexts_.add({functionChoices_ & 15, std::min<std::size_t>(count, 4)});
    contexts_.add({calledHere_ & 0xFF, std::min<std::size_t>(count, 4)});
    choice = codeUnit(kCalledHere, calls_.choiceAt(address_));
    calledHere_ = calledHere_ << 2 | std::min(choice, 3u);
  }
  isCalled_ = calls_.beginProcedure(choice, address_, *section_);
}

}  // namespace silpack::mozilla
