#include "files/mozilla/code_coder.h"

#include <algorithm>
#include <bit>

#include "core/hash.h"
#include "files/mozilla/alpha.h"

namespace silpack::mozilla {
namespace {

using std::uint32_t;
using std::uint64_t;

constexpr int kMatchTableBits = 22;

bool baseFirst(uint32_t op) { return op < kFirstBranch && !isInteger(op) && !isFloat(op) && op != kJump; }

}  // namespace

CodeCoder::CodeCoder(SymbolCoder& coder) : coder_(coder) {
  matches_[0].minLength = 4;
  matches_[1].minLength = 12;
  matches_[2].minLength = 6;
  matches_[3].minLength = 14;
  matches_[2].ignoresRegisters = matches_[3].ignoresRegisters = true;
  for (Match& match : matches_) match.lastSeen.resize(std::size_t{1} << kMatchTableBits);
  history_.resize(16);
}

void CodeCoder::code(CodeSection& section) {
  section_ = &section;
  slotOf_.clear();
  slotUse_.assign(section.slots.size(), {});
  recentSlots_.clear();
  possible_.assign(257, {});
  const auto allow = [&](uint32_t id) {
    for (uint32_t high = (id >> 8) + 256; high; high >>= 1) possible_[256][high] = true;
    for (uint32_t low = (id & 255) + 256; low; low >>= 1) possible_[id >> 8][low] = true;
  };
  allow(0xFFFF);
  for (const auto& slot : section.slots) allow(slot.identity & 0xFFFF);
  for (std::size_t i = 0; i < section.slots.size(); ++i)
    slotOf_.emplace(section.slots[i].identity, static_cast<uint32_t>(i));
  isUsed_.assign(std::max<std::size_t>(section.slots.size(), 1), 0);
  lastFirstUse_ = 0;
  lastLocalSlot_ = 0;
  pending_.clear();
  nextProcedure_ = 0;
  nextFunction_ = 0;
  lastFunction_ = 0;
  method_ = 0;
  callees_.assign(1, {});
  called_.clear();
  uncalled_.clear();
  coming_.clear();
  calleeAfter_.clear();
  libraryStart_ = history_.size();
  address_ = section.address;
  for (uint32_t& word : section.words) {
    codeStart();
    word = codeWord(word);
    finishWord(word);
    address_ += 4;
  }
}

std::optional<Hint> CodeCoder::hintFrom(const Match& match, Unit unit) const {
  if (match.position == 0) return std::nullopt;
  const Past& guess = history_[match.position];
  const std::size_t group =
      std::min<std::size_t>(match.length, 31) * 4 + std::min<std::size_t>(match.misses, 3);
  if (unit == kLabel) return Hint{guess.isLabel, group};
  if (unit == kResolved) return Hint{guess.resolved, group};
  if (unit > kResolved) return std::nullopt;
  // Exact matches must agree up to this field. Matches on the instruction
  // skeleton need only agree on the operation.
  const auto end = guess.units.begin() + static_cast<std::ptrdiff_t>(current_.count);
  const auto compared = match.ignoresRegisters && current_.count > 0 ? guess.units.begin() + 1 : end;
  if (guess.count <= current_.count || !std::equal(guess.units.begin(), compared, current_.units.begin()))
    return std::nullopt;
  return Hint{guess.units[current_.count], group};
}

uint32_t CodeCoder::codeUnit(Unit unit, uint32_t value) { return codeUnit(unit, value, matchHints(unit)); }

std::array<Hint, CodeCoder::kMatches> CodeCoder::matchHints(Unit unit) const {
  std::array<Hint, kMatches> hints;
  for (std::size_t i = 0; i < kMatches; ++i) hints[i] = hintFrom(matches_[i], unit).value_or(Hint());
  return hints;
}

uint32_t CodeCoder::codeUnit(Unit unit, uint32_t value, std::span<const Hint> hints) {
  struct Shape {
    int bits, tableBits;
  };
  static constexpr std::array<Shape, kUnits> kShapes = {{{6, 19}, {8, 18}, {5, 19}, {5, 19}, {8, 19}, {5, 19},
                                                         {8, 18}, {8, 19}, {8, 18}, {8, 18}, {5, 14}, {8, 17},
                                                         {8, 18}, {8, 15}, {1, 17}, {8, 18}, {2, 14}, {1, 16},
                                                         {1, 18}, {4, 16}, {1, 16}, {2, 14}, {8, 14}}};
  const bool slotField = unit == kSlotHigh || unit == kSlotLow;
  const bool predicts = unit <= kLowByte || unit == kResolved || unit == kForward;
  const bool registerField =
      unit == kFirstRegister || unit == kSecondRegister || unit == kOperand || unit == kResult;
  const bool offsetField = unit == kLowByte;
  const std::size_t forecastCount =
      std::size_t{predicts || slotField} + (registerField || offsetField || unit == kOperation);
  // Integer operations use the operand byte for either a register or a literal.
  const bool score = registerField && (unit != kOperand || current_.units[1] < 128);
  static constexpr std::array<std::size_t, 5> kAspects = {64, 128, 32, 256, 256};
  // The role of the previous operation, live temporaries and incoming arguments
  // distinguish otherwise similar sequences of register numbers.
  if (registerField || unit == kFunction || unit == kLabel || unit == kResolved) {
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
  }
  if (!models_[unit]) {
    models_[unit].emplace(BlendedSymbolModel::Options{.bits = kShapes[unit].bits,
                                                      .contexts = contexts_.values().size(),
                                                      .hints = hints.size(),
                                                      .aspects = {kAspects.begin(), kAspects.end()},
                                                      .tableBits = kShapes[unit].tableBits - 1,
                                                      .forecasts = forecastCount,
                                                      .correctForecast = true});
    if (predicts) outputs_[unit] = network_.addOutput(std::size_t{1} << kShapes[unit].bits);
  }
  std::size_t matched = 0;  // the length of the longest match that has a guess
  for (std::size_t i = 0; i < kMatches; ++i) {
    if (hints[i].value) matched = i * 32 + std::min<std::size_t>(matches_[i].length, 31);
  }
  const auto chances = predicts ? forecast(unit) : slotField ? forecastSlot(unit) : std::span<const float>{};
  const std::array<std::size_t, 5> aspects = {
      current_.count == 0 ? past(1).units[0] : std::size_t{current_.units[0]}, matched,
      current_.count < 2 ? address_ / 4 % 4 + (std::min<std::size_t>(sinceCall_, 7)) * 4
                         : std::size_t{current_.units[1] & 31u},
      hashOf({past(1).operation, current_.count}) >> 56,
      hashOf({past(1).units[0], past(2).units[0], current_.count}) >> 56};
  BlendedSymbolModel& model = *models_[unit];
  std::array<std::span<const float>, 2> forecasts = {chances, std::span<const float>{}};
  if (unit == kOperation) forecasts[1] = forecastOperation();
  if (score) forecasts[1] = forecastRegister(unit);
  if (offsetField) forecasts[1] = forecastOffset();
  // Unlike the full context models, the correction needs only two floats
  // per slot. Include individual register and instruction clues here.
  const auto& p1 = past(1);
  const auto& p2 = past(2);
  const auto& p3 = past(3);
  const uint64_t label = current_.isLabel + current_.resolved * 2u;
  const uint64_t start = std::min<std::size_t>(sinceStart_, 40), call = std::min<std::size_t>(sinceCall_, 16);
  const uint64_t op = current_.units[0], a = current_.units[1], b = current_.units[2];
  const uint64_t last = p1.units[0], place = address_ / 4 % 4;
  const uint64_t px = hashOf({op, a, b});
  const auto x = unread_[0], y = unread_[1];
  const std::array<uint64_t, 34> clues = {op,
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
  const auto predictions = std::span(forecasts).first(forecastCount);
  if (unit == kOperation)
    model.begin(contexts_.values(), hints, aspects, predictions, operationClues());
  else
    model.begin(contexts_.values(), hints, aspects, predictions, clues);
  if (slotField) {
    value = coder_.codePossible(model, value, possible_[unit == kSlotHigh ? 256 : current_.units[3]]);
  } else {
    value = coder_.codeWith(model, value);
  }
  if (unit == kOperation) operationNetwork_.learn(value);
  if (score) registers_.learn(value);
  if (offsetField) {
    offsetScores_.learn(value, 0.15f);
    offsetMatch_.learn(offsetChances_, value);
    const uint32_t offset = (uint32_t{current_.units[3]} << 8) | value;
    // A memory instruction now names the base first. Remember the stride
    // on that base and the field accessed with the data register.
    const uint32_t base = current_.units[1], data = current_.units[2];
    Offset& record = offsets_[(offset / 4) & 1023];
    record = {values_[base], offset, static_cast<uint32_t>(sinceStart_ + 1), current_.units[0], data};
    previousDelta_[base] = (offset - lastConstant_[base]) & 0xFFFF;
    recentOffsets_[data] = record;
    lastOffsetForRegister_[base] = offset;
  }
  if (predicts) network_.learn(value);
  tokens_.push_back(static_cast<uint32_t>(unit) * kValues + value);
  if (unit < kFirstOutside) current_.units[current_.count++] = static_cast<std::uint8_t>(value);
  return value;
}

std::span<const float> CodeCoder::forecastRegister(Unit unit) {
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
std::span<const float> CodeCoder::forecastOffset() {
  const uint32_t op = current_.units[0];
  const uint32_t a = current_.units[2], b = current_.units[1];
  const uint32_t high = uint32_t{current_.units[3]} << 8;
  const bool stack = b == kStack;
  const bool memory = op >= kLoadLong;
  const bool store = op >= kStoreLong;
  const uint64_t family = hashOf({op, stack, a == kProcedure});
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
  offsetMatch_.ask({op, a, b, family, stack, frameSize_, high, interval, previous, start, arguments_, kind,
                    past(1).operation, past(1).registers, base, lastSlots_[0]});
  for (uint32_t i = 0; i < 64; ++i) {
    const uint32_t offset = high | i * 4;
    const uint32_t delta = (offset - previous) & 0xFFFF;
    const uint32_t fromEnd = (frameSize_ - offset) & 0xFFFF;
    const uint32_t near = delta <= 64 || delta >= 0x10000 - 64 ? delta : 65;
    const uint32_t relative = stack && fromEnd <= 128 ? fromEnd : 129;
    const uint32_t frame = (offset < frameSize_) + 2u * (offset == frameSize_);
    const uint32_t align = offset & 15;
    const Offset& place = offsets_[(offset / 4) & 1023];
    const bool seen = place.base == base && place.offset == offset && place.clock != 0;
    const uint32_t age = seen ? std::min(static_cast<uint32_t>(sinceStart_) + 1 - place.clock, 32u) : 33;
    const uint32_t writer = seen ? place.op : 0;
    const auto byReg = (offset - reg.offset) & 0xFFFF;
    const auto regNear = byReg <= 64 || byReg >= 0x10000 - 64 ? byReg : 65;
    const float interaction = offsetMatch_.offer(
        i, {i, near, relative, align, frame, age, writer, seen, seen ? place.reg : 32, offset == savedAt_[a],
            hashOf({near, seen}), hashOf({relative, seen}), hashOf({near, age}), seen && place.reg == a,
            offset == 0, static_cast<uint32_t>(std::bit_width(offset))});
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
                         hashOf({family, offset, method_}),
                         hashOf({family, offset, previousDelta_[b]})},
                        interaction);
  }
  offsetChances_ = offsetScores_.probabilities(4);
  return offsetChances_;
}

// At the start of an instruction none of its operand fields have arrived yet.
// Use the roles and register dependencies of previous instructions instead.
std::array<uint64_t, 56> CodeCoder::operationClues() const {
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

std::span<const float> CodeCoder::forecastOperation() {
  const Past& p = past(1);
  const auto& r = registers_.roles();
  std::array<uint32_t, 24> tokens{};
  std::size_t i = 0;
  for (const uint64_t fact : std::array<uint64_t, 24>{p.units[0],
                                                      p.units[1],
                                                      p.units[2],
                                                      p.units[3],
                                                      p.units[4],
                                                      p.operation,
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

std::span<const float> CodeCoder::forecast(Unit unit) {
  tokens_.push_back(kUnits * kValues + static_cast<uint32_t>(unit));
  const auto opcode = current_.units[0];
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
                                                 address_ / 4 % 4};
  uint32_t start = kUnits * (kValues + 1);
  for (const uint64_t fact : facts) {
    tokens_.push_back(start + static_cast<uint32_t>(hashOf({fact, start}) % kFactValues));
    start += kFactValues;
  }
  network_.advance(tokens_);
  tokens_.clear();
  return network_.forecast(outputs_[unit]);
}

uint32_t CodeCoder::codeWord(uint32_t word) {
  current_ = {};
  for (std::size_t i = 1; i < kLongest; ++i) {
    operations_[i] = hashOf({operations_[i - 1], past(i).operation});
    all_[i] = hashOf({all_[i - 1], past(i).all});
  }
  codeLabels();

  const uint32_t operation = codeOperation(word >> 26);
  const uint32_t function = codeFunction(word, operation);
  const uint64_t kind = hashOf({operation, function});
  // Knowing the base distinguishes stack spills, global references and
  // object fields before choosing the register that holds the data.
  if (baseFirst(operation)) {
    const uint32_t b = codeRegister(kSecondRegister, field(word, 16, 5), operation, 0);
    const uint32_t a = codeRegister(kFirstRegister, field(word, 21, 5), kind, b);
    return operation << 26 | a << 21 | b << 16 | codeConstant(field(word, 0, 16), operation, a, b);
  }
  const uint32_t a = codeRegister(kFirstRegister, field(word, 21, 5), operation, function);
  const uint32_t result = operation << 26 | a << 21;
  if (operation >= kFirstBranch) return result | codeBranch(field(word, 0, 21), operation, a);

  if (isInteger(operation)) {
    const uint32_t operand = codeOperand(field(word, 13, 8), kind, a);
    return result | operand << 13 | field(function, 7, 1) << 12 | field(function, 0, 7) << 5 |
           codeRegister(kResult, field(word, 0, 5), kind, hashOf({a, operand}));
  }
  const uint32_t b = codeRegister(kSecondRegister, field(word, 16, 5), kind, a);
  if (isFloat(operation)) {
    return result | b << 16 | function << 5 | codeRegister(kResult, field(word, 0, 5), kind, hashOf({a, b}));
  }
  return result | b << 16 | function << 14 | codeJumpHint(field(word, 0, 14), function, b);
}

// A branch forward does not say where it leads. When the place comes up, it gets a label, and
// then the branches that lead there are picked from those still pending. This is cheaper,
// because labels are where one would expect them, such as behind another jump.
void CodeCoder::codeLabels() {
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
  contexts_.add({last.operation});
  contexts_.add({operations_[2], here % 4});
  contexts_.add({count, age});
  contexts_.add({count, last.operation, here % 4});
  for (std::size_t length = 1; length <= 4; ++length) contexts_.add({all_[length]});
  contexts_.add({age, last.operation});
  contexts_.add({branch, age});
  contexts_.add({operations_[3], here % 4});
  contexts_.add({arguments_, std::min<std::size_t>(sinceCall_, 12)});
  contexts_.add({branch, age, operations_[2]});
  contexts_.add({last.operation, last.registers, branch});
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
    contexts_.add({last.operation, waiting});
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

uint32_t CodeCoder::codeOperation(uint32_t operation) {
  const Past &p1 = past(1), &p2 = past(2);
  const uint64_t label = current_.isLabel + current_.resolved * 2u;
  const uint64_t place = address_ / 4 % 4;
  const uint64_t call = std::min<std::size_t>(sinceCall_, 12);
  contexts_.start({kOperation});
  contexts_.add({p1.operation});
  contexts_.add({operations_[2]});
  contexts_.add({operations_[3]});
  contexts_.add({operations_[4]});
  contexts_.add({operations_[6]});
  contexts_.add({all_[1]});
  contexts_.add({all_[2]});
  contexts_.add({all_[3]});
  contexts_.add({all_[4]});
  contexts_.add({all_[6]});
  contexts_.add({p1.operation, p1.registers});
  contexts_.add({operations_[2], p1.registers, p2.registers});
  contexts_.add({place, operations_[2]});
  contexts_.add({std::min<std::size_t>(sinceStart_, 20), frameSize_, p1.operation});
  contexts_.add({call, operations_[2]});
  contexts_.add({lastWritten_, writtenBefore_, p1.operation});
  contexts_.add({label, operations_[2]});
  contexts_.add({label, p1.operation, p1.registers});
  contexts_.add({arguments_, p1.operation});
  contexts_.add({arguments_, call, lastSlots_[0]});
  contexts_.add({p1.operation, label, std::min<std::size_t>(pending_.size(), 2), place});
  contexts_.add({unread_[0], unread_[1], p1.operation});
  contexts_.add({values_[lastWritten_]});
  contexts_.add({p2.all, p1.operation});
  contexts_.add({p2.operation, past(3).operation, call});
  contexts_.add({method_, std::min<std::size_t>(sinceStart_, 100)});
  contexts_.add({method_, operations_[3]});
  contexts_.add({method_ != 0, isCalled_, std::min<std::size_t>(sinceStart_, 30), p1.all});
  const uint32_t raw = index() > 0 ? section_->words[index() - 1] : 0;
  const uint32_t prefix = raw >> 26 >= kFirstBranch ? raw >> 21 : raw >> 16;
  const bool padding = raw == kNoOperation1 || raw == kNoOperation2;
  contexts_.add({prefix, place, call, label});
  contexts_.add({padding, place, label, p1.operation});
  contexts_.add({prefix, sinceStart_ == 0, p1.operation});
  contexts_.add({p1.operation, values_[unread_[0]], label});
  contexts_.add({p1.operation, values_[unread_[1]], label});
  contexts_.add({label, call, place, pending_.empty(), arguments_});
  contexts_.add({label, call, lastWritten_, unread_[0], arguments_});
  contexts_.add({label, call, p1.operation, arguments_});
  contexts_.add({operations_[3], arguments_, place});
  contexts_.add({operations_[3], lastWritten_, unread_[0]});
  contexts_.add({place, all_[3]});
  // Include the prologue, call and restore phases, even for skipped padding.
  {
    const auto& r = registers_.roles();
    const uint64_t role = r.recent(1), pair = r.recent(2), age = r.branchAge;
    const auto phase = hashOf({r.unrestored(), r.called, r.restored > 0});
    contexts_.add({r.recent(3), place, label});
    contexts_.add({pair, r.operand});
    contexts_.add({role, arguments_, r.pending, place});
    contexts_.add({role, phase, arguments_});
    contexts_.add({role, label, age, place});
    contexts_.add({phase, r.inputs, p1.operation, call});
    contexts_.add({r.recent(4), r.bank});
    contexts_.add({label, arguments_, r.origins[unread_[0]], r.origins[unread_[1]], role});
  }
  return codeUnit(kOperation, operation);
}

uint32_t CodeCoder::codeFunction(uint32_t word, uint32_t operation) {
  const Past& p1 = past(1);
  const auto addAll = [&](uint64_t high) {
    contexts_.start({kFunction, operation, high});
    contexts_.add({0});
    contexts_.add({p1.operation});
    contexts_.add({operations_[2]});
    contexts_.add({operations_[3]});
    contexts_.add({operations_[4]});
    contexts_.add({all_[1]});
    contexts_.add({all_[2]});
    contexts_.add({all_[3]});
    contexts_.add({all_[4]});
    contexts_.add({p1.operation, p1.registers});
    contexts_.add({lastWritten_, p1.operation});
    contexts_.add({std::min<std::size_t>(sinceCall_, 12), p1.operation});
  };
  const auto codeRare = [&](uint32_t value) {
    contexts_.start({kRare, operation});
    contexts_.add({calleeIsKnown_, unread_[0]});
    contexts_.add({p1.operation, unread_[0], unread_[1]});
    contexts_.add({all_[1]});
    contexts_.add({all_[2], arguments_});
    return codeUnit(kRare, value);
  };
  if (isInteger(operation)) {
    addAll(0);
    return codeUnit(kFunction, field(word, 12, 1) << 7 | field(word, 5, 7));
  }
  if (isFloat(operation)) {
    const uint32_t high = codeRare(field(word, 13, 3));
    addAll(high);
    return high << 8 | codeUnit(kFunction, field(word, 5, 8));
  }
  return operation == kJump ? codeRare(field(word, 14, 2)) & 3 : 0;
}

uint32_t CodeCoder::codeRegister(Unit unit, uint32_t value, uint64_t kind, uint64_t before) {
  const Past &p1 = past(1), &p2 = past(2), &p3 = past(3);
  contexts_.start({unit, kind});
  contexts_.add({before});
  contexts_.add({before, p1.operation, p1.registers});
  contexts_.add({before, p1.operation});
  contexts_.add({before, operations_[2]});
  contexts_.add({before, operations_[3]});
  contexts_.add({before, p1.registers, p2.registers});
  contexts_.add({before, operations_[2], p1.registers, p2.registers});
  contexts_.add({before, p1.registers, p2.registers, p3.registers});
  contexts_.add({before, all_[1]});
  contexts_.add({before, all_[2]});
  contexts_.add({before, all_[3]});
  contexts_.add({before, all_[4]});
  contexts_.add({before, lastWritten_, writtenBefore_});
  contexts_.add({before, std::min<std::size_t>(sinceStart_, 20), p1.registers});
  contexts_.add({before, arguments_});
  contexts_.add({before, arguments_, p1.operation, p1.registers});
  contexts_.add({0x100});
  contexts_.add({0x101, p1.operation, p1.registers});
  contexts_.add({0x102, lastWritten_, writtenBefore_});
  contexts_.add({0x103, all_[2]});
  contexts_.add({before, unread_[0], unread_[1]});
  contexts_.add({before, unread_[0], p1.operation});
  contexts_.add({before, values_[lastWritten_]});
  return codeUnit(unit, value);
}

uint32_t CodeCoder::codeOperand(uint32_t value, uint64_t kind, uint32_t a) {
  const Past &p1 = past(1), &p2 = past(2);
  contexts_.start({kOperand, kind});
  contexts_.add({a});
  contexts_.add({a, p1.operation, p1.registers});
  contexts_.add({a, p1.operation});
  contexts_.add({a, operations_[2]});
  contexts_.add({a, p1.registers, p2.registers});
  contexts_.add({a, operations_[2], p1.registers, p2.registers});
  contexts_.add({values_[a]});
  contexts_.add({a, all_[1]});
  contexts_.add({a, all_[2]});
  contexts_.add({a, all_[3]});
  contexts_.add({a, all_[4]});
  contexts_.add({a, lastWritten_, writtenBefore_});
  contexts_.add({a, std::min<std::size_t>(sinceStart_, 20), p1.registers});
  contexts_.add({0x100});
  contexts_.add({0x101, p1.operation, p1.registers});
  contexts_.add({0x102, lastWritten_, writtenBefore_});
  contexts_.add({0x103, all_[2]});
  contexts_.add({a, unread_[0], unread_[1]});
  contexts_.add({unread_[0], unread_[1], p1.operation});
  return codeUnit(kOperand, value);
}

uint32_t CodeCoder::codeBranch(uint32_t distance, uint32_t operation, uint32_t a) {
  const Past& p1 = past(1);
  const auto addAll = [&](uint64_t part) {
    const uint64_t start = std::min<std::size_t>(sinceStart_, 20);
    contexts_.add({part});
    contexts_.add({part, a});
    contexts_.add({part, p1.operation});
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
  if (operation == kBranchToProcedure) {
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
std::optional<uint32_t> CodeCoder::codeCall(uint32_t distance) {
  constexpr uint32_t kNew = 0, kUncalled = 1, kFirstRank = 2, kElsewhere = 255;
  constexpr uint32_t kMaxRank = kElsewhere - kFirstRank - 1;
  constexpr uint32_t kMaxEntry = 3;
  constexpr uint32_t kEntryUnit =
      2;  // procedures that have to set up the global pointer do so in 4 instructions

  // Finds out how to describe the call. This is only of use to the compressor.
  const uint64_t target = address_ + 4 + 4 * signExtend(distance, 21);
  const auto& procedures = section_->procedures;
  const auto after = std::ranges::upper_bound(procedures, target);
  const uint64_t start = after == procedures.begin() ? 0 : *(after - 1);
  uint32_t entry = static_cast<uint32_t>(std::min<uint64_t>((target - start) / 4, 0xFFFF));
  const auto isTarget = [&](std::size_t number) { return callees_[number].address == start; };
  uint32_t choice = kElsewhere;
  uint32_t age = 0;
  if (start != 0 && entry % kEntryUnit == 0 && entry / kEntryUnit <= kMaxEntry) {
    const auto rank = static_cast<std::size_t>(std::ranges::find_if(called_, isTarget) - called_.begin());
    const auto uncalled = std::ranges::find_if(uncalled_, isTarget);
    if (rank < called_.size()) {
      if (rank < kMaxRank) choice = static_cast<uint32_t>(rank) + kFirstRank;
    } else if (uncalled != uncalled_.end()) {
      age = static_cast<uint32_t>(uncalled_.end() - uncalled) - 1;
      if (age < 0xFFFF) choice = kUncalled;
    } else if (start > address_ && coming_.size() < kElsewhere) {
      choice = kNew;
    }
  }

  const Past& last = past(1);
  const std::size_t previous = called_.empty() ? 0 : called_.front();
  const std::array<uint64_t, 4> situations = {hashOf({all_[2], libraryStart_}), hashOf({all_[1], previous}),
                                              hashOf({arguments_, last.operation}),
                                              hashOf({previous, last.operation, arguments_})};
  std::array<Hint, kMatches> hints;
  for (std::size_t i = 0; i < kMatches; ++i) {
    std::size_t guess = 0;
    if (matches_[i ^ 1].position > libraryStart_) guess = history_[matches_[i ^ 1].position].callee;
    if (guess == 0) {
      const auto found = calleeAfter_.find(situations[i]);
      if (found != calleeAfter_.end()) guess = found->second;
    }
    const auto rank = static_cast<std::size_t>(std::ranges::find(called_, guess) - called_.begin());
    if (guess != 0 && rank < kMaxRank)
      hints[i] = {static_cast<uint32_t>(rank) + kFirstRank, std::min<std::size_t>(rank, 63)};
  }
  contexts_.start({kCallee});
  contexts_.add({recentRanks_ & 0xFF});
  contexts_.add({last.operation, arguments_});
  contexts_.add({recentRanks_ & 0xFFFF});
  contexts_.add({previous});
  contexts_.add({previous, arguments_});
  contexts_.add({arguments_, std::min<std::size_t>(sinceCall_, 12)});
  contexts_.add({all_[2]});
  contexts_.add({coming_.size(), std::min<std::size_t>(called_.size(), 20)});
  contexts_.add({method_ != 0, recentRanks_ & 0xFF});
  choice = codeUnit(kCallee, choice, hints);
  recentRanks_ = recentRanks_ << 8 | choice;
  if (choice == kElsewhere) return std::nullopt;

  std::size_t number = 0;
  if (choice == kNew) {
    number = callees_.size();
    callees_.push_back({.address = start, .isComing = true, .calls = {}});
    coming_.push_back(number);
  } else if (choice == kUncalled) {
    const auto codeAge = [&](uint32_t byte, uint64_t part) {
      contexts_.start({kRare, kCallee, part});
      contexts_.add({0});
      contexts_.add({all_[1]});
      contexts_.add({last.operation});
      contexts_.add({uncalled_.size()});
      return codeUnit(kRare, byte);
    };
    const uint32_t high = codeAge(age >> 8, 0x100);
    age = high << 8 | codeAge(age & 0xFF, high);
    if (age >= uncalled_.size()) return 0;  // only if the input is damaged
    const auto place = uncalled_.end() - 1 - static_cast<std::ptrdiff_t>(age);
    number = *place;
    uncalled_.erase(place);
  } else {
    if (choice - kFirstRank >= called_.size()) return 0;
    const auto place = called_.begin() + static_cast<std::ptrdiff_t>(choice - kFirstRank);
    number = *place;
    called_.erase(place);
  }
  called_.insert(called_.begin(), number);
  for (const uint64_t situation : situations) calleeAfter_[situation] = number;
  current_.callee = number;

  Callee& callee = callees_[number];
  contexts_.start({kEntry});
  contexts_.add({callee.entry, choice < kFirstRank ? choice : kFirstRank});
  contexts_.add({number});
  contexts_.add({callee.entry, recentEntries_ & 0xFF, choice < kFirstRank ? choice : kFirstRank});
  entry = codeUnit(kEntry, entry / kEntryUnit);
  recentEntries_ = recentEntries_ << 2 | entry;
  callee.entry = entry + 1;
  if (callee.isComing) {
    callee.calls.push_back(index());
    return entry * kEntryUnit;  // the rest is added when the procedure comes up
  }
  return static_cast<uint32_t>((callee.address + 4 * uint64_t{entry} * kEntryUnit - address_ - 4) / 4) &
         0x1FFFFF;
}

/// At the start of a procedure: completes the calls that were waiting for it.
void CodeCoder::codeCalledHere() {
  std::size_t number = 0;
  if (!coming_.empty()) {
    const auto found =
        std::ranges::find_if(coming_, [&](std::size_t i) { return callees_[i].address == address_; });
    contexts_.start({kCalledHere});
    contexts_.add({coming_.size()});
    contexts_.add({functionChoices_ & 15});
    contexts_.add({functionChoices_ & 15, std::min<std::size_t>(coming_.size(), 4)});
    contexts_.add({calledHere_ & 0xFF, std::min<std::size_t>(coming_.size(), 4)});
    const uint32_t choice = codeUnit(kCalledHere, static_cast<uint32_t>(coming_.end() - found));
    calledHere_ = calledHere_ << 2 | std::min(choice, 3u);
    if (choice > 0 && choice <= coming_.size()) {
      const auto place = coming_.end() - static_cast<std::ptrdiff_t>(choice);
      number = *place;
      coming_.erase(place);
    }
  }
  isCalled_ = number != 0;
  if (!isCalled_) {
    uncalled_.push_back(callees_.size());
    callees_.push_back({.address = address_, .calls = {}});
    return;
  }
  Callee& callee = callees_[number];
  callee.address = address_;
  callee.isComing = false;
  for (const std::size_t call : callee.calls) {
    uint32_t& word = section_->words[call];
    const uint64_t from = section_->address + 4 * call + 4;
    word =
        (word & ~0x1FFFFFu) | (field(word, 0, 21) + static_cast<uint32_t>((address_ - from) / 4)) % 0x200000;
  }
  callee.calls.clear();
}

/// Codes whether something is as it almost always is.
bool CodeCoder::codeExpected(bool isExpected, uint64_t about) {
  contexts_.start({kExpected, about});
  contexts_.add({0});
  contexts_.add({past(1).operation});
  contexts_.add({all_[1]});
  return codeUnit(kExpected, isExpected) != 0;
}

// The lower bits of a jump are almost always 0 after removeJumpHints().
uint32_t CodeCoder::codeJumpHint(uint32_t value, uint32_t function, uint32_t b) {
  if (codeExpected(value == 0, hashOf({function, b, calleeIsKnown_}))) return 0;
  const auto addAll = [&](uint64_t part) {
    contexts_.start({kRare, function, b, calleeIsKnown_, part});
    contexts_.add({0});
    contexts_.add({all_[1]});
    contexts_.add({all_[2]});
    contexts_.add({values_[b]});
  };
  addAll(0x100);
  const uint32_t high = codeUnit(kRare, value >> 8) & 0x3F;
  addAll(high);
  return high << 8 | codeUnit(kRare, value & 0xFF);
}

uint32_t CodeCoder::codeConstant(uint32_t value, uint32_t operation, uint32_t a, uint32_t b) {
  if (operation == kLoadQuad && b == kGlobal) return codeSlot(value, a);
  if (a == kGlobal && (operation == kLoadAddressHigh || operation == kLoadAddress))
    return codePointerPart(value, operation, b);

  const Past &p1 = past(1), &p2 = past(2);
  const auto codeByte = [&](Unit unit, uint32_t byte, uint64_t part) {
    contexts_.start({unit, operation, part});
    contexts_.add({a, b == kStack, b == kZero, b == kGlobal});
    contexts_.add({b});
    contexts_.add({a, b});
    contexts_.add({a, b, p1.operation});
    contexts_.add({a, b, all_[1]});
    contexts_.add({a, b, all_[2]});
    contexts_.add({a, b, all_[3]});
    contexts_.add({values_[b]});
    contexts_.add({a, values_[b]});
    contexts_.add({values_[b], p1.operation});
    contexts_.add({b, lastConstant_[b]});
    contexts_.add({a, b, lastConstant_[b]});
    contexts_.add({a, b, frameSize_});
    contexts_.add({a, b, p1.registers, p1.operation, p2.operation});
    contexts_.add({a, b, values_[a]});
    contexts_.add({lastConstant_[b], p1.operation, p2.operation});
    contexts_.add({values_[b], address_ >> 12});
    contexts_.add({values_[b], address_ >> 10, a});
    contexts_.add({a, b, savedAt_[a]});
    contexts_.add({values_[b], lastConstant_[b]});
    return codeUnit(unit, byte);
  };
  const uint32_t high = codeByte(kHighByte, value >> 8, 0x100);
  return high << 8 | codeByte(kLowByte, value & 0xFF, high);
}

// The global pointer has to be set up again after every call. It is always the same, so only the
// distance to it varies.
uint32_t CodeCoder::codePointerPart(uint32_t value, uint32_t operation, uint32_t b) {
  const bool isHigh = operation == kLoadAddressHigh;
  if (isHigh) pointerBase_ = b == kReturn ? afterCall_ : address_;
  const uint64_t distance = section_->globalPointer - pointerBase_;
  const auto expected = static_cast<uint32_t>(isHigh ? (distance + 0x8000) >> 16 : distance);
  const uint32_t difference = (value - expected) & 0xFFFF;
  if (codeExpected(difference == 0, hashOf({operation, b}))) return expected & 0xFFFF;
  const auto codeByte = [&](uint32_t byte, uint64_t part) {
    contexts_.start({kRare, operation, b, part});
    for (std::size_t i = 0; i < 4; ++i) contexts_.add({i});
    return codeUnit(kRare, byte);
  };
  const uint32_t high = codeByte(difference >> 8, 0x100);
  return ((high << 8 | codeByte(difference & 0xFF, high)) + expected) & 0xFFFF;
}

// A first use tends to be near the last first use. Repeated references tend to
// be to a few recent slots. Estimate both probabilities together, using the symbol's
// identity in other libraries too.
void CodeCoder::chooseSlots(uint32_t a, std::span<const Hint> guesses, uint64_t owner) {
  candidates_.clear();
  const auto& slots = section_->slots;
  const auto add = [&](std::size_t i) {
    if (i < slots.size() && candidates_.size() < kCandidates && !slotUse_[i].included) {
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
  const bool call = a == kProcedure;
  for (uint32_t i = 0; i < candidates_.size(); ++i) {
    const std::size_t pos = candidates_[i];
    const auto& slot = slots[pos];
    const auto& use = slotUse_[pos];
    const bool local = slot.identity >= GlobalSlot::kUnnamed;
    const auto id = slot.identity;
    const uint64_t gap = index() - use.latest;
    const uint64_t age = use.count ? std::min<std::size_t>(gap, 20) : 21;
    const uint64_t level = use.count ? static_cast<uint64_t>(std::bit_width(gap)) : 30;
    const uint64_t count = static_cast<uint64_t>(std::bit_width(use.count));
    const uint64_t distance = pos - (local ? lastLocalSlot_ : lastFirstUse_);
    const uint64_t near = distance + 16 <= 32 ? distance + 16 : 33;
    const uint64_t predicted = id == guesses[0].value   ? 1
                               : id == guesses[1].value ? 2
                               : id == guesses[2].value ? 3
                               : id == guesses[3].value ? 4
                                                        : 0;
    slotScores_.score(i, {hashOf({id, call}),
                          hashOf({a, use.reg, local}),
                          hashOf({predicted, firstUses_ & 15, call}),
                          hashOf({call, local, near, count == 0}),
                          hashOf({call, level, count}),
                          hashOf({call, age}),
                          hashOf({call, slot.owner == owner, owner == 0}),
                          hashOf({call, local, level}),
                          hashOf({id, arguments_}),
                          hashOf({id, lastSlots_[0]}),
                          hashOf({id, lastSlots_[1]}),
                          hashOf({id, values_[16]}),
                          hashOf({id, values_[17]}),
                          hashOf({id, past(1).operation}),
                          hashOf({id, all_[1]}),
                          hashOf({id, method_}),
                          hashOf({call, local, use.reg == a, count}),
                          hashOf({predicted, age}),
                          hashOf({call, age, arguments_}),
                          hashOf({id, use.reg}),
                          hashOf({call, near, level}),
                          hashOf({predicted, call, use.reg == a}),
                          hashOf({call, predicted, count}),
                          hashOf({call, count, gap <= sinceStart_})});
  }
  if (!candidates_.empty()) slotChances_ = slotScores_.probabilities(1, candidates_.size());
}

std::span<const float> CodeCoder::forecastSlot(Unit unit) {
  slotForecast_.fill(0.0f);
  for (std::size_t i = 0; i < candidates_.size(); ++i) {
    const auto id = section_->slots[candidates_[i]].identity & 0xFFFF;
    if (unit == kSlotHigh) {
      slotForecast_[id >> 8] += slotChances_[i];
    } else if (id >> 8 == current_.units[3]) {
      slotForecast_[id & 0xFF] += slotChances_[i];
    }
  }
  return slotForecast_;
}

void CodeCoder::rememberSlot(uint32_t id, uint32_t reg) {
  for (uint32_t i = 0; i < candidates_.size(); ++i) {
    const std::size_t pos = candidates_[i];
    slotUse_[pos].included = false;
    if (section_->slots[pos].identity == id) slotScores_.learn(i, 0.15f);
  }
  const auto found = slotOf_.find(id);
  if (found == slotOf_.end()) return;
  const std::size_t pos = found->second;
  SlotUse& use = slotUse_[pos];
  use.reg = reg;
  ++use.count;
  use.latest = index();
  if (use.count > 1) std::erase(recentSlots_, pos);
  recentSlots_.insert(recentSlots_.begin(), pos);
  if (recentSlots_.size() > kCandidates) recentSlots_.pop_back();
}

uint32_t CodeCoder::codeSlot(uint32_t value, uint32_t a) {
  constexpr uint32_t kNoSlot = 0xFFFF;
  const auto& slots = section_->slots;
  const uint64_t offset = section_->globalPointer + signExtend(value, 16) - section_->slotsAddress;
  const bool isSlot = offset % 8 == 0 && offset / 8 < slots.size();
  const uint32_t identity = isSlot ? slots[offset / 8].identity : kNoSlot;

  // The slots are roughly in the order in which the linker came across them, or the other way
  // round. So where the code uses one for the first time, it is often next to the previous such one.
  constexpr std::size_t kGuesses = 4;
  std::array<Hint, kGuesses> guesses;
  const bool isCall = a == kProcedure;
  const auto isUnused = [&](std::size_t slot) { return slot < slots.size() && !isUsed_[slot]; };
  const std::size_t recent = (firstUses_ & 63) + 64 * isCall;
  if (isUnused(lastFirstUse_ + 1)) guesses[0] = {slots[lastFirstUse_ + 1].identity, recent};
  if (isUnused(lastFirstUse_ - 1)) guesses[1] = {slots[lastFirstUse_ - 1].identity, recent};
  if (isUnused(lastLocalSlot_ + 1)) guesses[2] = {slots[lastLocalSlot_ + 1].identity, recent};
  // Otherwise, the same names follow each other in many libraries, but not every library has them.
  const std::array<uint64_t, 4> situations = {hashOf({all_[3], a}), hashOf({all_[2], a, 2}),
                                              hashOf({lastSlots_[0], lastSlots_[1], isCall, 3}),
                                              hashOf({all_[1], a, 4})};
  for (std::size_t i = 0; i < situations.size() && !guesses[3].value; ++i) {
    const auto known = slotsAfter_.find(situations[i]);
    if (known == slotsAfter_.end()) continue;
    for (std::size_t k = 0; k < known->second.size(); ++k) {
      const auto slot = slotOf_.find(known->second[k]);
      if (slot == slotOf_.end()) continue;
      guesses[3] = {slot->first, (i * 4 + k) * 2 + (isUsed_[slot->second] != 0)};
      break;
    }
  }

  const auto lastSlot = slotOf_.find(lastSlots_[0]);
  const uint64_t owner = lastSlot == slotOf_.end() ? 0 : slots[lastSlot->second].owner;
  const auto codeByte = [&](Unit unit, uint32_t byte, uint64_t part) {
    const Past& p1 = past(1);
    contexts_.start({unit, isCall, part});
    contexts_.add({0});
    contexts_.add({a});
    contexts_.add({p1.operation});
    contexts_.add({all_[1]});
    contexts_.add({all_[2]});
    contexts_.add({all_[3]});
    contexts_.add({lastSlots_[0]});
    contexts_.add({lastSlots_[0], lastSlots_[1]});
    contexts_.add({lastSlots_[1]});
    contexts_.add({values_[16]});
    contexts_.add({values_[17]});
    contexts_.add({lastSlots_[0], lastSlots_[1], lastSlots_[2]});
    contexts_.add({arguments_, values_[16], a});
    contexts_.add({arguments_, lastSlots_[0]});
    contexts_.add({values_[17], arguments_, values_[16]});
    contexts_.add({values_[18], arguments_});
    contexts_.add({method_, lastSlots_[0]});
    contexts_.add({owner, arguments_});
    contexts_.add({sinceStart_ < 30 ? sinceStart_ : 30, frameSize_});
    contexts_.add({owner, lastSlots_[0], arguments_});
    std::array<Hint, kMatches + kGuesses> hints;
    std::ranges::copy(matchHints(unit), hints.begin());
    for (std::size_t i = 0; i < kGuesses; ++i) {
      if (!guesses[i].value) continue;
      const bool isHigh = unit == kSlotHigh;
      if (isHigh || *guesses[i].value >> 8 == part)
        hints[kMatches + i] = {isHigh ? *guesses[i].value >> 8 : *guesses[i].value & 0xFF, guesses[i].group};
    }
    return codeUnit(unit, byte, hints);
  };
  chooseSlots(a, guesses, owner);
  const uint32_t high = codeByte(kSlotHigh, identity >> 8, 0x100);
  const uint32_t coded = high << 8 | codeByte(kSlotLow, identity & 0xFF, high);
  rememberSlot(coded, a);
  lastSlots_ = {coded, lastSlots_[0], lastSlots_[1]};
  for (const uint64_t situation : situations) {
    auto& known = slotsAfter_[situation];
    const auto old = std::find(known.begin(), known.end() - 1, coded);
    std::shift_right(known.begin(), old + 1, 1);
    known[0] = coded;
  }
  if (coded == kNoSlot) return coder_.codeEvenly(value, 16);
  const auto found = slotOf_.find(coded);
  const std::size_t slot = found == slotOf_.end() ? 0 : found->second;
  if (!isUsed_[slot]) {
    isUsed_[slot] = 1;
    if (coded >= GlobalSlot::kUnnamed) {
      lastLocalSlot_ = slot;
    } else {
      firstUses_ = firstUses_ << 2 | (slot == lastFirstUse_ + 1 ? 1 : slot == lastFirstUse_ - 1 ? 2 : 0);
      lastFirstUse_ = slot;
    }
  }
  const uint64_t place = section_->slotsAddress + 8 * uint64_t{slot};
  return static_cast<uint32_t>(place - section_->globalPointer) & 0xFFFF;
}

void CodeCoder::codeStart() {
  current_ = {};
  if (address_ % CodeSection::kAlignment != 0) return;
  auto& procedures = section_->procedures;
  const Past& last = past(1);
  contexts_.start({kStart});
  contexts_.add({ended_, pending_.empty()});
  contexts_.add({ended_, pending_.size(), last.operation});
  contexts_.add({last.operation, last.registers});
  contexts_.add({std::min<std::size_t>(sinceStart_, 20), last.operation});
  const bool starts = nextProcedure_ < procedures.size() && procedures[nextProcedure_] == address_;
  if (!codeUnit(kStart, starts)) return;
  if (nextProcedure_ == procedures.size()) procedures.push_back(address_);
  ++nextProcedure_;
  codeCalledHere();
  previousLength_ = std::min<std::size_t>(sinceStart_, 30);

  // Most procedures belong to a symbol, usually the one after that of the previous one.
  auto& functions = section_->functions;
  method_ = 0;
  for (std::size_t count = 0;; ++count) {
    const auto isHere = [&](const CodeFunction& function) {
      return !function.isPlaced && function.address == address_;
    };
    const auto found = std::ranges::find_if(functions, isHere);
    const auto number = static_cast<std::size_t>(found - functions.begin());
    enum Choice : uint32_t { kNone, kNext, kSkipped, kLater };
    const bool hasNext = nextFunction_ < functions.size();
    const uint32_t choice = found == functions.end()  ? kNone
                            : number == nextFunction_ ? kNext
                            : number < nextFunction_  ? kSkipped
                                                      : kLater;
    const uint64_t recent = functionChoices_ & 0xFF;
    contexts_.start({kFunctionChoice, count, hasNext, isCalled_});
    contexts_.add({recent & 3});
    contexts_.add({recent});
    contexts_.add({functionChoices_ & 0xFFFF});
    contexts_.add({hasNext ? functions[nextFunction_].method : 0});
    contexts_.add({hasNext ? functions[nextFunction_].method : 0, recent & 15});
    contexts_.add({hasNext ? functions[nextFunction_].owner : 0, recent & 3});
    contexts_.add({functionChoices_ & 0xFFFFFF});
    contexts_.add({recent & 15, previousLength_});
    contexts_.add(
        {hasNext && nextFunction_ > 0 && functions[nextFunction_].owner == functions[nextFunction_ - 1].owner,
         recent & 15});
    const uint32_t coded = codeUnit(kFunctionChoice, choice);
    functionChoices_ = functionChoices_ << 2 | coded;
    if (coded == kNone) break;
    if (coded == kSkipped || coded == kLater) nextFunction_ = codeOtherFunction(number, coded == kSkipped);
    if (nextFunction_ >= functions.size()) break;  // only if the input is damaged
    lastFunction_ = nextFunction_;
    CodeFunction& function = functions[nextFunction_++];
    function.address = address_;
    function.isPlaced = true;
    method_ = function.method;
  }
  beginProcedure();
}

// Symbols are in the order in which the linker first came across them. So if the code of another
// input file refers to a symbol, it comes too early, and is left over until its procedure turns up.
std::size_t CodeCoder::codeOtherFunction(std::size_t number, bool wasSkipped) {
  constexpr uint32_t kFar = 255;
  const auto& functions = section_->functions;
  std::vector<std::size_t> candidates;
  std::size_t likely = 0;  // how many of them are methods of the current class
  if (wasSkipped) {
    const uint64_t owner = lastFunction_ < functions.size() ? functions[lastFunction_].owner : 0;
    for (std::size_t i = 0; i < nextFunction_; ++i) {
      if (functions[i].isPlaced) continue;
      const bool isLikely = functions[i].owner == owner;
      candidates.insert(
          isLikely ? candidates.begin() + static_cast<std::ptrdiff_t>(likely) : candidates.end(), i);
      likely += isLikely;
    }
  } else {
    for (std::size_t i = nextFunction_; i < functions.size() && candidates.size() < kFar; ++i) {
      if (!functions[i].isPlaced) candidates.push_back(i);
    }
  }
  const auto rank = std::ranges::find(candidates, number) - candidates.begin();
  contexts_.start({kRare, kFunctionChoice, wasSkipped});
  contexts_.add({0});
  contexts_.add({std::min<std::size_t>(likely, 40)});
  contexts_.add({likely > 0, functionChoices_ & 0xFF});
  contexts_.add({lastRank_});
  const uint32_t coded = codeUnit(kRare, static_cast<uint32_t>(std::min<std::ptrdiff_t>(rank, kFar)));
  lastRank_ = coded;
  current_ = {};
  if (coded < candidates.size() && coded < kFar) return candidates[coded];
  return coder_.codeEvenly(static_cast<uint32_t>(number), 16);
}

void CodeCoder::beginProcedure() {
  registers_.reset();
  offsets_ = {};
  recentOffsets_ = {};
  previousDelta_ = {};
  lastOffsetForRegister_ = {};
  for (uint32_t r = 0; r < kRegisters; ++r) values_[r] = hashOf({r, 0x55});
  unread_ = {kZero, kZero};
  savedAt_.fill(0);
  stack_.clear();
  arguments_ = 0;
  sinceStart_ = 0;
  sinceCall_ = 0;
  ended_ = false;
}

void CodeCoder::finishWord(uint32_t word) {
  const uint32_t operation = word >> 26, a = field(word, 21, 5), b = field(word, 16, 5);
  if (operation == kBranch || (operation == kJump && field(word, 14, 2) != 1)) ended_ = true;
  updateValues(word);
  registers_.observe(word);
  ++sinceStart_;
  ++sinceCall_;
  if (operation == kBranchToProcedure || (operation == kJump && field(word, 14, 2) == 1)) {
    afterCall_ = address_ + 4;
    sinceCall_ = 0;
    arguments_ = 0;
  }

  const bool aboutGlobal = a == kGlobal && (operation == kLoadAddress || operation == kLoadAddressHigh);
  if (aboutGlobal || word == kNoOperation1 || word == kNoOperation2)
    return;  // these would only blur the history

  const bool hasFunction = isInteger(operation) || isFloat(operation) || operation == kJump;
  current_.operation = hashOf({operation, hasFunction ? current_.units[1] : 0u, b == kStack, b == kGlobal});
  current_.registers = hashOf({a, isInteger(operation) && field(word, 12, 1) ? 32 : b,
                               isInteger(operation) || isFloat(operation) ? field(word, 0, 5) : 32});
  current_.all = 0;
  for (std::size_t i = 0; i < current_.count; ++i) current_.all = hashOf({current_.all, current_.units[i]});
  if (operation >= kFirstBranch) current_.all = hashOf({operation, a});
  current_.skeleton = hashOf(
      {current_.operation, a == kZero, a == kProcedure, a == kStack, operation < kFirstBranch && b == kZero});
  history_.push_back(current_);
  for (Match& match : matches_) updateMatch(match);
}

void CodeCoder::updateMatch(Match& match) {
  const auto key = [&](const Past& word) { return match.ignoresRegisters ? word.skeleton : word.all; };
  const std::size_t size = history_.size();
  if (match.position > 0) {
    if (key(history_[match.position]) == key(history_.back())) {
      ++match.length;
      if (match.length > 16) match.misses = 0;
    } else {
      match.length = 0;
      ++match.misses;
    }
    ++match.position;
    if (match.misses > 8) match.position = 0;
  }
  uint64_t hash = 0;
  for (std::size_t age = 1; age <= match.minLength; ++age) hash = hashOf({hash, key(past(age))});
  uint32_t& lastSeen = match.lastSeen[hash >> (64 - kMatchTableBits)];
  if (lastSeen > 0 && (match.position == 0 || match.length < match.minLength)) {
    std::size_t length = 0;
    while (length < 64 && lastSeen > length &&
           key(history_[lastSeen - 1 - length]) == key(history_[size - 1 - length]))
      ++length;
    if (length >= match.minLength) {
      match.position = lastSeen;
      match.length = length;
      match.misses = 0;
    }
  }
  lastSeen = static_cast<uint32_t>(size);
}

// Follows what the registers hold. A hash of how a value was computed stands for the value.
void CodeCoder::updateValues(uint32_t word) {
  const uint32_t operation = word >> 26, a = field(word, 21, 5), b = field(word, 16, 5),
                 constant = field(word, 0, 16);
  const auto read = [&](uint32_t source) {
    if (unread_[0] == source)
      unread_ = {unread_[1], 31};
    else if (unread_[1] == source)
      unread_[1] = 31;
  };
  const auto write = [&](uint32_t target, uint64_t value) {
    if (target == kZero) return;
    if (target != unread_[0]) unread_ = {target, unread_[0]};
    values_[target] = value;
    lastConstant_[target] = 0;
    if (target == kGlobal) return;
    if (target >= 16 && target < 22) arguments_ |= 1u << (target - 16);
    if (target == kProcedure) arguments_ |= 64;
    if (target != lastWritten_) writtenBefore_ = lastWritten_;
    lastWritten_ = target;
  };
  const bool stores = operation == 0x0D || operation == 0x0E || operation == 0x0F ||
                      (operation >= 0x24 && operation < 0x28) || operation >= 0x2C;
  if (isInteger(operation) || stores) read(a);
  if (operation < kFirstBranch && !(isInteger(operation) && field(word, 12, 1))) read(b);
  if (isInteger(operation)) {
    const bool literal = field(word, 12, 1) == 1;
    const uint64_t right = literal ? field(word, 13, 8) : values_[b];
    const uint32_t function = field(word, 5, 7);
    const bool isMove = operation == 0x11 && function == 0x20 && a == kZero && !literal;
    write(field(word, 0, 5),
          isMove ? right : hashOf({operation, function, a == kZero ? 0 : values_[a], right}));
    return;
  }
  if (isFloat(operation) || operation >= kFirstBranch) return;
  if (operation == kJump) {
    calleeIsKnown_ = false;
    if (field(word, 14, 2) == 1) {
      // Calls keep only some registers.
      const uint64_t called = values_[b];
      for (uint32_t r = 0; r < kRegisters; ++r) {
        if (r < 9 || (r > 15 && r < 26) || r == 27 || r == 28) values_[r] = hashOf({called, r});
      }
    }
    if (field(word, 14, 2) == 1) unread_ = {0, 31};
    return;
  }
  lastConstant_[b] = constant;
  if (operation == kLoadQuad && a == kProcedure) calleeIsKnown_ = b == kGlobal;
  if (operation == kLoadAddress || operation == kLoadAddressHigh) {
    if (a == kStack) {
      if (b == kStack && constant >= 0x8000) {
        frameSize_ = 0x10000 - constant;
      }
      return;
    }
    write(a, hashOf({operation, constant, values_[b]}));
  } else if (operation >= 0x0A && operation <= 0x0C) {
    write(a, hashOf({operation, constant, values_[b]}));
  } else if (operation == 0x28 || operation == kLoadQuad) {
    if (b == kStack) {
      const auto found = stack_.find(constant);
      write(a, found == stack_.end() ? hashOf({constant}) : found->second);
    } else if (b == kGlobal) {
      write(a, hashOf({lastSlots_[0]}));
    } else {
      write(a, hashOf({operation, constant, values_[b]}));
    }
  } else if (operation == 0x2C || operation == 0x2D) {
    if (b == kStack) {
      stack_[constant] = values_[a];
      savedAt_[a] = constant;
    }
  }
}

}  // namespace silpack::mozilla
