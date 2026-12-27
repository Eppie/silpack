#include "files/ooffice/operand_coder.h"

#include <algorithm>

#include "core/hash.h"

namespace silpack::ooffice {
namespace {

using namespace x86;
using std::uint64_t;

constexpr std::uint8_t kAddEsp = 0xC4;  // the ModRM byte

/// The bytes above byte number `byte`.
std::uint32_t above(std::uint32_t number, int byte) { return byte == 3 ? 0 : number >> (8 * byte + 8); }
std::uint32_t byteOf(std::uint32_t number, int byte) { return number >> (8 * byte) & 0xFF; }

}  // namespace

OperandCoder::OperandCoder(FieldCoder& coder, const CodeState& state, const PeImage& layout, ByteView outline)
    : coder_(coder),
      state_(state),
      addressBook_(layout, outline),
      variables_({.features = kVariableFeatures, .situations = 1024}),
      addresses_({.features = kNumberFeatures, .situations = 1024}),
      fields_({.features = kNumberFeatures, .situations = 1024}),
      frameOffset_({.name = "frame offset", .sets = {256, 64, 64}, .scorer = &variables_}),
      smallDisplacement_({.name = "small displacement",
                          .sets = {256, 8},
                          .scorer = &fields_,
                          .usesForecast = true,
                          .correctForecast = true}),
      smallImmediate_(
          {.name = "small immediate", .sets = {512, 64}, .usesForecast = true, .correctForecast = true}),
      word_({.name = "word", .sets = {4}, .tableBits = 16}),
      displacement_({.name = "displacement",
                     .sets = {1024, 8},
                     .scorer = &addresses_,
                     .usesForecast = true,
                     .correctForecast = true}),
      immediate_({.name = "immediate",
                  .sets = {1024, 8},
                  .scorer = &addresses_,
                  .usesForecast = true,
                  .correctForecast = true}) {}

template <typename Value>
FieldModel::Guess OperandCoder::guess(std::size_t match, Value value) const {
  const CodeInstruction* const expected = state_.history.expected(match);
  if (!expected || expected->opcode != state_.current.opcode || expected->modRm != state_.current.modRm)
    return {};
  return {value(*expected) & 0xFF, state_.history.situation(match)};
}

/// One byte of the expected number, if the bytes above it are as expected.
template <typename Value>
FieldModel::Guess OperandCoder::guessByte(std::size_t match, std::uint32_t soFar, int byte,
                                          Value value) const {
  const CodeInstruction* const expected = state_.history.expected(match);
  if (!expected || expected->opcode != state_.current.opcode || expected->modRm != state_.current.modRm)
    return {};
  const auto number = static_cast<std::uint32_t>(value(*expected));
  if (above(number, byte) != soFar) return {};
  return {static_cast<int>(byteOf(number, byte)), state_.history.situation(match)};
}

void OperandCoder::describeVariable(std::int32_t offset, const AccessedPlaces::Place* variable,
                                    uint64_t origin, std::uint32_t rank) {
  const Machine& m = state_.machine;
  const CodeInstruction &x = state_.current, &a = state_.last(1);
  const uint64_t s =
      hashOf({x.opcode, extendsOpcode(x.opcode) ? static_cast<uint64_t>(x.reg()) : 0, x.has16BitOperands});
  const std::int32_t last = state_.variables.last(1);

  const uint64_t place = static_cast<uint64_t>(offset);
  const uint64_t content = m.content(offset);
  const uint64_t method = state_.lastMethod(Machine::addressInFrame(offset, m.function()));
  const uint64_t distance = static_cast<uint64_t>(std::clamp(offset - last, -40, 40));
  const uint64_t access = variable ? variable->lastAccess : origin;
  const uint64_t accesses = variable ? atMost(variable->accesses, 4) : 0;
  const uint64_t age = variable ? atMost(state_.history.size() - variable->accessedAt, 12) : 99;
  const uint64_t before = variable ? variable->accessBefore : 1;
  const uint64_t followsLast = variable ? (variable->cameAfter == last) + 1u : 0;
  const uint64_t fromBottom = static_cast<uint64_t>(offset + m.frameDepth());
  candidates_.push_back(static_cast<std::uint32_t>(offset));
  features_.insert(features_.end(), {
                                        hashOf({s, content}),
                                        hashOf({s, access, rank}),
                                        hashOf({s, rank}),
                                        hashOf({s, access, content}),
                                        hashOf({s, distance, a.opcode}),
                                        hashOf({s, place, rank}),
                                        hashOf({s, accesses, rank, access}),
                                        hashOf({x.opcode, a.form, access}),
                                        hashOf({s, fromBottom, accesses}),
                                        hashOf({s, accesses, access, age, a.opcode}),
                                        hashOf({s, method, method == CodeState::kNoFunction ? access : 0}),
                                        hashOf({s, method, rank, access}),
                                        hashOf({s, access, before, rank}),
                                        hashOf({s, followsLast, rank, a.opcode}),
                                        hashOf({s, a.canonical, content}),
                                        hashOf({s, a.canonical, access, rank}),
                                    });
}

void OperandCoder::describeVariables(int size) {
  if (coder_.isDryRun()) return;
  candidates_.clear();
  features_.clear();
  const AccessedPlaces& variables = state_.variables;
  const auto& all = variables.all();
  for (std::size_t age = 1; age <= all.size(); ++age) {
    const AccessedPlaces::Place& variable = all[all.size() - age];
    describeVariable(variable.offset, &variable, 0, static_cast<std::uint32_t>(atMost(age - 1, 12)));
  }

  // Those that the function has not used yet: arguments, neighbors of the last one, and the
  // bottom of the frame.
  constexpr std::uint32_t kNoRank = 20;
  enum Origin : uint64_t { kArgument = 1, kNeighbor = 2, kBottom = 3 };
  constexpr std::int32_t kLastArgument = 20;
  for (std::int32_t offset = 4; offset <= kLastArgument; offset += 4) {
    if (!variables.contains(offset)) describeVariable(offset, nullptr, kArgument, kNoRank);
  }
  const std::int32_t last = all.empty() ? 0 : variables.last(1);
  const std::int32_t bottom = -state_.machine.frameDepth();
  bool isBottomListed = variables.contains(bottom) || bottom >= 0;
  for (const std::int32_t step : {4, -4, 8, -8, 1, 2}) {
    const std::int32_t offset = last + step;
    if (variables.contains(offset) || (offset >= 0 && offset <= kLastArgument)) continue;
    describeVariable(offset, nullptr, kNeighbor, kNoRank);
    isBottomListed |= offset == bottom;
  }
  if (!isBottomListed) describeVariable(bottom, nullptr, kBottom, kNoRank);

  if (size == 1) {
    for (std::uint32_t& candidate : candidates_) candidate &= 0xFF;
  }
  const std::size_t situation = atMost(all.size(), 15) * 64 +
                                atMost(std::max(state_.machine.frameDepth(), 0) / 8, 31) * 2 +
                                (state_.current.opcode == 0x8B);
  variables_.describe(candidates_, features_, 8 * size, situation);
  variables_.begin();
}

std::int32_t OperandCoder::codeFrameOffset(std::int32_t offset, int size) {
  const Machine& m = state_.machine;
  const CodeInstruction &x = state_.current, &a = state_.last(1), &b = state_.last(2), &c = state_.last(3);
  const auto last = [&](std::size_t age) { return static_cast<uint64_t>(state_.variables.last(age)); };
  const auto depth = static_cast<uint64_t>(m.depth()), frame = static_cast<uint64_t>(m.frameDepth());
  const uint64_t pushes = static_cast<uint64_t>(m.pushes()), function = state_.functionStart;
  const auto value = [](const CodeInstruction& i) { return i.frameOffset; };
  describeVariables(size);

  const auto number = static_cast<std::uint32_t>(offset);
  std::uint32_t result = 0;
  for (int i = size - 1; i >= 0; --i) {
    const uint64_t p = hashOf({result, static_cast<uint64_t>(i), static_cast<uint64_t>(size)});
    const uint64_t s = hashOf({p, x.opcode, static_cast<uint64_t>(x.reg()) + 1});
    const uint64_t form = hashOf({s, static_cast<uint64_t>(x.modRm), x.has16BitOperands});
    const auto recent = [&](std::size_t age) -> Guess {
      const auto candidate = static_cast<std::uint32_t>(state_.variables.last(age));
      if (candidate == static_cast<std::uint32_t>(AccessedPlaces::kNone)) return {};
      if (size == 4 && above(candidate, i) != result) return {};
      return {static_cast<int>(byteOf(candidate, i)), x.opcode & 0xFFu};
    };
    const auto expected = [&](std::size_t match) {
      return size == 1 ? guess(match, value) : guessByte(match, result, i, value);
    };
    const std::uint32_t byte = coder_.code(
        frameOffset_, byteOf(number, i),
        {.contexts = {hashOf({s, last(1)}),
                      hashOf({s, last(1), last(2)}),
                      hashOf({form, last(1), last(2), last(3)}),
                      hashOf({p, last(1)}),
                      hashOf({p, last(1), last(2)}),
                      hashOf({s, a.full}),
                      hashOf({s, a.full, b.full}),
                      hashOf({s, a.full, b.full, c.full}),
                      hashOf({s, a.form}),
                      hashOf({s, a.form, b.form}),
                      hashOf({s, a.form, b.form, c.form}),
                      hashOf({s, frame}),
                      hashOf({s, frame, last(1)}),
                      hashOf({s, static_cast<uint64_t>(m.instructions()) / 2}),
                      s,
                      hashOf({s, function}),
                      hashOf({p, function, last(1)}),
                      hashOf({s, state_.lastCalls[0], atMost(state_.sinceCall, 10)}),
                      hashOf({s, pushes, frame}),
                      hashOf({p, function}),
                      hashOf({s, function, a.opcode}),
                      hashOf({s, depth})},
         .guesses = {expected(0), expected(1), expected(2), recent(1), recent(2), recent(3)},
         .sets = {x.opcode & 0xFFu, atMost(std::max(m.frameDepth(), 0) / 4, 31) + (size > 1 ? 32 : 0),
                  atMost(m.instructions(), 63)}});
    result = result << 8 | byte;
  }
  return static_cast<std::int32_t>(result);
}

std::int32_t OperandCoder::codeSmallDisplacement(std::int32_t displacement) {
  const CodeInstruction &x = state_.current, &a = state_.last(1), &b = state_.last(2), &c = state_.last(3);
  const uint64_t opcode = x.opcode, function = state_.functionStart, call = state_.lastCalls[0];
  const uint64_t s = hashOf({opcode, static_cast<uint64_t>(x.reg())});
  const uint64_t form = hashOf({opcode, static_cast<uint64_t>(x.modRm), x.has16BitOperands});
  const uint64_t base = state_.base(), last = state_.lastDisplacement(base);
  const uint64_t rm = static_cast<uint64_t>(x.rm());
  const uint64_t displacement1 = static_cast<uint64_t>(a.displacement),
                 displacement2 = static_cast<uint64_t>(b.displacement);
  const auto value = [](const CodeInstruction& i) { return i.displacement; };
  if (!coder_.isDryRun()) {
    describeFields();
    for (std::uint32_t& candidate : candidates_) candidate &= 0xFF;
    fields_.describe(candidates_, features_, 8, (opcode & 511) * 2 + state_.fields(base).all().empty());
    fields_.begin();
  }
  const std::uint32_t byte = coder_.code(smallDisplacement_, static_cast<std::uint32_t>(displacement) & 0xFF,
                                         {.contexts = {hashOf({base, opcode}),
                                                       hashOf({base, s, last}),
                                                       hashOf({base, last, 1}),
                                                       hashOf({base, a.form, opcode}),
                                                       hashOf({form, a.form}),
                                                       hashOf({form, a.form, b.form}),
                                                       hashOf({form, a.full}),
                                                       hashOf({form, a.full, b.full}),
                                                       hashOf({form, a.full, b.full, c.full}),
                                                       form,
                                                       hashOf({form, last}),
                                                       hashOf({opcode, last, rm}),
                                                       hashOf({s, base, a.full}),
                                                       hashOf({rm, function}),
                                                       hashOf({displacement1, a.opcode, opcode}),
                                                       hashOf({displacement1, displacement2, opcode, 1}),
                                                       hashOf({base, function, 2}),
                                                       hashOf({form, call, atMost(state_.sinceCall, 10)}),
                                                       hashOf({base, call, 3}),
                                                       base},
                                          .guesses = {guess(0, value), guess(1, value), guess(2, value)},
                                          .sets = {opcode & 0xFF, rm}});
  return static_cast<std::int8_t>(byte);
}

std::int32_t OperandCoder::codeSmallImmediate(std::int32_t immediate) {
  const Machine& m = state_.machine;
  const CodeInstruction &x = state_.current, &a = state_.last(1), &b = state_.last(2), &c = state_.last(3);
  const uint64_t opcode = x.opcode;
  const uint64_t form = hashOf({opcode, static_cast<uint64_t>(x.modRm), x.has16BitOperands});
  const uint64_t s =
      hashOf({form, static_cast<uint64_t>(x.displacement), static_cast<uint64_t>(x.frameOffset)});
  const bool inMemory = isInMemory(x.modRm);
  const bool isPush = opcode == 0x6A;
  const uint64_t subject = inMemory       ? state_.base()
                           : x.modRm >= 0 ? m.identity(x.rm())
                           : isPush       ? 0
                                          : m.identity(kEax);
  const uint64_t content = x.isInFrame ? m.content(x.frameOffset) : 0;
  const bool freesStack = opcode == 0x83 && x.modRm == kAddEsp;
  const std::int32_t arguments = m.depth() - m.frameDepth();
  const uint64_t toFree = freesStack ? static_cast<uint64_t>(arguments) : 0;
  const auto pushes = static_cast<std::uint32_t>(m.pushes());
  const uint64_t immediate1 = static_cast<uint64_t>(a.immediate),
                 immediate2 = static_cast<uint64_t>(b.immediate);

  Guess first, second, third;
  if (freesStack) {
    first = {arguments & 0xFF, static_cast<std::uint32_t>(atMost(pushes, 15))};
    second = {m.depth() & 0xFF, a.opcode & 0xFFu};
    third = {static_cast<int>(pushes * 4 & 0xFF), static_cast<std::uint32_t>(atMost(state_.sinceCall, 31))};
  } else if (Machine::isConstant(content)) {
    // A variable that already had a constant often counts something, such as what needs to be
    // cleaned up after an exception.
    const int old = static_cast<int>(content & 0xFF);
    const std::uint32_t situation = 16 + (x.opcode & 0xFFu);
    first = {old, situation};
    second = {(old + 1) & 0xFF, situation};
    third = {(old - 1) & 0xFF, situation};
  }
  const auto value = [](const CodeInstruction& i) { return i.immediate; };
  const std::uint32_t byte = coder_.code(
      smallImmediate_, static_cast<std::uint32_t>(immediate) & 0xFF,
      {.contexts = {hashOf({s, a.form}), hashOf({s, a.form, b.form}), hashOf({s, a.full}),
                    hashOf({s, a.full, b.full}), hashOf({s, a.full, b.full, c.full}), s,
                    hashOf({form, subject}), hashOf({form, subject, a.full}), hashOf({s, content, 1}),
                    hashOf({opcode, content}), hashOf({s, immediate1, 2}),
                    hashOf({s, state_.lastCalls[0], atMost(state_.sinceCall, 10)}),
                    hashOf({form, state_.functionStart, 3}),
                    hashOf({form, toFree, static_cast<uint64_t>(m.depth())}),
                    hashOf({form, toFree, a.opcode}), hashOf({opcode, immediate1, immediate2}),
                    hashOf({form, pushes, a.opcode, b.opcode}), hashOf({form, m.flags(), 4})},
       .guesses = {guess(0, value), guess(1, value), guess(2, value), first, second, third},
       .sets = {(opcode & 0xFF) + (inMemory ? 0 : 256),
                static_cast<std::size_t>(std::max(x.modRm, 0)) & 63}});
  return static_cast<std::int8_t>(byte);
}

std::int32_t OperandCoder::codeWord(std::int32_t immediate, int expected) {
  const CodeInstruction &x = state_.current, &a = state_.last(1), &b = state_.last(2);
  const uint64_t s = hashOf({x.opcode, static_cast<uint64_t>(x.modRm), static_cast<uint64_t>(x.displacement),
                             static_cast<uint64_t>(x.frameOffset)});
  const auto value = [](const CodeInstruction& i) { return i.immediate & 0xFFFF; };
  const auto number = static_cast<std::uint32_t>(immediate) & 0xFFFF;
  std::uint32_t result = 0;
  for (int i = 1; i >= 0; --i) {
    const uint64_t p = hashOf({s, result, static_cast<uint64_t>(i)});
    Guess known;
    if (expected >= 0) known = {static_cast<int>(byteOf(static_cast<std::uint32_t>(expected), i)), 0};
    const std::uint32_t byte = coder_.code(
        word_, byteOf(number, i),
        {.contexts = {hashOf({p, static_cast<uint64_t>(expected)}), p, hashOf({p, a.form}),
                      hashOf({p, a.full, b.full}), hashOf({p, state_.functionStart, 1}), hashOf({p, a.full}),
                      hashOf({p, state_.base(), 2}), hashOf({p, static_cast<uint64_t>(a.immediate), 3})},
         .guesses = {guessByte(0, result, i, value), guessByte(1, result, i, value),
                     guessByte(2, result, i, value), known},
         .sets = {static_cast<std::size_t>(i) * 2 + (expected >= 0)}});
    result = result << 8 | byte;
  }
  return static_cast<std::int16_t>(result);
}

void OperandCoder::describeFields() {
  candidates_.clear();
  features_.clear();
  const CodeInstruction &x = state_.current, &a = state_.last(1);
  const uint64_t base = state_.base();
  const AccessedPlaces& fields = state_.fields(base);
  const auto& all = fields.all();
  const std::int32_t last = all.empty() ? 0 : fields.last(1);
  const uint64_t s =
      hashOf({x.opcode, extendsOpcode(x.opcode) ? static_cast<uint64_t>(x.reg()) : 0, x.has16BitOperands});
  const uint64_t value = extendsOpcode(x.opcode) ? 0 : state_.machine.identity(x.reg());

  const auto describe = [&](std::int32_t displacement, const AccessedPlaces::Place* field,
                            std::uint32_t rank) {
    const uint64_t place = static_cast<uint64_t>(displacement), access = field ? field->lastAccess : 0;
    const uint64_t before = field ? field->accessBefore : 0, count = field ? atMost(field->accesses, 5) : 0;
    const uint64_t isHere = field && field->accessedAt >= state_.startedAt;
    const uint64_t age = !field ? 99 : isHere ? atMost(state_.history.size() - field->accessedAt, 12) : 50;
    const uint64_t followsLast = field ? (field->cameAfter == last) + 1u : 0;
    const uint64_t step = static_cast<uint64_t>(std::clamp(displacement - last, -40, 40));
    candidates_.push_back(static_cast<std::uint32_t>(displacement));
    features_.insert(features_.end(), {
                                          hashOf({s, rank, isHere}),
                                          hashOf({s, access, rank}),
                                          hashOf({s, access, before, isHere}),
                                          hashOf({s, step, isHere}),
                                          hashOf({s, count, isHere, rank}),
                                          hashOf({s, followsLast, rank, isHere}),
                                          hashOf({s, place}),
                                          hashOf({s, place, base}),
                                          hashOf({s, a.form, access, isHere}),
                                          hashOf({s, age, access}),
                                          hashOf({s, a.canonical, step, isHere}),
                                          hashOf({s, step, followsLast, a.opcode}),
                                          hashOf({s, base, rank, isHere}),
                                          hashOf({s, value, place}),
                                      });
  };
  for (std::size_t age = 1; age <= all.size(); ++age) {
    const AccessedPlaces::Place& field = all[all.size() - age];
    describe(field.offset, &field, static_cast<std::uint32_t>(atMost(age - 1, 16)));
  }
  constexpr std::uint32_t kNoRank = 20;
  for (const std::int32_t step : {4, -4, 8, -8, 2, 1, 12}) {
    if (!fields.contains(last + step)) describe(last + step, nullptr, kNoRank);
  }
}

void OperandCoder::describeNumbers(Kind kind, uint64_t mentionKind) {
  if (coder_.isDryRun()) return;
  const CodeInstruction &x = state_.current, &a = state_.last(1), &b = state_.last(2);
  addressBook_.findNext(mentionKind);
  if (kind == Kind::kDisplacement && isInMemory(x.modRm)) {
    describeFields();
  } else {
    candidates_.clear();
    features_.clear();
  }
  const uint64_t form = hashOf({x.opcode, static_cast<uint64_t>(x.modRm)}), k = mentionKind;
  for (const AddressBook::Entry& entry : addressBook_.next()) {
    const uint64_t place = hashOf({entry.region, static_cast<uint64_t>(entry.step)});
    const uint64_t content = entry.content, first = content & 0xFF, distance = atMost(entry.distance / 4, 64);
    candidates_.push_back(entry.address);
    features_.insert(features_.end(),
                     {
                         hashOf({k, place}),
                         hashOf({form, place}),
                         hashOf({form, place, a.form}),
                         hashOf({form, place, a.form, b.form}),
                         hashOf({k, place, entry.lastStep}),
                         hashOf({k, entry.region, distance}),
                         hashOf({k, place, first}),
                         hashOf({k, place, content}),
                         hashOf({k, place, a.opcode, b.opcode, distance == 1}),
                         hashOf({form, place, a.full}),
                         hashOf({k, place, state_.lastCalls[0], atMost(state_.sinceCall, 6)}),
                         hashOf({k, distance, a.form}),
                         hashOf({form, place, a.canonical, b.canonical}),
                         hashOf({k, place, state_.functionStart}),
                     });
  }
  addresses_.describe(candidates_, features_, 32, (x.opcode & 511u) * 2 + (kind == Kind::kImmediate));
  addresses_.begin();
}

std::int32_t OperandCoder::codeNumber(std::int32_t immediate, Kind kind) {
  const Machine& m = state_.machine;
  const CodeInstruction &x = state_.current, &a = state_.last(1), &b = state_.last(2);
  const bool isImmediate = kind == Kind::kImmediate;
  const uint64_t opcode = x.opcode, function = state_.functionStart;
  const uint64_t form = hashOf(
      {opcode, static_cast<uint64_t>(x.modRm), x.has16BitOperands, static_cast<uint64_t>(x.displacement)});
  const uint64_t subject =
      isImmediate && x.modRm >= 0 && !isInMemory(x.modRm) ? m.identity(x.rm()) : state_.base();
  const uint64_t last = isImmediate ? 0 : state_.lastDisplacement(subject);
  const auto value = [&](const CodeInstruction& i) { return isImmediate ? i.immediate : i.displacement; };

  const uint64_t mentionKind = hashOf({opcode, isImmediate});
  describeNumbers(kind, mentionKind);

  const auto number = static_cast<std::uint32_t>(immediate);
  std::uint32_t result = 0;
  for (int i = 3; i >= 0; --i) {
    const uint64_t p = hashOf({result, static_cast<uint64_t>(i)});
    const uint64_t s = hashOf({p, form});
    const std::uint32_t byte = coder_.code(
        isImmediate ? immediate_ : displacement_, byteOf(number, i),
        {.contexts = {hashOf({p, opcode, 1}), s, hashOf({s, a.form}), hashOf({s, a.form, b.form}),
                      hashOf({s, a.full}), hashOf({s, a.full, b.full}), hashOf({p, subject, 2}),
                      hashOf({p, subject, opcode}), hashOf({p, subject, last, 3}), hashOf({p, function, 4}),
                      hashOf({p, static_cast<uint64_t>(a.immediate), opcode, 5}),
                      hashOf({p, static_cast<uint64_t>(a.displacement), opcode, 6}),
                      hashOf({s, state_.lastCalls[0], atMost(state_.sinceCall, 10)}),
                      hashOf({p, subject, function, 7}), hashOf({p, subject, a.full}), p},
         .guesses = {guessByte(0, result, i, value), guessByte(1, result, i, value),
                     guessByte(2, result, i, value)},
         .sets = {(opcode & 0xFF) * 4 + static_cast<std::size_t>(i),
                  static_cast<std::size_t>(std::max(x.modRm, 0)) & 7}});
    result = result << 8 | byte;
  }
  addressBook_.mention(result, mentionKind);
  return static_cast<std::int32_t>(result);
}

}  // namespace silpack::ooffice
