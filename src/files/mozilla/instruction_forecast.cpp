#include "files/mozilla/alpha_instruction_coder.h"

#include <algorithm>
#include <bit>

#include "core/hash.h"
#include "files/mozilla/alpha.h"

namespace silpack::mozilla {

using std::uint32_t;
using std::uint64_t;

// The role of the previous operation, live temporaries and incoming arguments
// distinguish otherwise similar sequences of register numbers.
void AlphaInstructionCoder::addRoleContexts() {
  const auto& r = registers_.roles();
  const uint64_t a = current_.units[1], b = current_.units[2];
  const uint64_t label = current_.isLabel + current_.resolved * 2u, place = address_ / 4 % 4;
  const uint32_t x = unread_[0], y = unread_[1];
  const uint64_t role = r.recent(1), pair = r.recent(2), age = r.branchAge;
  // A memory instruction has its base and data register here. For an
  // arithmetic instruction the same fields may include a function code.
  const uint64_t one = r.origins[x], two = r.origins[y], base = r.origins[a & 31], data = r.origins[b & 31];

  contexts_.add({r.unrestored(), r.inputs, a});
  contexts_.add({r.pending, r.lastRead, a});
  contexts_.add({pair, r.operand, a});
  contexts_.add({r.recent(3), arguments_});
  contexts_.add({one, two, arguments_, age, base, data});
  contexts_.add({role, label, age, place, r.bank});
  contexts_.add({hashOf({current_.units[0], a, b}), r.pending, arguments_, r.inputs});
  contexts_.add({role, r.saved, frameSize_, arguments_});
  contexts_.add({role, r.bank, r.operand});
  contexts_.add({role, age, r.pending, r.lastRead});
  contexts_.add({role, r.pending, place, arguments_, a, b});
  contexts_.add({role, place, base, data, arguments_});
  contexts_.add({r.inputs, r.pending, r.bank, a});
  contexts_.add({r.unrestored(), r.lastRead, age, a, b});
  contexts_.add({a, b, role, r.lastRead, arguments_});
  contexts_.add({r.recent(4), a, b});
}

std::array<std::size_t, 5> AlphaInstructionCoder::unitMixerContextIds(std::span<const Hint> hints) const {
  std::size_t matched = 0;  // the length of the longest match that has a guess
  for (std::size_t i = 0; i < kMatches; ++i) {
    if (hints[i].value) matched = i * 32 + std::min<std::size_t>(matches_[i].length, 31);
  }
  return {current_.count == 0 ? past(1).units[0] : std::size_t{current_.units[0]}, matched,
          current_.count < 2 ? address_ / 4 % 4 + (std::min<std::size_t>(sinceCall_, 7)) * 4
                             : std::size_t{current_.units[1] & 31u},
          hashOf({past(1).operationHash, current_.count}) >> 56,
          hashOf({past(1).units[0], past(2).units[0], current_.count}) >> 56};
}

// Unlike the full context models, the correction needs only two floats
// per slot. Include individual register and instruction clues here.
std::array<uint64_t, 34> AlphaInstructionCoder::fieldClues() const {
  const auto& p1 = past(1);
  const auto& p2 = past(2);
  const auto& p3 = past(3);
  const uint64_t label = current_.isLabel + current_.resolved * 2u;
  const uint64_t start = std::min<std::size_t>(sinceStart_, 40), call = std::min<std::size_t>(sinceCall_, 16);
  const uint64_t op = current_.units[0], a = current_.units[1], b = current_.units[2];
  const uint64_t last = p1.units[0], place = address_ / 4 % 4;
  const uint64_t px = hashOf({op, a, b});
  const auto x = unread_[0], y = unread_[1];
  return {op,
          hashOf({op, a}),
          hashOf({op, b}),
          hashOf({op, x}),
          hashOf({op, y}),
          hashOf({op, arguments_}),
          hashOf({op, last}),
          hashOf({op, p2.units[0]}),
          hashOf({op, p3.units[0]}),
          hashOf({px, last}),
          hashOf({op, p1.units[1]}),
          hashOf({op, p1.units[2]}),
          hashOf({op, call}),
          hashOf({op, start}),
          hashOf({op, place}),
          hashOf({op, label}),
          hashOf({op, lastWritten_}),
          hashOf({op, writtenBefore_}),
          hashOf({op, p1.registers}),
          hashOf({op, frameSize_}),
          hashOf({op, last, x}),
          hashOf({px, x}),
          hashOf({px, place}),
          hashOf({label, start}),
          hashOf({label, call}),
          hashOf({place, arguments_}),
          hashOf({x, y}),
          hashOf({x, last}),
          hashOf({y, last}),
          hashOf({p1.units[1], last}),
          hashOf({p1.units[2], last}),
          hashOf({p1.units[3], last}),
          hashOf({place, p2.units[0], last}),
          hashOf({last, p2.units[0], p3.units[0]})};
}

std::span<const float> AlphaInstructionCoder::forecastRegister(Unit unit) {
  const uint32_t op = current_.units[0];
  const bool hasFunction = isInteger(op) || isFloat(op) || op == kJump;
  const uint32_t function = hasFunction ? current_.units[1] : 0;
  const uint32_t a = current_.units[hasFunction ? 2 : 1];
  const uint32_t second = current_.units[hasFunction ? 3 : 2];
  const bool load = (op >= kLoadAddress && op <= 0x0C) || (op >= 0x28 && op < 0x2C);
  const bool first = unit == (baseFirst(op) ? kSecondRegister : kFirstRegister);
  const RegisterForecast::Field field = {op,
                                         function,
                                         first ? 32 : a,
                                         unit == kResult ? second / 8 : 32,
                                         static_cast<uint32_t>(unit),
                                         unit == kResult || (unit == kFirstRegister && load),
                                         unit == kOperand};
  return registers_.forecast(field);
}

// For loads, stores and address arithmetic, aligned displacements are much more
// common. Judge the 64 multiples of four, and let the other models fill in the rest.
std::span<const float> AlphaInstructionCoder::forecastOffset() {
  const uint32_t op = current_.units[0];
  const uint32_t a = current_.units[2], b = current_.units[1];
  const uint32_t high = uint32_t{current_.units[3]} << 8;
  const bool stack = b == kStackPointer;
  const bool memory = op >= kLoadLong;
  const bool store = op >= kStoreLong;
  const uint64_t family = hashOf({op, stack, a == kProcedureValue});
  const uint32_t previous = lastConstant_[b];
  const uint32_t interval = std::min(static_cast<uint32_t>(sinceCall_), 12u);
  const uint32_t start = std::min(static_cast<uint32_t>(sinceStart_), 20u);
  const uint64_t base = values_[b];
  const uint64_t kind = hashOf({op, a, b});
  // Two addresses using the same data register are often close. If
  // the base was itself loaded, its displacement can predict this one.
  const auto& reg = recentOffsets_[a];
  const auto& parent = recentOffsets_[b];
  const auto lastOp = past(1).units[0], secondOp = past(2).units[0];
  const auto parentAge = std::min<uint64_t>(32, sinceStart_ + 1 - parent.clock);
  const auto opGroup = hashOf({stack, memory, store});
  const auto& roles = registers_.roles();
  const auto phase = hashOf({roles.called, roles.restored > 0, roles.branchAge});
  const auto slotAt = [&](uint32_t displacement) -> const Slot& {
    static const Slot none;
    const auto& slot = stackSlots_[(displacement / 4) & 255];
    return slot.access.offset == displacement ? slot : none;
  };
  offsetMatch_.ask({op,
                    a,
                    b,
                    family,
                    stack,
                    frameSize_,
                    high,
                    interval,
                    previous,
                    start,
                    arguments_,
                    kind,
                    past(1).operationHash,
                    past(1).registers,
                    base,
                    gotReferences_.recent()[0],
                    lastOp,
                    secondOp,
                    parent.op,
                    parent.offset,
                    reg.op,
                    reg.offset,
                    roles.recent(1),
                    roles.recent(2),
                    roles.unrestored(),
                    roles.inputs,
                    roles.pending,
                    roles.branchAge,
                    roles.origins[a],
                    roles.origins[b],
                    procedure_.arity,
                    phase});
  const auto score = [&](uint32_t i) {
    const uint32_t offset = high | i * 4;
    const uint32_t delta = (offset - previous) & 0xFFFF;
    const uint32_t fromEnd = (frameSize_ - offset) & 0xFFFF;
    const uint32_t near = delta <= 64 || delta >= 0x10000 - 64 ? delta : 65;
    const uint32_t relative = stack && fromEnd <= 128 ? fromEnd : 129;
    const uint32_t frame = (offset < frameSize_) + 2u * (offset == frameSize_);
    const uint32_t align = offset & 15;
    const auto& slot = slotAt(offset);
    const Offset& place = stack ? slot.access : offsets_[(offset / 4) & 1023];
    const bool seen = place.base == base && place.offset == offset && place.clock != 0;
    const uint32_t age = seen ? std::min(static_cast<uint32_t>(sinceStart_) + 1 - place.clock, 32u) : 33;
    const uint32_t writer = seen ? place.op : 0;
    const auto byReg = (offset - reg.offset) & 0xFFFF;
    const auto regNear = byReg <= 64 || byReg >= 0x10000 - 64 ? byReg : 65;
    const auto& below = slotAt(offset - 8);
    const auto& above = slotAt(offset + 8);
    const uint32_t adjacent = (below.count > 0) + 2u * (above.count > 0);
    const auto ageOf = [&](uint32_t stamp) {
      return stamp == 0
                 ? 0u
                 : static_cast<uint32_t>(std::bit_width(static_cast<uint32_t>(sinceStart_) + 1 - stamp));
    };
    const uint32_t count = static_cast<uint32_t>(std::bit_width(slot.count));
    const auto stored = ageOf(slot.store), loaded = ageOf(slot.load), addressed = ageOf(slot.address);
    const auto neighbors = hashOf({adjacent, below.access.op, above.access.op});
    const auto gap = offset - nextSlot_;
    const auto next = gap + 16 <= 32 ? gap : 17;
    const bool same = place.reg == a;
    const auto used = hashOf({stored > 0, loaded > 0, addressed > 0});
    const float interaction = offsetMatch_.offer(i, {i,
                                                     near,
                                                     relative,
                                                     align,
                                                     frame,
                                                     age,
                                                     writer,
                                                     seen,
                                                     seen ? place.reg : 32,
                                                     offset == savedAt_[a],
                                                     hashOf({near, seen}),
                                                     hashOf({relative, seen}),
                                                     hashOf({near, age}),
                                                     seen && place.reg == a,
                                                     offset == 0,
                                                     static_cast<uint32_t>(std::bit_width(offset)),
                                                     near,
                                                     regNear,
                                                     align,
                                                     next,
                                                     count,
                                                     adjacent,
                                                     neighbors,
                                                     stored,
                                                     loaded,
                                                     addressed,
                                                     used,
                                                     ageOf(below.access.clock),
                                                     ageOf(above.access.clock),
                                                     hashOf({writer, age}),
                                                     hashOf({adjacent, seen, frame}),
                                                     hashOf({relative, adjacent})});
    offsetScores_.score(i,
                        {hashOf({op, offset}),
                         hashOf({kind, offset}),
                         hashOf({family, offset}),
                         hashOf({family, align}),
                         hashOf({family, near}),
                         hashOf({kind, near}),
                         hashOf({family, a, offset}),
                         hashOf({family, relative}),
                         hashOf({family, frame, align}),
                         hashOf({family, a, relative}),
                         hashOf({family, writer, age}),
                         hashOf({family, writer, seen && place.reg == a}),
                         hashOf({family, seen, frame}),
                         hashOf({family, a, offset == savedAt_[a]}),
                         hashOf({stack, store, seen, align}),
                         hashOf({family, interval, near}),
                         hashOf({family, interval, relative}),
                         hashOf({family, start, offset}),
                         hashOf({family, a, frameSize_, offset}),
                         hashOf({family, previous, offset}),
                         hashOf({family, base, offset}),
                         hashOf({family, base, near}),
                         hashOf({memory, near, align}),
                         hashOf({family, a, near, seen}),
                         hashOf({family, near, frame}),
                         hashOf({family, writer, near}),
                         hashOf({family, offset, seen}),
                         hashOf({family, a, seen}),
                         hashOf({opGroup, a, b, offset, lastOp}),
                         hashOf({family, a, b, lastOp, near}),
                         hashOf({family, a, interval, relative}),
                         hashOf({family, a, start, relative}),
                         hashOf({opGroup, regNear, reg.op}),
                         hashOf({family, regNear, reg.base == base}),
                         hashOf({family, offset, parent.offset}),
                         hashOf({family, offset, parent.op, parentAge}),
                         hashOf({family, offset, parent.op, parent.offset}),
                         hashOf({family, offset == lastOffsetForRegister_[b], seen}),
                         hashOf({family, offset, lastOp, secondOp}),
                         hashOf({family, offset, lastOp, b}),
                         hashOf({family, offset, arguments_}),
                         hashOf({family, offset, base, a}),
                         hashOf({family, offset, procedure_.methodNameHash}),
                         hashOf({family, offset, previousDelta_[b]}),
                         hashOf({family, adjacent, count, align}),
                         hashOf({family, neighbors, align}),
                         hashOf({family, adjacent, frame, near}),
                         hashOf({family, next, frame, align}),
                         hashOf({family, next, a}),
                         hashOf({family, count, relative}),
                         hashOf({family, used, near}),
                         hashOf({family, used, a}),
                         hashOf({family, stored, loaded, addressed}),
                         hashOf({family, count, writer, same}),
                         hashOf({family, ageOf(below.access.clock), age}),
                         hashOf({family, ageOf(above.access.clock), age}),
                         hashOf({family, addressed, age, same}),
                         hashOf({family, slot.access.reg, a, writer}),
                         hashOf({family, adjacent, a, seen}),
                         hashOf({family, writer, near, align}),
                         hashOf({family, phase, near}),
                         hashOf({family, relative, near}),
                         hashOf({family, relative, lastOp}),
                         hashOf({family, regNear, a}),
                         hashOf({family, offset, roles.origins[b]}),
                         hashOf({family, offset, procedure_.classNameHash}),
                         hashOf({family, offset, procedure_.methodPrefixHash, a}),
                         hashOf({family, offset, base, procedure_.classNameHash})},
                        interaction);
  };
  offsetScores_.scoreAll(64, offsetMatch_.kTime, score);
  return offsetScores_.probabilities(4);
}

void AlphaInstructionCoder::learnOffset(uint32_t value) {
  offsetMatch_.learnWith(offsetScores_, value, 0.15f);
  const uint32_t offset = (uint32_t{current_.units[3]} << 8) | value;
  // A memory instruction now names the base first. Remember the stride
  // on that base and the field accessed with the data register.
  const uint32_t base = current_.units[1], data = current_.units[2];
  Offset& record = offsets_[(offset / 4) & 1023];
  record = {values_[base], offset, static_cast<uint32_t>(sinceStart_ + 1), current_.units[0], data};
  if (base == kStackPointer) {
    Slot& slot = stackSlots_[(offset / 4) & 255];
    if (slot.access.offset != offset) slot = {};
    ++slot.count;
    slot.access = record;
    if (record.op == kLoadAddress)
      slot.address = record.clock;
    else if (record.op >= kStoreLong)
      slot.store = record.clock;
    else
      slot.load = record.clock;
    if (offset < frameSize_) nextSlot_ = std::max(nextSlot_, offset + 8);
  }
  previousDelta_[base] = (offset - lastConstant_[base]) & 0xFFFF;
  recentOffsets_[data] = record;
  lastOffsetForRegister_[base] = offset;
}

// At the start of an instruction none of its operand fields have arrived yet.
// Use the roles and register dependencies of previous instructions instead.
std::array<uint64_t, 56> AlphaInstructionCoder::operationClues() const {
  const auto &p1 = past(1), &p2 = past(2), &p3 = past(3);
  const uint64_t label = current_.isLabel + current_.resolved * 2u;
  const uint64_t start = std::min<std::size_t>(sinceStart_, 40), call = std::min<std::size_t>(sinceCall_, 16);
  const uint64_t last = p1.units[0], place = address_ / 4 % 4;
  const auto x = unread_[0], y = unread_[1];
  const auto& r = registers_.roles();
  const uint64_t role = r.recent(1), pair = r.recent(2), age = r.branchAge;
  const auto phase = hashOf({r.unrestored(), r.called, r.restored > 0});
  const uint64_t newest = r.origins[x], older = r.origins[y], read = r.origins[r.lastRead];
  const uint64_t recent = std::min<std::size_t>(pending_.size(), 8);
  return {last,
          p2.units[0],
          p3.units[0],
          p1.units[1],
          p1.units[2],
          p1.units[3],
          p1.units[4],
          x,
          y,
          arguments_,
          lastWritten_,
          writtenBefore_,
          call,
          start,
          place,
          label,
          frameSize_,
          recent,
          role,
          pair,
          r.operand,
          r.pending,
          r.lastRead,
          newest,
          older,
          age,
          r.inputs,
          phase,
          r.saved,
          hashOf({role, r.bank}),
          hashOf({role, arguments_}),
          hashOf({role, age}),
          hashOf({role, r.pending}),
          hashOf({last, x}),
          hashOf({last, y}),
          hashOf({last, p1.units[1]}),
          hashOf({last, p1.units[2]}),
          hashOf({last, p1.units[3]}),
          hashOf({last, call}),
          hashOf({last, start}),
          hashOf({last, label}),
          hashOf({role, place}),
          hashOf({place, arguments_}),
          hashOf({place, r.pending}),
          hashOf({pair, place}),
          hashOf({label, recent}),
          hashOf({label, arguments_}),
          hashOf({label, place}),
          hashOf({label, age}),
          hashOf({newest, older}),
          hashOf({read, role}),
          hashOf({x, y}),
          hashOf({r.pending, arguments_}),
          hashOf({arguments_, call}),
          hashOf({phase, arguments_}),
          hashOf({place, age})};
}

// Estimate the chance of each complete value before predicting its bits.
// The method name and parameter types can identify a similar implementation
// in a different class, even before there is much matching code.
std::span<const float> AlphaInstructionCoder::forecastFromHistory(Unit unit, std::span<const float> base) {
  const auto contexts = contexts_.values();
  std::array<uint64_t, 48 + 20> clues;
  for (std::size_t i = 0; i < contexts.size(); ++i) clues[i] = hashOf({i, contexts[i].value_or(0)});
  std::size_t count = contexts.size();
  const uint64_t prefix =
      hashOf({current_.units[0], current_.units[1], current_.units[2], current_.units[3]});
  const auto add = [&](std::initializer_list<uint64_t> data) {
    clues[count] = hashOf({count, hashOf(data), prefix});
    ++count;
  };
  const auto& r = registers_.roles();
  const auto order = r.recent(3);
  const auto slot = gotReferences_.recent()[0];
  const auto at = std::min<std::size_t>(sinceStart_, 100);
  add({procedure_.parameterTypesHash, procedure_.methodPrefixHash, at});
  add({procedure_.parameterTypesHash, procedure_.classNameHash, at});
  add({procedure_.parameterTypesHash, order, at});
  add({procedure_.methodNameHash, at});
  add({procedure_.methodNameHash, order});
  add({procedure_.classNameHash, order});
  add({procedure_.classNameHash, values_[current_.units[1] & 31]});
  add({procedure_.methodPrefixHash, at, order});
  add({procedure_.methodPrefixHash, order});
  add({procedure_.arity, order, r.inputs});
  add({procedure_.arity, r.inputs, at, r.recent(1)});
  add({slot, order});
  add({slot, arguments_, r.recent(1)});
  add({slot, sinceCall_});
  add({slot, at});
  add({order, frameSize_, at});
  add({order, r.pending, arguments_});
  add({order, r.unrestored(), at});
  add({at, arguments_, r.inputs, frameSize_});
  add({at, frameSize_, lastWritten_});
  valueMemory_[unit].begin(std::span(clues).first(count), base);
  return valueMemory_[unit].probabilities();
}

std::span<const float> AlphaInstructionCoder::forecastOpcodeToken() {
  const Past& p = past(1);
  const auto& r = registers_.roles();
  std::array<uint32_t, 24> tokens{};
  std::size_t i = 0;
  for (const uint64_t fact : std::array<uint64_t, 24>{p.units[0],
                                                      p.units[1],
                                                      p.units[2],
                                                      p.units[3],
                                                      p.units[4],
                                                      p.operationHash,
                                                      p.registers,
                                                      unread_[0],
                                                      unread_[1],
                                                      arguments_,
                                                      std::min<std::size_t>(sinceStart_, 32),
                                                      std::min<std::size_t>(sinceCall_, 16),
                                                      std::min<std::size_t>(pending_.size(), 8),
                                                      address_ / 4 % 4,
                                                      current_.isLabel,
                                                      index() > 0 ? section_->words[index() - 1] >> 21 : 0,
                                                      r.recent(1),
                                                      r.operand,
                                                      r.inputs,
                                                      r.pending,
                                                      r.origins[unread_[0]],
                                                      r.origins[unread_[1]],
                                                      r.unrestored(),
                                                      r.branchAge}) {
    tokens[i] = static_cast<uint32_t>(2048 * i + (hashOf({fact, i}) >> 53));
    ++i;
  }
  operationNetwork_.advance(tokens);
  return operationNetwork_.forecast(operationOutput_);
}

std::span<const float> AlphaInstructionCoder::forecast(Unit unit) {
  tokens_.push_back(kUnits * kValues + static_cast<uint32_t>(unit));
  const auto opcode = current_.units[0];
  const auto& role = registers_.roles();
  const std::initializer_list<uint64_t> facts = {opcode,
                                                 current_.units[1],
                                                 current_.units[2],
                                                 past(1).units[0],
                                                 past(1).units[1],
                                                 past(1).units[2],
                                                 lastWritten_,
                                                 writtenBefore_,
                                                 unread_[0],
                                                 unread_[1],
                                                 arguments_,
                                                 frameSize_,
                                                 std::min<std::size_t>(sinceStart_, 40),
                                                 std::min<std::size_t>(sinceCall_, 16),
                                                 std::min<std::size_t>(pending_.size(), 8),
                                                 address_ / 4 % 4,
                                                 role.recent(1),
                                                 role.operand,
                                                 role.pending,
                                                 role.inputs,
                                                 role.unrestored(),
                                                 role.lastRead,
                                                 role.branchAge,
                                                 current_.isLabel};
  uint32_t start = kUnits * (kValues + 1);
  for (const uint64_t fact : facts) {
    tokens_.push_back(start + static_cast<uint32_t>(hashOf({fact, start}) % kFactValues));
    start += kFactValues;
  }
  network_.advance(tokens_);
  tokens_.clear();
  return network_.forecast(outputs_[unit]);
}

}  // namespace silpack::mozilla
