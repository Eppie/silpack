#include "files/samba/zlib_stream.h"

#include <algorithm>
#include <cstdint>
#include <utility>

#include "core/deflate/deflate.h"

namespace silpack::samba {
namespace {

std::uint32_t adler32(ByteView content) {
  std::uint32_t a = 1, b = 0;
  for (const std::uint8_t byte : content) {
    a = (a + byte) % 65521;
    b = (b + a) % 65521;
  }
  return b << 16 | a;
}

// The wrapper: two bytes that give the level among other things, and a checksum at the end.
constexpr std::uint8_t kZlibCmf = 0x78;
constexpr std::uint8_t kZlibFlgLevel1 = 0x01;
constexpr std::uint8_t kZlibFlgLevel6 = 0x9C;

}  // namespace

Bytes encodeZlibStream(ByteView content, int level) {
  Bytes packed = rfc1951::encodeStream(content, level);
  packed.insert(packed.begin(), {kZlibCmf, level == 1 ? kZlibFlgLevel1 : kZlibFlgLevel6});
  const std::uint32_t sum = adler32(content);
  for (int shift = 24; shift >= 0; shift -= 8) packed.push_back(static_cast<std::uint8_t>(sum >> shift));
  return packed;
}

std::optional<ZlibStream> decodeZlibPrefix(ByteView input) {
  if (input.size() < 2 || input[0] != kZlibCmf) return std::nullopt;
  if (input[1] != kZlibFlgLevel1 && input[1] != kZlibFlgLevel6) return std::nullopt;
  auto content = rfc1951::decodePrefix(input.subspan(2));
  if (!content) return std::nullopt;
  const int level = input[1] == kZlibFlgLevel1 ? 1 : 6;
  const Bytes packed = encodeZlibStream(*content, level);
  if (packed.size() > input.size() || !std::equal(packed.begin(), packed.end(), input.begin()))
    return std::nullopt;
  return ZlibStream{std::move(*content), level, packed.size()};
}

}  // namespace silpack::samba
