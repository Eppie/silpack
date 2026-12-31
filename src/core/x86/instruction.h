#pragma once

#include <cstdint>

#include "core/bytes.h"

// The layout of 32-bit x86 instructions: which fields follow an opcode, and how long they
// are. That is all it takes to tell where one instruction ends and the next one starts.
//
//   prefixes, opcode (1 byte, or 0F and another), ModRM, SIB, displacement, immediate
namespace silpack::x86 {

/// The names of the registers by number.
enum Register : std::uint8_t { kEax, kEcx, kEdx, kEbx, kEsp, kEbp, kEsi, kEdi };
inline constexpr int kRegisters = 8;

inline constexpr std::uint8_t kTwoByteEscape = 0x0F;
/// Opcodes of two bytes, 0F and x, are numbered kTwoByte + x.
inline constexpr std::uint16_t kTwoByte = 0x100;
inline constexpr std::uint8_t kOperandSizePrefix = 0x66;

/// No instruction is longer than this.
inline constexpr std::uint32_t kMaxLength = 16;
/// After this many prefixes, the next byte counts as an opcode whatever it is.
inline constexpr int kMaxPrefixes = 4;

bool isPrefix(std::uint8_t byte);
bool hasModRm(std::uint16_t opcode);

// The parts of a ModRM byte. `mod` is 3 if the operand is a register, and says how long the
// displacement is if it is in memory.
inline int modOf(int modRm) { return modRm >> 6; }
inline int regOf(int modRm) { return modRm >> 3 & 7; }
inline int rmOf(int modRm) { return modRm & 7; }
inline bool isInMemory(int modRm) { return modRm >= 0 && modOf(modRm) != 3; }
inline bool hasSib(int modRm) { return isInMemory(modRm) && rmOf(modRm) == kEsp; }

/// Whether the `reg` part of the ModRM byte selects an operation instead of a register.
bool extendsOpcode(std::uint16_t opcode);

/// In bytes. `modRm` and `sib` are -1 if the instruction has none.
int displacementSize(std::uint16_t opcode, int modRm, int sib);
/// In bytes, including the distance of a relative jump.
int immediateSize(std::uint16_t opcode, int modRm, bool has16BitOperands);

inline bool isCall(std::uint16_t opcode) { return opcode == 0xE8; }
inline bool isJump(std::uint16_t opcode) { return opcode == 0xE9 || opcode == 0xEB; }
inline bool isConditionalJump(std::uint16_t opcode) {
  return (opcode >= 0x70 && opcode < 0x80) || (opcode >= 0x180 && opcode < 0x190) ||
         (opcode >= 0xE0 && opcode < 0xE4);
}
/// Whether the immediate is a distance from the end of the instruction.
inline bool isRelative(std::uint16_t opcode) {
  return isCall(opcode) || isJump(opcode) || isConditionalJump(opcode);
}
inline bool isReturn(std::uint16_t opcode) { return opcode == 0xC2 || opcode == 0xC3; }

struct Instruction {
  std::uint32_t position = 0;
  std::uint8_t prefixCount = 0;  // how many
  bool has16BitOperands = false;
  bool hasOtherPrefix = false;
  std::uint16_t opcode = 0;
  int modRm = -1;
  int sib = -1;
  int displacementSize = 0;
  int immediateSize = 0;
  std::int32_t displacement = 0;
  std::int32_t immediate = 0;

  int opcodeSize() const { return opcode >= kTwoByte ? 2 : 1; }
  /// Where the fields are, relative to the start of the instruction.
  int displacementOffset() const { return prefixCount + opcodeSize() + (modRm >= 0) + (sib >= 0); }
  int immediateOffset() const { return displacementOffset() + displacementSize; }
  int length() const { return immediateOffset() + immediateSize; }

  int mod() const { return modOf(modRm); }
  int reg() const { return regOf(modRm); }
  int rm() const { return rmOf(modRm); }

  bool isIndirectCall() const { return opcode == 0xFF && reg() == 2; }
  bool isIndirectJump() const { return opcode == 0xFF && reg() == 4; }
  /// Whether the next instruction can only be reached from elsewhere.
  bool endsFallthrough() const { return isJump(opcode) || isReturn(opcode) || isIndirectJump(); }
  /// Where a relative jump or call goes.
  std::uint32_t target() const {
    return position + static_cast<std::uint32_t>(length()) + static_cast<std::uint32_t>(immediate);
  }
};

/// Reads the `size` bytes at `at` as a signed little-endian number. `size` is 0 to 4, or 6 for
/// a far pointer, of which only the first 4 bytes count.
std::int32_t readSigned(ByteView bytes, std::size_t at, int size);

/// There must be at least kMaxLength bytes from `position` on. Any bytes make up some
/// instruction, whether it is valid or not.
Instruction decode(ByteView code, std::uint32_t position);

}  // namespace silpack::x86
