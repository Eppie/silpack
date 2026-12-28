#include "files/samba/deflate.h"

#include <algorithm>
#include <cstdint>
#include <utility>

#include "core/deflate/deflate.h"

namespace silpack::samba {
namespace {

std::uint32_t checksum(ByteView content) {
  std::uint32_t a = 1, b = 0;
  for (const std::uint8_t byte : content) {
    a = (a + byte) % 65521;
    b = (b + a) % 65521;
  }
  return b << 16 | a;
}

// The wrapper: two bytes that give the level among other things, and a checksum at the end.
constexpr std::uint8_t kWrapper = 0x78;
constexpr std::uint8_t kLowEffortMark = 0x01;
constexpr std::uint8_t kUsualEffortMark = 0x9C;

}  // namespace

Bytes deflate(ByteView content, int level) {
  Bytes packed = rfc1951::encodeStream(content, level);
  packed.insert(packed.begin(), {kWrapper, level == 1 ? kLowEffortMark : kUsualEffortMark});
  const std::uint32_t sum = checksum(content);
  for (int shift = 24; shift >= 0; shift -= 8) packed.push_back(static_cast<std::uint8_t>(sum >> shift));
  return packed;
}

std::optional<DeflateStream> inflate(ByteView input) {
  if (input.size() < 2 || input[0] != kWrapper) return std::nullopt;
  if (input[1] != kLowEffortMark && input[1] != kUsualEffortMark) return std::nullopt;
  auto content = rfc1951::decodePrefix(input.subspan(2));
  if (!content) return std::nullopt;
  const int level = input[1] == kLowEffortMark ? 1 : 6;
  const Bytes packed = deflate(*content, level);
  if (packed.size() > input.size() || !std::equal(packed.begin(), packed.end(), input.begin()))
    return std::nullopt;
  return DeflateStream{std::move(*content), level, packed.size()};
}

}  // namespace silpack::samba
