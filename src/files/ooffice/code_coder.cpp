#include "files/ooffice/code_coder.h"

#include <algorithm>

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

std::int32_t add(std::int32_t a, std::int32_t b) {
  return static_cast<std::int32_t>(static_cast<std::uint32_t>(a) + static_cast<std::uint32_t>(b));
}
std::int32_t subtract(std::int32_t a, std::int32_t b) {
  return static_cast<std::int32_t>(static_cast<std::uint32_t>(a) - static_cast<std::uint32_t>(b));
}

}  // namespace

CodeCoder::CodeCoder(SymbolCoder* symbols, const PeImage& layout, std::span<std::uint8_t> image,
                     const Facts* facts)
    : layout_(layout),
      image_(image),
      facts_(facts),
      coder_(symbols),
      isPadding_({.name = "padding", .bits = 1, .sets = {16}, .tableBits = 12}),
      isTailCall_({.name = "tail call", .bits = 1, .sets = {16}, .tableBits = 12}),
      byte_({.name = "other bytes", .sets = {1}, .tableBits = 14}) {}

void CodeCoder::write(int offset, int size, std::int32_t value) {
  const std::size_t at = position_ + static_cast<std::uint32_t>(offset);
  for (int i = 0; i < size; ++i) {
    image_[at + static_cast<std::size_t>(i)] =
        static_cast<std::uint8_t>(static_cast<std::uint32_t>(value) >> (8 * i));
  }
}

void CodeCoder::codeSection(const PeImage::Section& section) {
  section_ = section;
  position_ = section.start;
  startsFunction_ = true;
  while (position_ < section.end) {
    tables_.erase(tables_.begin(), tables_.lower_bound(position_));
    if (!tables_.empty() && tables_.begin()->first == position_) {
      const Table table = tables_.begin()->second;
      tables_.erase(tables_.begin());
      codeTable(table);
    } else if (section.end - position_ < kMaxLength) {
      codeByte();
    } else {
      if (startsFunction_ || (state_.isAfterFlowEnd && position_ % kAlignment == 0 && state_.labels.empty()))
        startFunction();
      codeInstruction();
    }
  }
}

void CodeCoder::list(Kind kind) {
  if (!coder_.isDryRun()) return;
  CodeListing::Item item{.kind = kind};
  item.instruction = state_.current;
  item.instruction.position = position_;
  item.startsFunction = state_.functionStart == position_ && listing_.functions.contains(position_);
  listing_.items.push_back(item);
}

void CodeCoder::startFunction() {
  const FunctionTable::Id id = calls_.codeStart(position_);
  if (id != CodeState::kNoFunction) {
    FunctionTable::Function& function = state_.functions[id];
    for (const FunctionTable::Reference& reference : function.waiting) fillIn(reference, position_);
    function.waiting = {};
  }
  state_.enterFunction(position_);
  state_.function = id;
  startsFunction_ = false;
  if (coder_.isDryRun()) listing_.functions.insert(position_);
}

void CodeCoder::fillIn(FunctionTable::Reference reference, std::uint32_t address) {
  writeWord(image_, reference.position,
            reference.isDistance ? address - (reference.position + 4) : address + layout_.base);
}

void CodeCoder::referToFunction(FunctionTable::Id id, FunctionTable::Reference reference) {
  if (id == CodeState::kNoFunction) return;
  FunctionTable::Function& function = state_.functions[id];
  if (function.isPlaced) {
    fillIn(reference, function.address);
  } else {
    function.waiting.push_back(reference);
  }
}

void CodeCoder::codeInstruction() {
  state_.beginInstruction(position_);
  codeOpcode();
  CodeInstruction& x = state_.current;
  if (x.prefixes == 0 && (x.opcode == kNop || x.opcode == kBreakpoint) &&
      codePadding(static_cast<std::uint8_t>(x.opcode))) {
    return;
  }

  const int modRmAt = x.prefixes + x.opcodeSize();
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

  if (isReturn(x.opcode) && state_.function != CodeState::kNoFunction) {
    int& known = state_.functions[state_.function].popped;
    if (known == FunctionTable::kUnknown) known = x.immediate & 0xFFFF;
  }
  const int length = x.length();
  startsFunction_ = isImportJump(x);
  state_.endInstruction(popped);
  position_ += static_cast<std::uint32_t>(length);
}

void CodeCoder::codeOpcode() {
  CodeInstruction& x = state_.current;
  std::uint32_t soFar = 0;
  const auto next = [&](int offset) {
    const std::uint8_t byte = opcodes_.codeOpcodeByte(static_cast<std::uint8_t>(read(offset, 1)), soFar);
    write(offset, 1, byte);
    soFar = soFar << 8 | byte;
    return byte;
  };
  std::uint8_t byte = next(0);
  while (x.prefixes < kMaxPrefixes && isPrefix(byte)) {
    (byte == kOperandSizePrefix ? x.has16BitOperands : x.hasOtherPrefix) = true;
    ++x.prefixes;
    byte = next(x.prefixes);
  }
  x.opcode = byte;
  if (byte == kTwoByteEscape) x.opcode = static_cast<std::uint16_t>(kTwoByte + next(x.prefixes + 1));
}

bool CodeCoder::codePadding(std::uint8_t byte) {
  const std::uint32_t length = kAlignment - position_ % kAlignment;
  const auto bytes = image_.subspan(position_, std::min(length, section_.end - position_));
  const bool isPadding = std::all_of(bytes.begin(), bytes.end(), [&](std::uint8_t b) { return b == byte; });
  if (!coder_.code(isPadding_, isPadding,
                   {.contexts = {state_.isAfterFlowEnd, hashOf({length, state_.last(1).opcode})},
                    .guesses = {},
                    .sets = {state_.isAfterFlowEnd}})) {
    return false;
  }
  std::fill(bytes.begin(), bytes.end(), byte);
  list(Kind::kPadding);
  state_.skipPadding(byte);
  startsFunction_ = true;
  state_.isAfterFlowEnd = true;
  position_ += static_cast<std::uint32_t>(bytes.size());
  return true;
}

void CodeCoder::codeDisplacement() {
  CodeInstruction& x = state_.current;
  const int at = x.displacementAt(), size = x.displacementSize;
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
    x.displacement = operands_.codeNumber(old, OperandCoder::Kind::kDisplacement);
    if (layout_.isAddress(static_cast<std::uint32_t>(x.displacement)))
      addresses_.push_back(position_ + static_cast<std::uint32_t>(at));
  }
  write(at, size, x.displacement);
}

void CodeCoder::codeImmediate() {
  CodeInstruction& x = state_.current;
  const int at = x.immediateAt(), size = x.immediateSize;
  if (isRelative(x.opcode) && (size == 1 || size == 4)) {
    codeTarget();
    return;
  }
  std::int32_t value = read(at, size);
  if (size == 1) {
    value = operands_.codeSmallImmediate(value);
  } else if (size == 2) {
    int expected = -1;
    if (isReturn(x.opcode) && state_.function != CodeState::kNoFunction) {
      expected = std::max(state_.functions[state_.function].popped, -1);
    }
    value = operands_.codeWord(value, expected);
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

CallCoder::Target CodeCoder::targetAt(std::uint32_t address) const {
  if (!facts_) return {.address = address};
  const bool isImport =
      address + 2 <= image_.size() && image_[address] == 0xFF && image_[address + 1] == kAbsolute;
  return {.address = address,
          .startsLater = address > position_ && facts_->listing.functions.contains(address),
          .isImport = isImport};
}

void CodeCoder::codeTarget() {
  CodeInstruction& x = state_.current;
  const int at = x.immediateAt(), size = x.immediateSize;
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
    x.destination = calls_.codeFunction(targetAt(target), x.isTailCall);
    referToFunction(x.destination, {position_ + static_cast<std::uint32_t>(at), true});
    return;
  }
  x.immediate = jumps_.codeDistance(distance, size, next);
  x.destination = next + static_cast<std::uint32_t>(x.immediate);
  write(at, size, x.immediate);
}

int CodeCoder::codePopped() {
  CodeInstruction& x = state_.current;
  if (coder_.isDryRun()) return 0;
  if (x.isIndirectCall()) {
    const uint64_t operand = hashOf({static_cast<uint64_t>(x.displacement), static_cast<uint64_t>(x.modRm)});
    x.destination = static_cast<std::uint32_t>(operand >> 40) | 0x80000000;
    return calls_.codePopped(facts_ ? facts_->stack.popped(position_) : 0, operand | 2);
  }
  if (!isCall(x.opcode)) return 0;
  const bool isKnown = x.destination != CodeState::kNoFunction;
  if (isKnown && state_.functions[x.destination].popped != FunctionTable::kUnknown)
    return state_.functions[x.destination].popped;
  int popped = 0;
  if (facts_)
    popped = facts_->stack.popped(position_ + static_cast<std::uint32_t>(x.length()) +
                                  static_cast<std::uint32_t>(read(x.immediateAt(), 4)));
  popped = calls_.codePopped(popped, isKnown && state_.functions[x.destination].isImport);
  if (isKnown) state_.functions[x.destination].popped = popped;
  return popped;
}

void CodeCoder::noteTables() {
  const CodeInstruction& x = state_.current;
  const std::uint32_t address = static_cast<std::uint32_t>(x.displacement) - layout_.base;
  const bool mayBeTable = x.displacementSize == 4 && address > position_ && address < section_.end;
  if (mayBeTable && x.isIndirectJump() && x.sib >= 0) {
    tables_[address] = {.hasBytes = false, .expectedSize = static_cast<std::uint32_t>(lastCompared_ + 1)};
  } else if (mayBeTable && (x.opcode == 0x8A || x.opcode == 0x1B6) && lastCompared_ >= 0 &&
             address - position_ < kFarthestTable) {
    tables_[address] = {.hasBytes = true, .expectedSize = static_cast<std::uint32_t>(lastCompared_ + 1)};
  }
  const bool isComparison =
      x.opcode == 0x3C || x.opcode == 0x3D || (x.opcode >= 0x80 && x.opcode < 0x84 && x.reg() == 7);
  if (isComparison)
    lastCompared_ = x.immediateSize == 1 ? x.immediate & 0xFF : std::clamp(x.immediate, -1, 0xFFFF);
}

std::uint32_t CodeCoder::measureTable() const {
  std::uint32_t end = section_.end;
  if (!tables_.empty()) end = std::min(end, tables_.begin()->first);
  std::uint32_t size = 0;
  for (std::uint32_t at = position_; at + 4 <= end && size < kLargestTable; at += 4, ++size) {
    const std::uint32_t target = readWord(image_, at) - layout_.base;
    if (target < state_.functionStart || target >= section_.end ||
        target - state_.functionStart > kLargestCase)
      break;
  }
  return size;
}

void CodeCoder::codeTable(const Table& table) {
  tableCoder_.begin();
  if (table.hasBytes) {
    const std::uint32_t size = std::min(table.expectedSize, section_.end - position_);
    list(Kind::kTable);
    for (std::uint32_t i = 0; i < size; ++i, ++position_)
      image_[position_] = tableCoder_.codeIndex(image_[position_]);
  } else {
    const std::uint32_t size = tableCoder_.codeSize(measureTable(), table.expectedSize);
    if (size == 0) return;
    list(Kind::kTable);
    if (coder_.isDryRun()) listing_.tables[position_] = size;
    for (std::uint32_t i = 0; i < size; ++i, position_ += 4) {
      const std::uint32_t start = layout_.base + state_.functionStart;
      writeWord(image_, position_,
                start + tableCoder_.codeCase(readWord(image_, position_) - start, state_.functionStart));
      addresses_.push_back(position_);
    }
  }
  state_.isAfterFlowEnd = true;
}

void CodeCoder::codeByte() {
  const std::uint32_t last = position_ > 0 ? image_[position_ - 1] : 0;
  image_[position_] = static_cast<std::uint8_t>(
      coder_.code(byte_, image_[position_], {.contexts = {2, last + 3}, .guesses = {}, .sets = {0}}));
  ++position_;
}

}  // namespace silpack::ooffice
