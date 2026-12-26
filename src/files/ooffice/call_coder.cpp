#include "files/ooffice/call_coder.h"

#include <algorithm>
#include <iterator>

#include "core/hash.h"

namespace silpack::ooffice {
namespace {

using namespace x86;
using std::uint64_t;

constexpr std::uint32_t kPoppedUnknown = 63;
constexpr std::uint32_t kPoppedAllocates = 62;

/// Where an element is, counted from the end.
std::uint32_t rankFromEnd(const std::vector<FunctionTable::Id>& ids, FunctionTable::Id id) {
  return static_cast<std::uint32_t>(std::distance(ids.rbegin(), std::find(ids.rbegin(), ids.rend(), id)));
}

}  // namespace

CallCoder::CallCoder(FieldCoder& coder, CodeState& state)
    : coder_(coder),
      state_(state),
      memory_(state),
      candidates_(
          {.features = CallMemory::kFeatures, .situations = 64, .firstChance = 1.0f / 64, .tableBits = 20}),
      reference_({.name = "function",
                  .sets = {6, 256, CodeHistory::kLengthLevels},
                  .tableBits = 19,
                  .scorer = &candidates_}),
      unreferenced_({.name = "unreferenced function", .sets = {2}, .tableBits = 14}),
      address_({.name = "function address", .sets = {4}, .tableBits = 14}),
      start_({.name = "function start", .bits = 2, .sets = {64}, .tableBits = 16}),
      startRank_({.name = "function start rank", .sets = {4}, .tableBits = 14}),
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
  if (coder_.isDryRun()) return CodeState::kNoFunction;
  const Id id = findFunction(target, manner);
  memory_.note(id);
  return id;
}

CallCoder::Id CallCoder::findFunction(const Target& target, Manner manner) {
  FunctionTable& functions = state_.functions;
  const std::uint32_t reference = codeReference(chooseReference(target), manner);
  if (reference >= FunctionTable::kFirstNumber)
    return functions.named(reference).value_or(CodeState::kNoFunction);
  if (reference < kUnreferenced)
    return functions.addAhead(target.address, static_cast<FunctionTable::Use>(reference));
  if (reference == kUnreferenced) {
    const auto& candidates = functions.unreferenced();
    const std::uint32_t old = rankFromEnd(candidates, functions.find(target.address).value_or(0));
    const std::uint32_t rank = codeRank(unreferenced_, old, lastUnreferenced_, static_cast<uint64_t>(manner));
    lastUnreferenced_ = rank;
    const Id id = candidates[candidates.size() - 1 - std::min<std::size_t>(rank, candidates.size() - 1)];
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
  if (functions.isFull()) return CodeState::kNoFunction;
  const Id id = functions.add(address);
  functions.reference(id);
  return id;
}

std::uint32_t CallCoder::codeReference(std::uint32_t reference, Manner manner) {
  const Machine& m = state_.machine;
  const CodeInstruction &x = state_.current, &a = state_.last(1), &b = state_.last(2), &c = state_.last(3),
                        &d = state_.last(4);
  const auto& calls = state_.lastCalls;
  const uint64_t object = m.identity(kEcx), hasObject = m.isLive(kEcx), method = state_.lastMethod(object);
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
      if (!e || e->opcode != x.opcode || !e->refersToFunction() || e->destination == CodeState::kNoFunction)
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

std::uint32_t CallCoder::codeRank(FieldModel& model, std::uint32_t rank, std::uint32_t last, uint64_t kind) {
  std::uint32_t result = 0;
  for (int i = 1; i >= 0; --i) {
    const uint64_t s = hashOf({result, static_cast<uint64_t>(i), kind});
    const auto guess = [&](std::uint32_t value) -> Guess {
      if (i == 0 && value >> 8 != result) return {};
      return {static_cast<int>(value >> (8 * i) & 0xFF), static_cast<std::uint32_t>(kind)};
    };
    result =
        result << 8 | coder_.code(model, rank >> (8 * i) & 0xFF,
                                  {.contexts = {s, hashOf({s, last}), hashOf({s, last / 4})},
                                   .guesses = {guess(last), guess(last + 1), guess(last > 0 ? last - 1 : 0)},
                                   .sets = {static_cast<std::size_t>(i)}});
  }
  return result;
}

CallCoder::Id CallCoder::codeStart(std::uint32_t position) {
  if (coder_.isDryRun()) return CodeState::kNoFunction;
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
               ? CodeState::kNoFunction
               : functions.add(position, position % 16 == 0 || state_.last(1).isIndirectJump());

  const auto& candidates = functions.ahead(static_cast<FunctionTable::Use>(kind - 1));
  std::uint32_t& last = lastStarts_[kind - 1];
  const std::uint32_t rank = codeRank(startRank_, rankFromEnd(candidates, known.value_or(0)), last, kind);
  last = rank;
  const Id id = candidates[candidates.size() - 1 - std::min<std::size_t>(rank, candidates.size() - 1)];
  functions.place(id, position);
  return id;
}

int CallCoder::codePopped(int popped, uint64_t what) {
  const Machine& m = state_.machine;
  const CodeInstruction &a = state_.last(1), &b = state_.last(2);
  const uint64_t hasObject = m.isLive(kEcx), pushes = static_cast<uint64_t>(m.pushes());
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
