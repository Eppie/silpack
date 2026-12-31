#include "core/x86/instruction.h"

#include <algorithm>
#include <array>
#include <initializer_list>

namespace silpack::x86 {
namespace {

// What follows an opcode.
enum Shape : std::uint8_t {
  kNothing = 0,
  kPrefix = 1,
  kModRm = 2,
  kByte = 4,       // an immediate of 1 byte
  kWord = 8,       // of 2 bytes
  kFull = 16,      // of 4 bytes, or 2 with an operand size prefix
  kDistance = 32,  // a distance of 4 bytes
  kAddress = 64,   // a memory address without a ModRM byte
};

using Shapes = std::array<std::uint8_t, 512>;

constexpr Shapes makeShapes() {
  Shapes shapes{};
  const auto set = [&shapes](std::initializer_list<int> opcodes, int shape) {
    for (const int opcode : opcodes)
      shapes[static_cast<std::size_t>(opcode)] = static_cast<std::uint8_t>(shape);
  };
  const auto setRange = [&shapes](int first, int last, int shape) {
    for (int i = first; i <= last; ++i)
      shapes[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(shape);
  };

  // Eight arithmetic operations, each with six kinds of operands.
  for (int operation = 0; operation < 0x40; operation += 8) {
    setRange(operation, operation + 3, kModRm);
    set({operation + 4}, kByte);
    set({operation + 5}, kFull);
  }
  set({0x26, 0x2E, 0x36, 0x3E, 0x64, 0x65, 0x66, 0x67, 0xF0, 0xF2, 0xF3}, kPrefix);
  set({0x62, 0x63}, kModRm);
  set({0x68}, kFull);
  set({0x69}, kModRm | kFull);
  set({0x6A}, kByte);
  set({0x6B}, kModRm | kByte);
  setRange(0x70, 0x7F, kByte);
  set({0x80, 0x82, 0x83}, kModRm | kByte);
  set({0x81}, kModRm | kFull);
  setRange(0x84, 0x8F, kModRm);
  set({0x9A, 0xEA}, kFull | kWord);
  setRange(0xA0, 0xA3, kAddress);
  set({0xA8}, kByte);
  set({0xA9}, kFull);
  setRange(0xB0, 0xB7, kByte);
  setRange(0xB8, 0xBF, kFull);
  set({0xC0, 0xC1, 0xC6}, kModRm | kByte);
  set({0xC2, 0xCA}, kWord);
  set({0xC4, 0xC5}, kModRm);
  set({0xC7}, kModRm | kFull);
  set({0xC8}, kWord | kByte);
  set({0xCD, 0xD4, 0xD5}, kByte);
  setRange(0xD0, 0xD3, kModRm);
  setRange(0xD8, 0xDF, kModRm);
  setRange(0xE0, 0xE7, kByte);
  set({0xE8, 0xE9}, kDistance);
  set({0xEB}, kByte);
  set({0xF6, 0xF7, 0xFE, 0xFF}, kModRm);  // immediateSize() knows about F6 and F7

  setRange(kTwoByte, kTwoByte + 0xFF, kModRm);
  for (const int opcode : {0x05, 0x06, 0x08, 0x09, 0x0B, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x77, 0xA0, 0xA1,
                           0xA2, 0xA8, 0xA9, 0xAA}) {
    set({kTwoByte + opcode}, kNothing);
  }
  setRange(kTwoByte + 0xC8, kTwoByte + 0xCF, kNothing);
  setRange(kTwoByte + 0x80, kTwoByte + 0x8F, kDistance);
  for (const int opcode : {0x70, 0x71, 0x72, 0x73, 0xA4, 0xAC, 0xBA, 0xC2, 0xC4, 0xC5, 0xC6}) {
    set({kTwoByte + opcode}, kModRm | kByte);
  }
  return shapes;
}

constexpr Shapes kShapes = makeShapes();

}  // namespace

bool isPrefix(std::uint8_t byte) { return kShapes[byte] & kPrefix; }
bool hasModRm(std::uint16_t opcode) { return kShapes[opcode] & kModRm; }

bool extendsOpcode(std::uint16_t opcode) {
  return (opcode >= 0x80 && opcode < 0x84) || opcode == 0xC0 || opcode == 0xC1 || opcode == 0xC6 ||
         opcode == 0xC7 || (opcode >= 0xD0 && opcode < 0xD4) || (opcode >= 0xD8 && opcode < 0xE0) ||
         opcode == 0xF6 || opcode == 0xF7 || opcode == 0xFE || opcode == 0xFF || opcode == kTwoByte + 0xBA;
}

int displacementSize(std::uint16_t opcode, int modRm, int sib) {
  if (kShapes[opcode] & kAddress) return 4;
  if (!isInMemory(modRm)) return 0;
  if (modOf(modRm) == 1) return 1;
  if (modOf(modRm) == 2) return 4;
  // Without a displacement, ebp as the base means an address without a base.
  const int base = hasSib(modRm) ? rmOf(sib) : rmOf(modRm);
  return base == kEbp ? 4 : 0;
}

int immediateSize(std::uint16_t opcode, int modRm, bool has16BitOperands) {
  const int full = has16BitOperands ? 2 : 4;
  if (opcode == 0xF6) return regOf(modRm) < 2 ? 1 : 0;
  if (opcode == 0xF7) return regOf(modRm) < 2 ? full : 0;
  const std::uint8_t shape = kShapes[opcode];
  return (shape & kByte ? 1 : 0) + (shape & kWord ? 2 : 0) + (shape & kFull ? full : 0) +
         (shape & kDistance ? 4 : 0);
}

std::int32_t readSigned(ByteView bytes, std::size_t at, int size) {
  if (size == 0) return 0;
  const int used = std::min(size, 4);
  std::uint32_t value = 0;
  for (int i = 0; i < used; ++i) value |= std::uint32_t{bytes[at + static_cast<std::size_t>(i)]} << (8 * i);
  const int unusedBits = 32 - 8 * used;
  return static_cast<std::int32_t>(value << unusedBits) >> unusedBits;
}

Instruction decode(ByteView code, std::uint32_t position) {
  Instruction x;
  x.position = position;
  std::size_t at = position;
  while (x.prefixCount < kMaxPrefixes && isPrefix(code[at])) {
    (code[at] == kOperandSizePrefix ? x.has16BitOperands : x.hasOtherPrefix) = true;
    ++x.prefixCount;
    ++at;
  }
  x.opcode = code[at++];
  if (x.opcode == kTwoByteEscape) x.opcode = static_cast<std::uint16_t>(kTwoByte + code[at++]);
  if (hasModRm(x.opcode)) {
    x.modRm = code[at++];
    if (hasSib(x.modRm)) x.sib = code[at++];
  }
  x.displacementSize = displacementSize(x.opcode, x.modRm, x.sib);
  x.displacement = readSigned(code, at, x.displacementSize);
  at += static_cast<std::size_t>(x.displacementSize);
  x.immediateSize = immediateSize(x.opcode, x.modRm, x.has16BitOperands);
  x.immediate = readSigned(code, at, x.immediateSize);
  return x;
}

}  // namespace silpack::x86
