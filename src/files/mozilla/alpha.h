#pragma once

#include <cstdint>

// The instruction set of Alpha processors. Every instruction is a word of 4 bytes. The operation
// is in the upper 6 bits, and usually followed by two registers.
namespace silpack::mozilla {

enum AlphaOpcode : std::uint32_t {
  kLoadAddress = 0x08,      // adds a constant to a register
  kLoadAddressHigh = 0x09,  // the same for the upper half
  kFirstInteger = 0x10,
  kLastInteger = 0x13,
  kFirstFloat = 0x14,
  kLastFloat = 0x17,
  kJump = 0x1A,
  kLoadLong = 0x28,
  kLoadQuad = 0x29,
  kStoreLong = 0x2C,
  kStoreQuad = 0x2D,
  kFirstBranch = 0x30,
  kBranch = 0x30,
  kBranchToSubroutine = 0x34,
};

// What compilers use the registers for.
enum Register : std::uint32_t {
  kFirstArgument = 16,
  kLastArgument = 21,
  kReturnAddress = 26,
  kProcedureValue = 27,
  kGlobalPointer = 29,
  kStackPointer = 30,
  kZero = 31,
};

// Two instructions that do nothing, and fill up the space before a label.
constexpr std::uint32_t kNoOperation1 = 0x2FFE0000;
constexpr std::uint32_t kNoOperation2 = 0x47FF041F;

// The kind of jump that calls a function.
constexpr std::uint32_t kCall = 1;

constexpr bool isInteger(std::uint32_t operation) {
  return operation >= kFirstInteger && operation <= kLastInteger;
}
constexpr bool isFloat(std::uint32_t operation) {
  return operation >= kFirstFloat && operation <= kLastFloat;
}

// For memory operations, code the base before the data register.
constexpr bool baseFirst(std::uint32_t operation) {
  return operation < kFirstBranch && !isInteger(operation) && !isFloat(operation) && operation != kJump;
}

constexpr std::uint32_t field(std::uint32_t word, int low, int bits) {
  return word >> low & ((1u << bits) - 1);
}
constexpr std::uint64_t signExtend(std::uint32_t value, int bits) {
  const std::uint64_t sign = std::uint64_t{1} << (bits - 1);
  return (std::uint64_t{value} ^ sign) - sign;
}

}  // namespace silpack::mozilla
