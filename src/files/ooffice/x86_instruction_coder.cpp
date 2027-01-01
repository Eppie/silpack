#include "files/ooffice/x86_instruction_coder.h"

#include <algorithm>
#include <array>
#include <stdexcept>

#include "core/fail.h"
#include "core/hash.h"

namespace silpack::ooffice {
namespace {

using namespace x86;
using std::uint64_t;
using Kind = CodeListing::Item::Kind;

constexpr std::uint32_t kAlignment = 16;  // of functions
constexpr std::uint8_t kNop = 0x90;
constexpr std::uint8_t kBreakpoint = 0xCC;
constexpr int kAbsolute = 0x25;                  // ModRM of jmp [address]
constexpr std::uint32_t kFarthestJump = 0x8000;  // within a function
constexpr std::uint32_t kFarthestTable = 20000;
constexpr std::uint32_t kLargestTable = 0xFFFF;
constexpr std::uint32_t kLargestCase = 0xFFFFFF;

bool isImportJump(const Instruction& x) { return x.opcode == 0xFF && x.modRm == kAbsolute; }
bool loadsByte(const Instruction& x) { return x.opcode == 0x8A || x.opcode == 0x1B6; }

std::int32_t add(std::int32_t a, std::int32_t b) {
  return static_cast<std::int32_t>(static_cast<std::uint32_t>(a) + static_cast<std::uint32_t>(b));
}
std::int32_t subtract(std::int32_t a, std::int32_t b) {
  return static_cast<std::int32_t>(static_cast<std::uint32_t>(a) - static_cast<std::uint32_t>(b));
}

}  // namespace

X86InstructionCoder::X86InstructionCoder(FieldCoder& coder, const PeImage& layout,
                                         std::span<std::uint8_t> image, ByteView outline, const Facts* facts)
    : layout_(layout),
      image_(image),
      facts_(facts),
      coder_(coder),
      operands_(coder, state_, layout, outline),
      gap_({.name = "gap", .bits = 2, .sets = {64}, .tableBits = 14}),
      isPadding_({.name = "padding", .bits = 1, .sets = {16}, .tableBits = 12}),
      isTailCall_({.name = "tail call", .bits = 1, .sets = {16}, .tableBits = 12}),
      isTable_({.name = "is table", .bits = 1, .sets = {2}, .tableBits = 12}),
      isFunction_({.name = "is function", .bits = 1, .sets = {256}, .tableBits = 16}),
      whichTable_({.name = "which table", .bits = 3, .sets = {8}, .tableBits = 12}),
      byte_({.name = "other bytes", .sets = {1}, .tableBits = 14}) {}

void X86InstructionCoder::write(int offset, int size, std::int32_t value) {
  const std::size_t at = position_ + static_cast<std::uint32_t>(offset);
  for (int i = 0; i < size; ++i) {
    image_[at + static_cast<std::size_t>(i)] =
        static_cast<std::uint8_t>(static_cast<std::uint32_t>(value) >> (8 * i));
  }
}

void X86InstructionCoder::codeSection(const PeImage::Section& section, progress::Stream* progress) {
  if (!coder_.isDryRun() && !forecaster_) forecaster_ = std::make_unique<CodeForecaster>(state_);
  coder_.setForecaster(forecaster_.get());
  section_ = section;
  position_ = section.rawDataOffset;
  tables_.clear();
  tablesSomewhere_.clear();
  startsFunction_ = true;
  std::uint32_t reported = position_;
  while (position_ < section.rawDataEnd) {
    if (progress) progress->advance(position_ - reported);
    reported = position_;
    if (forecaster_) forecaster_->beginInstruction();
    if (countsInstructions()) resolveBranches();
    tables_.erase(tables_.begin(), tables_.lower_bound(position_));
    if (!tablesSomewhere_.empty() && state_.isAfterFlowEnd && state_.labels.empty()) findTable();
    if (!tables_.empty() && tables_.begin()->first == position_) {
      const Table table = tables_.begin()->second;
      tables_.erase(tables_.begin());
      codeTable(table);
    } else if (section.rawDataEnd - position_ < kMaxLength) {
      codeByte();
    } else {
      const bool expectsTable = !tables_.empty() || !tablesSomewhere_.empty();
      if (startsFunction_ || (!expectsTable && state_.isFunctionComplete(position_))) {
        if (!startsFunction_ && position_ % kAlignment != 0 && codeGap()) continue;
        startFunction();
      }
      codeInstruction();
    }
  }
  coder_.setForecaster(nullptr);
}

void X86InstructionCoder::list(Kind kind) {
  if (!coder_.isDryRun()) return;
  CodeListing::Item item{.kind = kind};
  item.instruction = state_.current;
  item.instruction.position = position_;
  item.startsFunction = state_.functionStart == position_ && listing_.functions.contains(position_);
  listing_.items.push_back(item);
}

void X86InstructionCoder::startFunction() {
  const FunctionTable::Id id = calls_.codeStart(position_);
  if (id != X86InstructionState::kNoFunction) {
    FunctionTable::Function& function = state_.functions[id];
    for (const FunctionTable::Reference& reference : function.waiting) fillIn(reference, position_);
    function.waiting = {};
  }
  state_.enterFunction(position_);
  state_.function = id;
  startsFunction_ = false;
  if (coder_.isDryRun()) listing_.functions.insert(position_);
}

void X86InstructionCoder::fillIn(FunctionTable::Reference reference, std::uint32_t address) {
  writeLe32(image_, reference.position,
            reference.isDistance ? address - (reference.position + 4) : address + layout_.imageBase);
}

void X86InstructionCoder::referToFunction(FunctionTable::Id id, FunctionTable::Reference reference) {
  if (id == X86InstructionState::kNoFunction) return;
  FunctionTable::Function& function = state_.functions[id];
  if (function.isPlaced) {
    fillIn(reference, function.address);
  } else {
    function.waiting.push_back(reference);
  }
}

void X86InstructionCoder::codeInstruction() {
  state_.beginInstruction(position_);
  codeOpcode();
  CodeInstruction& x = state_.current;
  if (x.prefixCount == 0 && (x.opcode == kNop || x.opcode == kBreakpoint) &&
      codePadding(static_cast<std::uint8_t>(x.opcode))) {
    return;
  }

  const int modRmAt = x.prefixCount + x.opcodeSize();
  if (hasModRm(x.opcode)) {
    x.modRm = opcodes_.codeModRm(static_cast<std::uint8_t>(read(modRmAt, 1)));
    write(modRmAt, 1, x.modRm);
  }
  if (hasSib(x.modRm)) {
    x.sib = opcodes_.codeSib(static_cast<std::uint8_t>(read(modRmAt + 1, 1)));
    write(modRmAt + 1, 1, x.sib);
  }
  x.displacementSize = displacementSize(x.opcode, x.modRm, x.sib);
  x.immediateSize = immediateSize(x.opcode, x.modRm, x.has16BitOperands);
  codeDisplacement();
  codeImmediate();
  const int popped = codePopped();
  noteTables();

  if (isReturn(x.opcode) && state_.function != X86InstructionState::kNoFunction) {
    int& known = state_.functions[state_.function].popped;
    if (known == FunctionTable::kUnknown) known = x.immediate & 0xFFFF;
  }
  const int length = x.length();
  startsFunction_ = isImportJump(x);
  state_.endInstruction(popped);
  position_ += static_cast<std::uint32_t>(length);
}

void X86InstructionCoder::codeOpcode() {
  CodeInstruction& x = state_.current;
  std::uint32_t soFar = 0;
  const auto next = [&](int offset) {
    const std::uint8_t byte = opcodes_.codeOpcodeByte(static_cast<std::uint8_t>(read(offset, 1)), soFar);
    write(offset, 1, byte);
    soFar = soFar << 8 | byte;
    return byte;
  };
  std::uint8_t byte = next(0);
  while (x.prefixCount < kMaxPrefixes && isPrefix(byte)) {
    (byte == kOperandSizePrefix ? x.has16BitOperands : x.hasOtherPrefix) = true;
    ++x.prefixCount;
    byte = next(x.prefixCount);
  }
  x.opcode = byte;
  if (byte == kTwoByteEscape) x.opcode = static_cast<std::uint16_t>(kTwoByte + next(x.prefixCount + 1));
}

std::uint32_t X86InstructionCoder::paddingEnd() const {
  return std::min(position_ / kAlignment * kAlignment + kAlignment, section_.rawDataEnd);
}

bool X86InstructionCoder::isPadding(std::uint8_t byte) const {
  return std::all_of(image_.begin() + position_, image_.begin() + paddingEnd(),
                     [&](std::uint8_t b) { return b == byte; });
}

void X86InstructionCoder::skipPadding(std::uint8_t byte) {
  const std::uint32_t end = paddingEnd();
  std::fill(image_.begin() + position_, image_.begin() + end, byte);
  list(Kind::kPadding);
  state_.skipPadding(byte);
  startsFunction_ = true;
  state_.isAfterFlowEnd = true;
  position_ = end;
}

bool X86InstructionCoder::codeGap() {
  static constexpr std::array<std::uint8_t, 3> kFillers = {kNop, kBreakpoint, 0};
  std::uint32_t filler = 0;
  for (std::uint32_t i = 0; i < kFillers.size(); ++i) {
    if (isPadding(kFillers[i])) filler = i + 1;
  }
  const CodeInstruction &a = state_.last(1), &b = state_.last(2);
  filler = coder_.code(
      gap_, filler,
      {.contexts = {a.opcode, hashOf({a.opcode, b.opcode}), hashOf({a.opcode, position_ % kAlignment}),
                    hashOf({a.form, b.form, position_ >> 12}), state_.lastGaps & 0xFFF},
       .guesses = {},
       .sets = {state_.lastGaps & 0x3F}});
  state_.lastGaps = state_.lastGaps << 2 | filler;
  if (filler == 0) return false;
  skipPadding(kFillers[filler - 1]);
  return true;
}

bool X86InstructionCoder::codePadding(std::uint8_t byte) {
  if (!coder_.code(
          isPadding_, isPadding(byte),
          {.contexts = {state_.isAfterFlowEnd, hashOf({position_ % kAlignment, state_.last(1).opcode})},
           .guesses = {},
           .sets = {state_.isAfterFlowEnd}})) {
    return false;
  }
  skipPadding(byte);
  return true;
}

void X86InstructionCoder::codeDisplacement() {
  CodeInstruction& x = state_.current;
  const int at = x.displacementOffset(), size = x.displacementSize;
  const std::int32_t old = read(at, size);
  x.isInFrame = isInMemory(x.modRm) && state_.base() == Machine::kFrame;
  if (x.isInFrame) {
    const int base = hasSib(x.modRm) ? rmOf(x.sib) : x.rm();
    const std::int32_t depth = base == kEbp ? state_.machine.framePointer() : state_.machine.depth();
    if (size > 0) {
      const std::int32_t sum = add(operands_.codeFrameOffset(subtract(old, depth), size), depth);
      x.displacement = size == 1 ? static_cast<std::int8_t>(sum) : sum;
    }
    x.frameOffset = subtract(x.displacement, depth);
  } else if (size == 1) {
    x.displacement = operands_.codeSmallDisplacement(old);
  } else if (size == 4) {
    isWaitingForTable_ = codeIsTable(static_cast<std::uint32_t>(old) - layout_.imageBase);
    if (isWaitingForTable_) {
      addresses_.push_back(position_ + static_cast<std::uint32_t>(at));
      return;
    }
    x.displacement = operands_.codeNumber(old, OperandCoder::Kind::kDisplacement);
    if (layout_.isAddress(static_cast<std::uint32_t>(x.displacement)))
      addresses_.push_back(position_ + static_cast<std::uint32_t>(at));
  }
  write(at, size, x.displacement);
}

void X86InstructionCoder::codeImmediate() {
  CodeInstruction& x = state_.current;
  const int at = x.immediateOffset(), size = x.immediateSize;
  if (isRelative(x.opcode) && (size == 1 || size == 4)) {
    codeTarget();
    return;
  }
  std::int32_t value = read(at, size);
  if (size == 1) {
    value = operands_.codeSmallImmediate(value);
  } else if (size == 2) {
    int expected = -1;
    if (isReturn(x.opcode) && state_.function != X86InstructionState::kNoFunction) {
      expected = std::max(state_.functions[state_.function].popped, -1);
    }
    value = operands_.codeWord(value, expected);
  } else if (size == 4 && codeIsFunction(static_cast<std::uint32_t>(value) - layout_.imageBase)) {
    constexpr auto kManner = CallCoder::Manner::kAddress;
    x.holdsFunction = true;
    x.destination = calls_.codeFunction(
        targetAt(static_cast<std::uint32_t>(value) - layout_.imageBase, kManner), kManner);
    referToFunction(x.destination, {position_ + static_cast<std::uint32_t>(at), false});
    addresses_.push_back(position_ + static_cast<std::uint32_t>(at));
    return;
  } else if (size == 4) {
    value = operands_.codeNumber(value, OperandCoder::Kind::kImmediate);
    if (layout_.isAddress(static_cast<std::uint32_t>(value)))
      addresses_.push_back(position_ + static_cast<std::uint32_t>(at));
  } else {
    // Rare instructions have several numbers here.
    const std::uint32_t start = position_;
    for (int i = 0; i < size; ++i) {
      position_ = start + static_cast<std::uint32_t>(at + i);
      write(0, 1,
            static_cast<std::int32_t>(coder_.code(byte_, static_cast<std::uint8_t>(read(0, 1)),
                                                  {.contexts = {0, 1}, .guesses = {}, .sets = {0}})));
    }
    position_ = start;
    x.immediate = read(at, std::min(size, 4));
    list(Kind::kInstruction);
    return;
  }
  x.immediate = value;
  write(at, size, value);
  list(Kind::kInstruction);
}

CallCoder::Target X86InstructionCoder::targetAt(std::uint32_t address, CallCoder::Manner manner) const {
  using Use = FunctionTable::Use;
  if (!facts_) return {.address = address};
  const bool isImport =
      address <= image_.size() - 2 && image_[address] == 0xFF && image_[address + 1] == kAbsolute;
  const Use use = manner == CallCoder::Manner::kAddress ? Use::kAddress : Use::kCall;
  return {.address = address,
          .startsLater = address > position_ && facts_->listing.functions.contains(address),
          .use = isImport ? Use::kImport : use};
}

bool X86InstructionCoder::codeIsTable(std::uint32_t address) {
  const CodeInstruction &x = state_.current, &a = state_.last(1);
  const bool isJump = x.isIndirectJump() && x.sib >= 0;
  if (coder_.isDryRun() || (!isJump && !loadsByte(x))) return false;
  bool isTable = false;
  if (facts_) {
    const auto table = facts_->listing.tables.find(address);
    const bool isWaitedFor = std::any_of(tablesSomewhere_.begin(), tablesSomewhere_.end(),
                                         [&](const Table& t) { return t.address == address; });
    isTable = table != facts_->listing.tables.end() && table->second.isAtEnd && address > position_ &&
              !isWaitedFor && (isJump || lastCompared_ >= 0);
  }
  const uint64_t form = hashOf({x.opcode, static_cast<uint64_t>(x.modRm), static_cast<uint64_t>(x.sib)});
  return coder_.code(isTable_, isTable,
                     {.contexts = {form, hashOf({x.opcode, a.form})}, .guesses = {}, .sets = {isJump}});
}

bool X86InstructionCoder::codeIsFunction(std::uint32_t address) {
  if (coder_.isDryRun()) return false;
  const CodeInstruction &x = state_.current, &a = state_.last(1), &b = state_.last(2);
  const uint64_t form = hashOf({x.opcode, static_cast<uint64_t>(x.modRm)});
  return coder_.code(isFunction_, facts_ && facts_->listing.functions.contains(address),
                     {.contexts = {hashOf({form, a.full}), hashOf({form, a.form}),
                                   hashOf({form, a.full, b.full}), hashOf({form, a.form, b.form}), form,
                                   hashOf({form, state_.lastCalls[0], atMost(state_.sinceCall, 8)}),
                                   hashOf({form, state_.functionStart})},
                      .guesses = {},
                      .sets = {x.opcode & 0xFFu}});
}

void X86InstructionCoder::resolveBranches() {
  const auto ordinal = static_cast<std::uint32_t>(state_.history.size());
  const auto current = state_.labels.advance(ordinal, position_);
  if (state_.lastJump == current) state_.lastJump = position_;
  if (lastCondition_ == current) lastCondition_ = position_;
  forwardBranches_.resolve(current, position_, image_);
}

void X86InstructionCoder::codeTarget() {
  CodeInstruction& x = state_.current;
  const int at = x.immediateOffset(), size = x.immediateSize;
  const std::uint32_t next = position_ + static_cast<std::uint32_t>(x.length());
  x.immediate = read(at, size);
  list(Kind::kInstruction);

  const std::int32_t distance = x.immediate;
  x.immediate = 0;  // the decompressor does not know it yet, or even later if it is a call
  const std::uint32_t target = next + static_cast<std::uint32_t>(distance);
  if (x.opcode == 0xE9) {
    const bool isFar = target < state_.functionStart || target > position_ + kFarthestJump;
    const CodeInstruction& a = state_.last(1);
    x.isTailCall = coder_.code(isTailCall_, isFar,
                               {.contexts = {a.form, hashOf({a.full, state_.labels.size()})},
                                .guesses = {},
                                .sets = {atMost(state_.labels.size(), 15)}});
  }
  if (isCall(x.opcode) || x.isTailCall) {
    const auto manner = x.isTailCall ? CallCoder::Manner::kTailCall : CallCoder::Manner::kCall;
    x.destination = calls_.codeFunction(targetAt(target, manner), manner);
    referToFunction(x.destination, {position_ + static_cast<std::uint32_t>(at), true});
    return;
  }
  if ((size == 1 || size == 4) && countsInstructions()) {
    // Count in instructions in either direction. A target inside an
    // instruction or outside the known code uses an explicit byte distance.
    auto count = distance;
    if (facts_ && distance > 0) {
      count = target < section_.rawDataEnd ? ForwardBranches::instructionCount(facts_->listing, next, target)
                                           : ForwardBranches::kByteDistance;
    } else if (facts_ && distance < 0) {
      const auto steps = state_.stepsBack(target);
      count = steps == 0 || (size == 1 && steps > 128) ? ForwardBranches::kByteDistance
                                                       : -static_cast<std::int32_t>(steps);
    }
    x.immediate = jumps_.codeDistance(count, size, next);
    if (x.immediate == ForwardBranches::kByteDistance) {
      std::uint32_t raw = 0;
      for (int i = size - 1; i >= 0; --i) {
        const auto byte = (static_cast<std::uint32_t>(distance) >> (8 * i)) & 255u;
        raw = raw * 256 +
              coder_.code(literal_, byte,
                          {.contexts = {static_cast<std::uint64_t>(i)}, .guesses = {}, .sets = {0}});
      }
      x.immediate = static_cast<std::int32_t>(raw);
    } else if (x.immediate < 0) {
      x.destination = state_.previousTarget(0u - static_cast<std::uint32_t>(x.immediate));
      write(at, size, static_cast<std::int32_t>(x.destination - next));
      return;
    } else if (x.immediate > 0) {
      x.destination = state_.labels.nextInstruction() + static_cast<std::uint32_t>(x.immediate);
      forwardBranches_.remember(x.destination, next, static_cast<unsigned>(size));
      return;
    }
  } else {
    x.immediate = jumps_.codeDistance(distance, size, next);
  }
  x.destination = next + static_cast<std::uint32_t>(x.immediate);
  write(at, size, x.immediate);
}

int X86InstructionCoder::codePopped() {
  CodeInstruction& x = state_.current;
  if (coder_.isDryRun()) return 0;
  if (x.isIndirectCall()) {
    const uint64_t operand = hashOf({static_cast<uint64_t>(x.displacement), static_cast<uint64_t>(x.modRm)});
    x.destination = static_cast<std::uint32_t>(operand >> 40) | 0x80000000;
    return calls_.codePopped(facts_ ? facts_->stack.popped(position_) : 0, operand | 2);
  }
  if (!isCall(x.opcode)) return 0;
  const bool isKnown = x.destination != X86InstructionState::kNoFunction;
  if (isKnown && state_.functions[x.destination].popped != FunctionTable::kUnknown)
    return state_.functions[x.destination].popped;
  int popped = 0;
  if (facts_)
    popped = facts_->stack.popped(position_ + static_cast<std::uint32_t>(x.length()) +
                                  static_cast<std::uint32_t>(read(x.immediateOffset(), 4)));
  popped = calls_.codePopped(popped,
                             isKnown && state_.functions[x.destination].use == FunctionTable::Use::kImport);
  if (isKnown) state_.functions[x.destination].popped = popped;
  return popped;
}

void X86InstructionCoder::noteTables() {
  const CodeInstruction& x = state_.current;
  const std::uint32_t reference = position_ + static_cast<std::uint32_t>(x.displacementOffset());
  const std::uint32_t address = static_cast<std::uint32_t>(x.displacement) - layout_.imageBase;
  const bool isJump = x.isIndirectJump() && x.sib >= 0;
  const bool loads = loadsByte(x) && lastCompared_ >= 0;
  if (x.displacementSize == 4 && (isJump || loads)) {
    const Table table{.hasBytes = !isJump,
                      .expectedSize = static_cast<std::uint32_t>(lastCompared_ + 1),
                      .defaultCase = lastCondition_,
                      .reference = reference,
                      .address = readLe32(image_, reference) - layout_.imageBase};
    if (isWaitingForTable_) {
      tablesSomewhere_.push_back(table);
    } else if (address > position_ && address < section_.rawDataEnd &&
               (isJump || address - position_ < kFarthestTable)) {
      tables_[address] = table;
    }
  }
  isWaitingForTable_ = false;
  if (isConditionalJump(x.opcode)) lastCondition_ = x.destination;
  const bool isComparison =
      x.opcode == 0x3C || x.opcode == 0x3D || (x.opcode >= 0x80 && x.opcode < 0x84 && x.reg() == 7);
  if (isComparison)
    lastCompared_ = x.immediateSize == 1 ? x.immediate & 0xFF : std::clamp(x.immediate, -1, 0xFFFF);
}

std::uint32_t X86InstructionCoder::measureTable() const {
  if (facts_) {
    const auto table = facts_->listing.tables.find(position_);
    return table == facts_->listing.tables.end() ? 0 : table->second.size;
  }
  std::uint32_t end = section_.rawDataEnd;
  if (!tables_.empty()) end = std::min(end, tables_.begin()->first);
  std::uint32_t size = 0;
  for (std::uint32_t at = position_; end - at >= 4 && size < kLargestTable; at += 4, ++size) {
    const std::uint32_t target = readLe32(image_, at) - layout_.imageBase;
    if (target < state_.functionStart || target >= section_.rawDataEnd ||
        target - state_.functionStart > kLargestCase)
      break;
  }
  return size;
}

void X86InstructionCoder::findTable() {
  if (coder_.isDryRun()) return;
  constexpr std::size_t kMost = 7;
  std::uint32_t which = 0;
  for (std::size_t i = 0; i < std::min(tablesSomewhere_.size(), kMost); ++i) {
    if (facts_ && tablesSomewhere_[i].address == position_) which = static_cast<std::uint32_t>(i) + 1;
  }
  const uint64_t waiting = atMost(tablesSomewhere_.size(), kMost), alignment = position_ % 4;
  which = coder_.code(whichTable_, which,
                      {.contexts = {hashOf({waiting, alignment}), hashOf({waiting, state_.last(1).form}),
                                    hashOf({alignment, tablesSomewhere_[0].hasBytes, waiting})},
                       .guesses = {},
                       .sets = {waiting}});
  if (which == 0 || which > tablesSomewhere_.size()) return;
  const auto table = tablesSomewhere_.begin() + which - 1;
  fillIn({table->reference, false}, position_);
  tables_[position_] = *table;
  tablesSomewhere_.erase(table);
}

void X86InstructionCoder::codeTable(const Table& table) {
  const bool isAtEnd = state_.isAfterFlowEnd && state_.labels.empty();
  tableCoder_.begin(table.defaultCase);
  if (table.hasBytes) {
    const std::uint32_t size = std::min(table.expectedSize, section_.rawDataEnd - position_);
    list(Kind::kTable);
    if (coder_.isDryRun()) listing_.tables[position_] = {size, isAtEnd};
    for (std::uint32_t i = 0; i < size; ++i, ++position_)
      image_[position_] = tableCoder_.codeIndex(image_[position_]);
  } else {
    const std::uint32_t size = tableCoder_.codeSize(measureTable(), table.expectedSize);
    if (size == 0) return;
    if (size > (section_.rawDataEnd - position_) / 4) fail("invalid PE jump table size");
    list(Kind::kTable);
    if (coder_.isDryRun()) listing_.tables[position_] = {size, isAtEnd};
    for (std::uint32_t i = 0; i < size; ++i, position_ += 4) {
      const std::uint32_t start = layout_.imageBase + state_.functionStart;
      writeLe32(image_, position_, start + tableCoder_.codeCase(readLe32(image_, position_) - start));
      addresses_.push_back(position_);
    }
  }
  state_.isAfterFlowEnd = true;
}

void X86InstructionCoder::codeByte() {
  const std::uint32_t last = position_ > 0 ? image_[position_ - 1] : 0;
  image_[position_] = static_cast<std::uint8_t>(
      coder_.code(byte_, image_[position_], {.contexts = {2, last + 3}, .guesses = {}, .sets = {0}}));
  ++position_;
}

}  // namespace silpack::ooffice
