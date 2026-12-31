#pragma once

#include <cstddef>
#include <cstdint>

#include "core/bytes.h"

namespace silpack {

// Callers check that the entire field (up to eight bytes) lies within the input.
constexpr std::uint64_t readLittleEndian(ByteView bytes, std::size_t offset, std::size_t size) {
  std::uint64_t value = 0;
  while (size-- > 0) value = value << 8 | bytes[offset + size];
  return value;
}

// Both results are unsigned 32-bit values so callers can shift a half-word left by 16.
constexpr std::uint32_t readLe16(ByteView bytes, std::size_t offset) {
  return static_cast<std::uint32_t>(readLittleEndian(bytes, offset, 2));
}

constexpr std::uint32_t readLe32(ByteView bytes, std::size_t offset) {
  return static_cast<std::uint32_t>(readLittleEndian(bytes, offset, 4));
}

// Overwrite the checked field with the low bytes of value.
constexpr void writeLittleEndian(std::span<std::uint8_t> bytes, std::size_t offset, std::size_t size,
                                 std::uint64_t value) {
  for (; size > 0; --size, value >>= 8) bytes[offset++] = static_cast<std::uint8_t>(value);
}

constexpr void writeLe32(std::span<std::uint8_t> bytes, std::size_t offset, std::uint32_t value) {
  writeLittleEndian(bytes, offset, 4, value);
}

}  // namespace silpack
