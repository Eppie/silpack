#include "files/samba/frame_coder.h"

#include <algorithm>
#include <stdexcept>

#include "core/hash.h"

namespace silpack::samba {
namespace {

/// All shades of gray in the order of the hash table that ppmtogif used.
constexpr std::array<std::uint8_t, 256> kShadesInOrder = [] {
  const auto hash = [](std::uint32_t shade) { return shade * (33023 + 30013 + 27011) % 20023; };
  std::array<std::uint8_t, 256> shades{};
  for (std::size_t i = 0; i < shades.size(); ++i) shades[i] = static_cast<std::uint8_t>(i);
  std::ranges::sort(shades, {}, hash);
  return shades;
}();

}  // namespace

void FrameCoder::code(Bytes& frame) {
  constexpr std::size_t kStart = 13;  // bytes before the palette
  constexpr std::size_t kFlags = 10;
  frame.resize(sizes_.codeBounded(coder_, frame.size(), coder_.limit()));
  const std::span<std::uint8_t> bytes(frame);
  if (bytes.size() < kStart) throw std::runtime_error("short Samba GIF header");
  codeBytes(bytes.first(kStart), 0);
  const std::size_t colors = bytes[kFlags] & 0x80 ? std::size_t{2} << (bytes[kFlags] & 7) : 0;
  const std::span<std::uint8_t> rest = bytes.subspan(kStart);
  const std::size_t palette = colors * 3;
  if (palette > rest.size()) throw std::runtime_error("short Samba GIF palette");
  codePalette(rest.first(palette));
  codeBytes(rest.subspan(palette), 1);
}

void FrameCoder::codeBytes(std::span<std::uint8_t> bytes, std::uint64_t part) {
  std::uint8_t last = 0;
  for (std::size_t i = 0; i < bytes.size(); ++i) {
    std::uint8_t& before = lastBytes_[part][i % 256];
    bytes[i] = static_cast<std::uint8_t>(coder_.code(
        bytes_, bytes[i], {hashOf({part, i}), hashOf({part, i, before}), hashOf({part, i, last})}));
    last = before = bytes[i];
  }
}

void FrameCoder::codePalette(std::span<std::uint8_t> palette) {
  // The leading shades that are in the usual order.
  std::array<bool, 256> isUsed{};
  std::size_t shades = 0;
  for (std::size_t next = 0; next < kShadesInOrder.size() && shades * 3 < palette.size(); ++next) {
    const std::uint8_t shade = kShadesInOrder[next];
    const auto color = palette.subspan(shades * 3, 3);
    if (color[0] != shade || color[1] != shade || color[2] != shade) continue;
    isUsed[shade] = true;
    ++shades;
  }

  shades = 0;
  std::array<bool, 256> isKnownUsed{};
  std::size_t recent = 0;  // a bit for each of the last shades
  std::size_t known = 0;   // how many of the shades so far were used
  for (std::size_t i = 0; i < kShadesInOrder.size() && !palette.empty(); ++i) {
    const std::uint8_t shade = kShadesInOrder[i];
    const std::uint64_t before = wasUsed_[shade];
    const auto isNearUsed = [&](int distance) {
      return isKnownUsed[static_cast<std::uint8_t>(shade + distance)];
    };
    const std::uint64_t near = isNearUsed(2) * 4u + isNearUsed(4) * 2u + isNearUsed(6);
    const std::uint64_t density = known * 8 / (i + 1);
    const bool used = coder_.code(isUsed_, isUsed[shade],
                                  {hashOf({before & 3, near}), hashOf({before & 15, density}),
                                   hashOf({shade}), hashOf({recent & 255, 1}), hashOf({before, near, 2}),
                                   hashOf({density, near, palette.size()})}) != 0;
    isKnownUsed[shade] = used;
    if (used && shades * 3 < palette.size()) {
      std::ranges::fill(palette.subspan(shades * 3, 3), shade);
      ++shades;
    }
    recent = recent * 2 + used;
    known += used;
    wasUsed_[shade] = static_cast<std::uint8_t>(before * 2 + used);
  }

  lastLeftovers_.resize(std::max(lastLeftovers_.size(), palette.size()));
  std::array<std::uint8_t, 3> last{};
  bool wasSame = true;
  for (std::size_t i = shades * 3; i < palette.size(); ++i) {
    std::uint8_t& before = lastLeftovers_[i];
    palette[i] = static_cast<std::uint8_t>(
        coder_.code(leftovers_, palette[i],
                    {hashOf({before, wasSame}), hashOf({i}), hashOf({last[0], last[1], last[2]}),
                     hashOf({last[0], i % 3})}));
    wasSame = palette[i] == before;
    before = palette[i];
    last = {palette[i], last[0], last[1]};
  }
}

}  // namespace silpack::samba
