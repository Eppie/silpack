#include "files/mozilla/deflate.h"

#include <array>

#include "core/deflate/deflate.h"

namespace silpack::mozilla {

std::optional<Inflated> inflate(ByteView deflated) { return rfc1951::decodeBlocks(deflated); }

Bytes deflate(const Inflated& inflated, bool filtered) { return rfc1951::encodeBlocks(inflated, filtered); }

std::uint32_t crc32(ByteView data) {
  static const std::array<std::uint32_t, 256> kTable = [] {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i) {
      std::uint32_t remainder = i;
      for (int bit = 0; bit < 8; ++bit) remainder = remainder >> 1 ^ (remainder & 1 ? 0xEDB88320u : 0u);
      table[i] = remainder;
    }
    return table;
  }();
  std::uint32_t crc = ~0u;
  for (const std::uint8_t byte : data) crc = crc >> 8 ^ kTable[(crc ^ byte) & 0xFF];
  return ~crc;
}

}  // namespace silpack::mozilla
