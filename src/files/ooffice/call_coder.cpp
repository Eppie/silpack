#include "files/ooffice/call_coder.h"

#include <algorithm>
#include <stdexcept>

#include "core/hash.h"

namespace silpack::ooffice {
namespace {

using namespace x86;
using std::uint64_t;

constexpr std::uint32_t kPoppedUnknown = 63;
constexpr std::uint32_t kPoppedAllocates = 62;

constexpr std::size_t kStartFeatures = 11;
constexpr std::size_t kUnreferencedFeatures = 12;

/// A number on a scale that gets coarser for large ones.
uint64_t coarse(std::size_t number) {
  uint64_t level = 0;
  for (; number > 1; number >>= 1) ++level;
  return level * 2 + number;
}
uint64_t limited(std::int64_t number, std::int64_t limit) {
  return static_cast<uint64_t>(std::clamp(number, -limit, limit));
}
std::int64_t difference(std::uint32_t a, std::uint32_t b) {
  return static_cast<std::int64_t>(a) - static_cast<std::int64_t>(b);
}

}  // namespace

CallCoder::CallCoder(FieldCoder& coder, X86InstructionState& state)
    : coder_(coder),
      state_(state),
      memory_(state),
      candidates_({.features = CallMemory::kFeatures,
                   .situations = 64,
                   .initialProbability = 1.0f / 64,
                   .tableBits = 20}),
      unreferencedCandidates_({.features = kUnreferencedFeatures,
                               .situations = 4,
                               .initialProbability = 1.0f / 64,
                               .tableBits = 16}),
      startCandidates_(
          {.features = kStartFeatures, .situations = 4, .initialProbability = 1.0f / 64, .tableBits = 16}),
      reference_({.name = "function",
                  .sets = {6, 256, CodeHistory::kLengthLevels},
                  .tableBits = 19,
                  .scorer = &candidates_}),
      unreferenced_({.name = "unreferenced function",
                     .sets = {2},
                     .tableBits = 14,
                     .scorer = &unreferencedCandidates_}),
      address_({.name = "function address", .sets = {4}, .tableBits = 14}),
      start_({.name = "function start", .bits = 2, .sets = {64}, .tableBits = 16}),
      startRank_({.name = "function start rank", .sets = {2}, .tableBits = 14, .scorer = &startCandidates_}),
      popped_({.name = "popped", .sets = {64, 32}, .tableBits = 16}) {}

std::uint32_t CallCoder::chooseReference(const Target& target) const {
  const FunctionTable& functions = state_.functions;
  if (const auto id = functions.find(target.address)) {
    return functions[*id].isReferenced ? functions[*id].number : kUnreferenced;
  }
  if (!target.startsLater || functions.isFull()) return kAddress;
  return kAhead + static_cast<std::uint32_t>(target.use);
}

CallCoder::Id CallCoder::codeFunction(const Target& target, Manner manner) {
  if (coder_.isDryRun()) return X86InstructionState::kNoFunction;
  const Id id = findFunction(target, manner);
  memory_.note(id);
  if (id != X86InstructionState::kNoFunction) {
    FunctionTable::Function& function = state_.functions[id];
    if (function.references++ == 0) {
      function.firstCaller = state_.functionStart;
      function.isGivenObject = state_.machine.hasUnreadWrite(kEcx);
    }
  }
  return id;
}

CallCoder::Id CallCoder::findFunction(const Target& target, Manner manner) {
  FunctionTable& functions = state_.functions;
  const std::uint32_t reference = codeReference(chooseReference(target), manner);
  if (reference >= FunctionTable::kFirstNumber)
    return functions.named(reference).value_or(X86InstructionState::kNoFunction);
  if (reference < kUnreferenced)
    return functions.addAhead(target.address, static_cast<FunctionTable::Use>(reference));
  if (reference == kUnreferenced) {
    const auto& candidates = functions.unreferenced();
    describeUnreferenced(candidates, manner);
    const Id id = codeChoice(unreferenced_, unreferencedCandidates_, candidates,
                             functions.find(target.address).value_or(0), static_cast<uint64_t>(manner),
                             lastUnreferenced_);
    functions.reference(id);
    return id;
  }

  std::uint32_t address = 0;
  for (int i = 3; i >= 0; --i) {
    const uint64_t p = hashOf({address, static_cast<uint64_t>(i)});
    address = address << 8 | coder_.code(address_, target.address >> (8 * i) & 0xFF,
                                         {.contexts = {p, hashOf({p, state_.functionStart})},
                                          .guesses = {},
                                          .sets = {static_cast<std::size_t>(i)}});
  }
  if (const auto id = functions.find(address)) return *id;
  if (functions.isFull()) return X86InstructionState::kNoFunction;
  const Id id = functions.add(address);
  functions.reference(id);
  return id;
}

std::uint32_t CallCoder::codeReference(std::uint32_t reference, Manner manner) {
  const Machine& m = state_.machine;
  const CodeInstruction &x = state_.current, &a = state_.last(1), &b = state_.last(2), &c = state_.last(3),
                        &d = state_.last(4);
  const auto& calls = state_.lastCalls;
  const uint64_t object = m.identity(kEcx), hasObject = m.hasUnreadWrite(kEcx),
                 method = state_.lastMethod(object);
  const uint64_t pushes = static_cast<uint64_t>(m.pushes()), function = state_.functionStart;
  const auto kind = static_cast<std::size_t>(manner);
  memory_.findCandidates(kind);
  numbers_.clear();
  for (const Id id : memory_.candidates()) numbers_.push_back(state_.functions[id].number);
  candidates_.describe(numbers_, memory_.features(), 16, kind * 16 + atMost(pushes, 7) * 2 + hasObject);
  candidates_.begin();

  std::uint32_t result = 0;
  for (int i = 1; i >= 0; --i) {
    const uint64_t s = hashOf({result, static_cast<uint64_t>(i), kind});
    const auto expected = [&](std::size_t match) -> Guess {
      const CodeInstruction* const e = state_.history.expected(match);
      if (!e || e->opcode != x.opcode || !e->refersToFunction() ||
          e->destination == X86InstructionState::kNoFunction)
        return {};
      const std::uint32_t value = state_.functions[e->destination].number;
      if (i == 0 && value >> 8 != result) return {};
      return {static_cast<int>(value >> (8 * i) & 0xFF), state_.history.situation(match)};
    };
    const std::uint32_t byte = coder_.code(
        reference_, reference >> (8 * i) & 0xFF,
        {.contexts = {hashOf({s, calls[0]}),
                      hashOf({s, calls[0], calls[1]}),
                      hashOf({s, calls[0], calls[1], calls[2]}),
                      hashOf({s, a.form}),
                      hashOf({s, a.form, b.form}),
                      hashOf({s, a.form, b.form, c.form}),
                      hashOf({s, a.full}),
                      hashOf({s, a.full, b.full}),
                      hashOf({s, a.full, b.full, c.full}),
                      hashOf({s, a.full, b.full, c.full, d.full}),
                      hashOf({s, method, hasObject}),
                      hashOf({s, method, a.form, calls[0]}),
                      hashOf({s, object, hasObject}),
                      hashOf({s, object, pushes, hasObject}),
                      hashOf({s, pushes, hasObject}),
                      hashOf({s, m.argument(0)}),
                      hashOf({s, m.argument(0), m.argument(1)}),
                      hashOf({s, function}),
                      s,
                      hashOf({s, calls[0], pushes, hasObject}),
                      hashOf({s, calls[0], a.full}),
                      hashOf({s, pushes, a.opcode, b.opcode, c.opcode}),
                      hashOf({s, method, object}),
                      hashOf({s, object, function}),
                      hashOf({s, calls[1]}),
                      hashOf({s, calls[0], a.form, b.form})},
         .guesses = {expected(0), expected(1), expected(2)},
         .sets = {static_cast<std::size_t>(i) * 3 + kind, a.opcode & 0xFFu, state_.history.lengthLevel()}});
    result = result << 8 | byte;
  }
  return result;
}

CallCoder::Id CallCoder::codeChoice(FieldModel& model, CandidateScorer& scorer, const std::vector<Id>& ids,
                                    Id id, uint64_t kind, std::uint32_t& last) {
  // Count from the end, where most are.
  if (ids.empty()) throw std::runtime_error("missing PE function candidates");
  const auto size = static_cast<std::uint32_t>(ids.size());
  const auto place = static_cast<std::uint32_t>(std::find(ids.begin(), ids.end(), id) - ids.begin());
  const std::uint32_t rank = size - 1 - std::min(place, size - 1), lastRank = size - std::min(last, size);
  scorer.begin();
  std::uint32_t result = 0;
  for (int i = 1; i >= 0; --i) {
    const uint64_t s = hashOf({result, static_cast<uint64_t>(i), kind});
    result = result << 8 | coder_.code(model, rank >> (8 * i) & 0xFF,
                                       {.contexts = {s, hashOf({s, lastRank}), hashOf({s, lastRank / 4})},
                                        .guesses = {},
                                        .sets = {static_cast<std::size_t>(i)}});
  }
  if (result >= size) throw std::runtime_error("invalid PE function rank");
  last = size - 1 - result;
  return ids[last];
}

template <typename Describe>
void CallCoder::forLikelyPlaces(std::size_t size, std::uint32_t last, Describe describe) const {
  constexpr std::int64_t kLatest = 48, kNear = 12;
  const auto count = static_cast<std::int64_t>(size), center = std::int64_t{last};
  const std::int64_t latest = std::max<std::int64_t>(count - kLatest, 0);
  for (std::int64_t i = std::max<std::int64_t>(center - kNear, 0); i < std::min(center + kNear, latest);
       ++i) {
    describe(static_cast<std::size_t>(i), i - center);
  }
  for (std::int64_t i = latest; i < count; ++i) describe(static_cast<std::size_t>(i), i - center);
}

void CallCoder::describeStarts(const std::vector<Id>& ids, FunctionTable::Use use, std::uint32_t position) {
  numbers_.clear();
  features_.clear();
  const auto k = static_cast<std::size_t>(use);
  forLikelyPlaces(ids.size(), lastStarts_[k], [&](std::size_t place, std::int64_t steps) {
    const FunctionTable::Function& function = state_.functions[ids[place]];
    const std::size_t rank = ids.size() - 1 - place;
    const uint64_t step = limited(steps, 6), recency = coarse(rank),
                   references = atMost(function.references, 4);
    const uint64_t isSameCaller = function.firstCaller == lastCallers_[k],
                   isCalledByLast = function.firstCaller == state_.functionStart;
    const uint64_t distance = coarse(position - function.firstCaller),
                   popped = static_cast<uint64_t>(function.popped);
    const uint64_t caller = hashOf({isSameCaller, isCalledByLast});
    const uint64_t isCloser =
        place + 1 < ids.size() && state_.functions[ids[place + 1]].firstCaller == function.firstCaller;
    const uint64_t isFarther =
        place > 0 && state_.functions[ids[place - 1]].firstCaller == function.firstCaller;
    numbers_.push_back(static_cast<std::uint32_t>(rank));
    features_.insert(features_.end(), {
                                          hashOf({k, step}),
                                          hashOf({k, recency, caller}),
                                          hashOf({k, step, recency}),
                                          hashOf({k, step, caller}),
                                          hashOf({k, distance, caller}),
                                          hashOf({k, references, step, caller}),
                                          hashOf({k, popped, recency}),
                                          hashOf({k, atMost(rank, 60)}),
                                          hashOf({k, step, caller, isCloser, isFarther}),
                                          hashOf({k, atMost(rank, 3), distance, references}),
                                          hashOf({k, distance, step, isCloser}),
                                      });
  });
  startCandidates_.describe(numbers_, features_, 16, k);
}

void CallCoder::describeUnreferenced(const std::vector<Id>& ids, Manner manner) {
  numbers_.clear();
  features_.clear();
  const Machine& m = state_.machine;
  const auto k = static_cast<uint64_t>(manner);
  const uint64_t hasObject = m.hasUnreadWrite(kEcx);
  const std::uint32_t method = state_.lastMethod(m.identity(kEcx)), lastCall = state_.lastCalls[0];
  forLikelyPlaces(ids.size(), lastUnreferenced_, [&](std::size_t place, std::int64_t steps) {
    const Id id = ids[place];
    const FunctionTable::Function& function = state_.functions[id];
    const std::size_t rank = ids.size() - 1 - place;
    const uint64_t step = limited(steps, 6), recency = coarse(rank);
    const uint64_t popped =
        function.popped == FunctionTable::kUnknown ? 9 : limited(m.pushes() - function.popped / 4, 3);
    const uint64_t fit = hashOf({popped, hasObject, function.usesObject});
    const uint64_t toMethod =
        method == X86InstructionState::kNoFunction ? 99 : limited(difference(id, method), 12);
    const uint64_t toCall = limited(difference(id, lastCall), 12),
                   distance = coarse(state_.current.position - function.address);
    numbers_.push_back(static_cast<std::uint32_t>(rank));
    features_.insert(features_.end(),
                     {
                         hashOf({k, step, fit}),
                         hashOf({k, recency, fit}),
                         hashOf({k, step, recency}),
                         hashOf({k, fit, distance}),
                         hashOf({k, fit, toMethod}),
                         hashOf({k, fit, toCall}),
                         hashOf({k, atMost(rank, 60)}),
                         hashOf({k, fit, state_.last(1).form}),
                         hashOf({k, atMost(rank, 5), fit, step}),
                         hashOf({k, toMethod, toCall, fit}),
                         hashOf({k, fit, function.address % 16 == 0, distance / 4}),
                         hashOf({k, static_cast<uint64_t>(function.popped), static_cast<uint64_t>(m.pushes()),
                                 hasObject, function.usesObject}),
                     });
  });
  unreferencedCandidates_.describe(numbers_, features_, 16, k);
}

CallCoder::Id CallCoder::codeStart(std::uint32_t position) {
  if (coder_.isDryRun()) return X86InstructionState::kNoFunction;
  FunctionTable& functions = state_.functions;
  const auto known = functions.find(position);
  if (known && functions[*known].isPlaced) return *known;

  // Whether it was waited for, and if so, for what use.
  const std::uint32_t kind =
      coder_.code(start_, known ? 1 + static_cast<std::uint32_t>(functions[*known].use) : 0,
                  {.contexts = {lastKinds_ & 0xFF, lastKinds_ & 0xFFFF,
                                hashOf({state_.last(1).form, state_.last(2).form}),
                                hashOf({position % 16, lastKinds_ & 0xF})},
                   .guesses = {},
                   .sets = {lastKinds_ & 0x3F}});
  lastKinds_ = lastKinds_ << 2 | kind;
  if (kind == 0)
    return functions.isFull()
               ? X86InstructionState::kNoFunction
               : functions.add(position, position % 16 == 0 || state_.last(1).isIndirectJump());

  const auto& candidates = functions.ahead(static_cast<FunctionTable::Use>(kind - 1));
  describeStarts(candidates, static_cast<FunctionTable::Use>(kind - 1), position);
  const Id id =
      codeChoice(startRank_, startCandidates_, candidates, known.value_or(0), kind, lastStarts_[kind - 1]);
  lastCallers_[kind - 1] = functions[id].firstCaller;
  functions.place(id, position);
  return id;
}

int CallCoder::codePopped(int popped, uint64_t what) {
  const Machine& m = state_.machine;
  const CodeInstruction &a = state_.last(1), &b = state_.last(2);
  const uint64_t hasObject = m.hasUnreadWrite(kEcx), pushes = static_cast<uint64_t>(m.pushes());
  const uint64_t arguments = static_cast<uint64_t>(m.depth()) - static_cast<uint64_t>(m.frameDepth());
  const bool isIndirect = what > 1;
  std::uint32_t symbol = popped < 0 || popped / 4 >= static_cast<int>(kPoppedAllocates)
                             ? kPoppedUnknown
                             : static_cast<std::uint32_t>(popped) / 4;
  if (popped == Machine::kAllocates) symbol = kPoppedAllocates;
  symbol = coder_.code(
      popped_, symbol,
      {.contexts = {hashOf({pushes, hasObject, isIndirect}), hashOf({what, pushes}), hashOf({pushes, a.form}),
                    hashOf({pushes, hasObject, a.opcode, b.opcode}), hashOf({isIndirect, a.full}),
                    hashOf({pushes, what, hasObject, arguments}), hashOf({arguments, hasObject}),
                    hashOf({m.identity(kEcx), what, pushes})},
       .guesses = {},
       .sets = {atMost(pushes, 15) * 4 + hasObject * 2 + isIndirect, atMost(state_.sinceCall, 31)}});
  if (symbol == kPoppedAllocates) return Machine::kAllocates;
  // Assume that the arguments are what was pushed since the last call.
  return symbol >= kPoppedUnknown ? 4 * m.pushes() : static_cast<int>(symbol) * 4;
}

}  // namespace silpack::ooffice
