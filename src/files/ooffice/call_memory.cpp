#include "files/ooffice/call_memory.h"

#include <algorithm>
#include <cstdlib>

#include "core/hash.h"

namespace silpack::ooffice {
namespace {

using namespace x86;
using std::uint64_t;

constexpr std::size_t kMostRecent = 64;
constexpr std::size_t kNotRecent = 99;

/// A number on a scale that gets coarser for large ones.
uint64_t coarse(std::size_t number) {
  uint64_t level = 0;
  for (; number > 1; number >>= 1) ++level;
  return level * 2 + number;
}

}  // namespace

CallMemory::Usage& CallMemory::usage(Id id) {
  if (id >= usages_.size()) usages_.resize(id + 1);
  return usages_[id];
}

void CallMemory::findCandidates(uint64_t manner) {
  candidates_.clear();
  features_.clear();
  ++round_;
  const auto successors = successors_.find(state_.lastCalls[0]);
  next_.fill(X86InstructionState::kNoFunction);
  if (successors != successors_.end()) next_ = successors->second;

  const std::size_t count = std::min(recent_.size(), kMostRecent);
  for (std::size_t rank = 0; rank < count; ++rank) describe(recent_[recent_.size() - 1 - rank], manner, rank);
  for (const Id id : next_) describe(id, manner, kNotRecent);
  describe(state_.lastMethod(state_.machine.identity(kEcx)), manner, kNotRecent);
}

void CallMemory::describe(Id id, uint64_t manner, std::size_t rank) {
  if (id >= state_.functions.size()) return;
  Usage& use = usage(id);
  if (use.listed == round_) return;
  use.listed = round_;

  const Machine& m = state_.machine;
  const CodeInstruction &a = state_.last(1), &b = state_.last(2);
  const FunctionTable::Function& function = state_.functions[id];
  const int excess =
      function.popped == FunctionTable::kUnknown ? 9 : std::clamp(m.pushes() - function.popped / 4, -3, 4);
  const uint64_t fit = static_cast<uint64_t>(excess), object = m.identity(kEcx), argument = m.argument(0);
  const uint64_t hasObject = m.hasUnreadWrite(kEcx) * 2u + use.hadObject, recency = coarse(rank);
  const uint64_t isImport = function.use == FunctionTable::Use::kImport;
  const uint64_t order = static_cast<uint64_t>(std::find(next_.begin(), next_.end(), id) - next_.begin());
  const uint64_t isSameForm = use.formBefore == a.form, isSameInstruction = use.instructionBefore == a.full;
  const uint64_t isSameArgument = use.argument == argument, isSameObject = use.object == object;
  const uint64_t isSameCaller = use.lastCaller == state_.functionStart;
  const uint64_t isLastMethod = state_.lastMethod(object) == id;
  const auto difference = static_cast<std::int64_t>(id) - static_cast<std::int64_t>(state_.lastCalls[0]);
  const uint64_t distance = coarse(static_cast<std::size_t>(std::abs(difference))), calls = coarse(use.calls);
  const uint64_t s = hashOf({manner, state_.current.opcode}), t = hashOf({s, id});

  candidates_.push_back(id);
  features_.insert(features_.end(), {
                                        hashOf({s, fit, hasObject, recency}),
                                        hashOf({s, order, fit, hasObject}),
                                        hashOf({s, isSameForm, isSameInstruction, fit, hasObject}),
                                        hashOf({s, isSameArgument, isSameObject, fit, hasObject}),
                                        hashOf({s, isSameCaller, recency, isImport}),
                                        hashOf({s, calls, isImport, fit, hasObject}),
                                        hashOf({t, fit, hasObject}),
                                        hashOf({t, a.form}),
                                        hashOf({t, state_.lastCalls[0]}),
                                        hashOf({t, object, hasObject}),
                                        hashOf({s, distance, isImport, fit}),
                                        hashOf({s, order, isSameForm, isSameInstruction, isSameCaller}),
                                        hashOf({t, state_.functionStart}),
                                        hashOf({s, isLastMethod, isSameObject, isSameForm, fit, hasObject}),
                                        hashOf({t, argument, fit}),
                                        hashOf({s, isSameCaller, order, isSameArgument, recency, fit == 0}),
                                        hashOf({t, a.full, b.form}),
                                        hashOf({s, a.canonical, fit, hasObject, isImport, recency / 4}),
                                    });
}

void CallMemory::note(Id id) {
  if (id == X86InstructionState::kNoFunction) return;
  Usage& use = usage(id);
  const Machine& m = state_.machine;
  ++use.calls;
  use.lastCaller = state_.functionStart;
  use.formBefore = state_.last(1).form;
  use.instructionBefore = state_.last(1).full;
  use.argument = m.argument(0);
  use.object = m.identity(kEcx);
  use.hadObject = m.hasUnreadWrite(kEcx);

  const auto found = std::find(recent_.rbegin(), recent_.rend(), id);
  if (found != recent_.rend()) recent_.erase(std::next(found).base());
  recent_.push_back(id);

  const auto [successors, isNew] = successors_.try_emplace(state_.lastCalls[0]);
  Successors& next = successors->second;
  if (isNew) next.fill(X86InstructionState::kNoFunction);
  const auto old = std::find(next.begin(), next.end() - 1, id);
  std::move_backward(next.begin(), old, old + 1);
  next[0] = id;
}

}  // namespace silpack::ooffice
