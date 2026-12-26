#include "files/mozilla/code_coder.h"

#include <algorithm>

#include "core/hash.h"

namespace silpack::mozilla {
namespace {

using std::uint32_t;
using std::uint64_t;

enum Operation : uint32_t {
  kLoadAddress = 0x08,
  kLoadAddressHigh = 0x09,
  kJump = 0x1A,
  kLoadQuad = 0x29,
  kFirstInteger = 0x10,
  kLastInteger = 0x13,
  kFirstFloat = 0x14,
  kLastFloat = 0x17,
  kFirstBranch = 0x30,
  kBranch = 0x30,
  kBranchToProcedure = 0x34,
};
enum Register : uint32_t { kProcedure = 27, kReturn = 26, kGlobal = 29, kStack = 30, kZero = 31 };

constexpr bool isInteger(uint32_t operation) {
  return operation >= kFirstInteger && operation <= kLastInteger;
}
constexpr bool isFloat(uint32_t operation) { return operation >= kFirstFloat && operation <= kLastFloat; }

constexpr uint32_t field(uint32_t word, int low, int bits) { return word >> low & ((1u << bits) - 1); }
constexpr uint64_t signExtend(uint32_t value, int bits) {
  const uint64_t sign = uint64_t{1} << (bits - 1);
  return (uint64_t{value} ^ sign) - sign;
}

constexpr int kMatchTableBits = 22;

// Two instructions that do nothing, and fill up the space before a label.
constexpr uint32_t kNoOperation1 = 0x2FFE0000;
constexpr uint32_t kNoOperation2 = 0x47FF041F;

}  // namespace

CodeCoder::CodeCoder(SymbolCoder& coder) : coder_(coder) {
  matches_[0].minLength = 4;
  matches_[1].minLength = 12;
  for (Match& match : matches_) match.lastSeen.resize(std::size_t{1} << kMatchTableBits);
  history_.resize(16);
}

void CodeCoder::code(CodeSection& section) {
  section_ = &section;
  slotOf_.clear();
  for (std::size_t i = 0; i < section.slots.size(); ++i)
    slotOf_.emplace(section.slots[i].identity, static_cast<uint32_t>(i));
  pending_.clear();
  address_ = section.address;
  for (uint32_t& word : section.words) {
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
  // The guess only makes sense if the instruction agrees up to here.
  const auto end = guess.units.begin() + static_cast<std::ptrdiff_t>(current_.count);
  if (guess.count <= current_.count || !std::equal(guess.units.begin(), end, current_.units.begin()))
    return std::nullopt;
  return Hint{guess.units[current_.count], group};
}

uint32_t CodeCoder::codeUnit(Unit unit, uint32_t value) {
  struct Shape {
    int bits, tableBits;
  };
  static constexpr std::array<Shape, kUnits> kShapes = {{{6, 20},
                                                         {8, 19},
                                                         {5, 20},
                                                         {5, 20},
                                                         {8, 20},
                                                         {5, 20},
                                                         {8, 19},
                                                         {8, 20},
                                                         {8, 18},
                                                         {8, 19},
                                                         {5, 14},
                                                         {8, 17},
                                                         {8, 18},
                                                         {8, 15},
                                                         {1, 18},
                                                         {4, 16},
                                                         {1, 17}}};
  static constexpr std::array<std::size_t, 6> kAspects = {64, 64, 32, 256, 256, 256};
  if (!models_[unit]) {
    models_[unit].emplace(BlendedSymbolModel::Options{.bits = kShapes[unit].bits,
                                                      .contexts = contexts_.values().size(),
                                                      .hints = kMatches,
                                                      .aspects = {kAspects.begin(), kAspects.end()},
                                                      .tableBits = kShapes[unit].tableBits});
  }
  std::array<Hint, kMatches> hints;
  std::size_t matched = 0;  // the length of the longest match
  for (std::size_t i = 0; i < kMatches; ++i) {
    const auto hint = hintFrom(matches_[i], unit);
    if (!hint) continue;
    hints[i] = *hint;
    matched = i * 32 + std::min<std::size_t>(matches_[i].length, 31);
  }
  const std::array<std::size_t, 6> aspects = {
      current_.count == 0 ? past(1).units[0] : std::size_t{current_.units[0]},
      matched,
      current_.count < 2 ? address_ / 4 % 4 + (std::min<std::size_t>(sinceCall_, 7)) * 4
                         : std::size_t{current_.units[1] & 31u},
      hashOf({past(1).operation, current_.count}) >> 56,
      hashOf({past(1).units[0], past(2).units[0], current_.count}) >> 56,
      current_.count < 2 ? unread_[0] * 8 + std::min<std::size_t>(sinceCall_, 7)
                         : hashOf({current_.units[0], current_.units[1], current_.count}) >> 56};
  BlendedSymbolModel& model = *models_[unit];
  model.begin(contexts_.values(), hints, aspects);
  value = coder_.codeWith(model, value);
  if (unit != kLabel && unit != kResolved)
    current_.units[current_.count++] = static_cast<std::uint8_t>(value);
  return value;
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
  if (operation == kJump)
    return result | b << 16 | function << 14 | codeJumpHint(field(word, 0, 14), function, b);
  return result | b << 16 | codeConstant(field(word, 0, 16), operation, a, b);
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
    contexts_.add({0});
    contexts_.add({p1.operation});
    contexts_.add({all_[1]});
    contexts_.add({all_[2]});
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
  if (operation != kBranchToProcedure) {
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

// The lower bits of a jump tell the processor where it is likely to end up.
uint32_t CodeCoder::codeJumpHint(uint32_t value, uint32_t function, uint32_t b) {
  const uint64_t expected = callee_ && b == kProcedure ? (*callee_ - address_ - 4) / 4 : 0;
  const auto difference = static_cast<uint32_t>(value - expected) & 0x3FFF;
  const auto addAll = [&](uint64_t part) {
    contexts_.start({kRare, function, b, callee_.has_value(), part});
    contexts_.add({0});
    contexts_.add({all_[1]});
    contexts_.add({all_[2]});
    contexts_.add({values_[b]});
  };
  addAll(0x100);
  const uint32_t high = codeUnit(kRare, difference >> 8) & 0x3F;
  addAll(high);
  return static_cast<uint32_t>((high << 8 | codeUnit(kRare, difference & 0xFF)) + expected) & 0x3FFF;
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
  const auto codeByte = [&](uint32_t byte, uint64_t part) {
    contexts_.start({kRare, operation, b, part});
    for (std::size_t i = 0; i < 4; ++i) contexts_.add({i});
    return codeUnit(kRare, byte);
  };
  const uint32_t high = codeByte(difference >> 8, 0x100);
  return ((high << 8 | codeByte(difference & 0xFF, high)) + expected) & 0xFFFF;
}

uint32_t CodeCoder::codeSlot(uint32_t value, uint32_t a) {
  constexpr uint32_t kNoSlot = 0xFFFF;
  const uint64_t offset = section_->globalPointer + signExtend(value, 16) - section_->slotsAddress;
  const bool isSlot = offset % 8 == 0 && offset / 8 < section_->slots.size();
  const uint32_t identity = isSlot ? section_->slots[offset / 8].identity : kNoSlot;
  const auto codeByte = [&](Unit unit, uint32_t byte, uint64_t part) {
    const Past& p1 = past(1);
    contexts_.start({unit, a == kProcedure, part});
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
    return codeUnit(unit, byte);
  };
  const uint32_t high = codeByte(kSlotHigh, identity >> 8, 0x100);
  const uint32_t coded = high << 8 | codeByte(kSlotLow, identity & 0xFF, high);
  lastSlots_ = {coded, lastSlots_[0], lastSlots_[1]};
  if (coded == kNoSlot) return coder_.codeEvenly(value, 16);
  const auto found = slotOf_.find(coded);
  const uint64_t place = section_->slotsAddress + 8 * uint64_t{found == slotOf_.end() ? 0 : found->second};
  return static_cast<uint32_t>(place - section_->globalPointer) & 0xFFFF;
}

void CodeCoder::finishWord(uint32_t word) {
  const uint32_t operation = word >> 26, a = field(word, 21, 5), b = field(word, 16, 5);
  if (ended_ && word != kNoOperation1 && word != kNoOperation2) {
    if (pending_.empty()) {
      for (uint32_t r = 0; r < kRegisters; ++r) values_[r] = hashOf({r, 0x55});
      unread_ = {31, 31};
      savedAt_.fill(0);
    }
    ended_ = false;
  }
  if (operation == kBranch || (operation == kJump && field(word, 14, 2) != 1)) ended_ = true;
  updateValues(word);
  ++sinceStart_;
  ++sinceCall_;
  if (operation == kBranchToProcedure || (operation == kJump && field(word, 14, 2) == 1)) {
    afterCall_ = address_ + 4;
    sinceCall_ = 0;
    arguments_ = 0;
  }
  if (operation == kJump && field(word, 14, 2) == 2) sinceStart_ = 0;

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
  history_.push_back(current_);
  for (Match& match : matches_) updateMatch(match);
}

void CodeCoder::updateMatch(Match& match) {
  const std::size_t size = history_.size();
  if (match.position > 0) {
    if (history_[match.position].all == history_.back().all) {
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
  for (std::size_t age = 1; age <= match.minLength; ++age) hash = hashOf({hash, past(age).all});
  uint32_t& lastSeen = match.lastSeen[hash >> (64 - kMatchTableBits)];
  if (lastSeen > 0 && (match.position == 0 || match.length < match.minLength)) {
    std::size_t length = 0;
    while (length < 64 && lastSeen > length &&
           history_[lastSeen - 1 - length].all == history_[size - 1 - length].all)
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
    if (field(word, 14, 2) == 1) {
      // Calls keep only some registers.
      const uint64_t called = values_[b];
      for (uint32_t r = 0; r < kRegisters; ++r) {
        if (r < 9 || (r > 15 && r < 26) || r == 27 || r == 28) values_[r] = hashOf({called, r});
      }
    }
    if (field(word, 14, 2) == 1) unread_ = {0, 31};
    callee_.reset();
    return;
  }
  lastConstant_[b] = constant;
  if (operation == kLoadQuad && a == kProcedure) {
    callee_.reset();
    const uint64_t offset = section_->globalPointer + signExtend(constant, 16) - section_->slotsAddress;
    if (b == kGlobal && offset / 8 < section_->slots.size()) callee_ = section_->slots[offset / 8].value;
  }
  if (operation == kLoadAddress || operation == kLoadAddressHigh) {
    if (a == kStack) {
      if (b == kStack && constant >= 0x8000) {
        frameSize_ = 0x10000 - constant;
        sinceStart_ = 0;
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
