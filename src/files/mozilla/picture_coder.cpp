#include "files/mozilla/picture_coder.h"

#include <algorithm>
#include <bit>
#include <cstdlib>
#include <optional>

#include "core/hash.h"

namespace silpack::mozilla {
namespace {

using std::uint32_t;
using std::uint64_t;

constexpr uint32_t kOutside = 0xFFFFFFFE;  // the color of everything around a picture

constexpr std::size_t kContexts = 22;
constexpr std::size_t kNeighborHints = 6;

uint32_t distance(uint64_t a, uint64_t b) {
  if (a == b) return 0;
  if (a > 0xFFFFFF || b > 0xFFFFFF) return 12;
  const auto component = [](uint64_t color, int shift) { return static_cast<int>((color >> shift) & 255); };
  int sum = 0;
  for (const int shift : {0, 8, 16}) sum += std::abs(component(a, shift) - component(b, shift));
  return static_cast<uint32_t>(std::bit_width(static_cast<uint32_t>(sum)));
}

// Continue a gradient, but stay between the two nearest colors. Do this separately
// in each channel unless one of the colors stands for the background.
uint64_t gradient(uint64_t w, uint64_t n, uint64_t nw) {
  if (w > 0xFFFFFF || n > 0xFFFFFF || nw > 0xFFFFFF) return w == nw ? n : w;
  uint64_t value = 0;
  for (const int shift : {0, 8, 16}) {
    const int left = (w >> shift) & 255;
    const int top = (n >> shift) & 255;
    const int corner = (nw >> shift) & 255;
    const int result = std::clamp(left + top - corner, std::min(left, top), std::max(left, top));
    value |= static_cast<uint64_t>(result) << shift;
  }
  return value;
}

}  // namespace

PictureCoder::PictureCoder(SymbolCoder& coder)
    : coder_(coder),
      model_({.bits = 8,
              .contexts = kContexts,
              .hints = kNeighborHints + 1 + kMemories,
              .aspects = {256, 64, 256, 128},
              .tableBits = 19,
              .forecasts = 1}) {}

void PictureCoder::code(GifFrame& frame) {
  const std::size_t width = frame.width;
  frame.pixels.resize(width * frame.height);
  std::unordered_map<uint32_t, uint32_t> numberOf;  // by color
  for (std::size_t i = frame.palette.size(); i-- > 0;) numberOf[frame.palette[i]] = static_cast<uint32_t>(i);
  uint64_t palette = 0;
  for (const uint32_t color : frame.palette) palette = hashOf({palette, color});

  std::array<uint32_t, 256> frequency{};
  std::array<std::size_t, 256> last{};
  Colors colors(width * frame.height);
  const Colors& before = latest_[{width, frame.height}];
  std::size_t agreed = 0;  // for how many pixels it has been the same as the previous picture of this size
  for (std::size_t y = 0; y < frame.height; ++y) {
    for (std::size_t x = 0; x < width; ++x) {
      const auto at = [&](std::ptrdiff_t dx, std::size_t up) -> uint64_t {
        const std::ptrdiff_t column = static_cast<std::ptrdiff_t>(x) + dx;
        if (up > y || column < 0 || column >= static_cast<std::ptrdiff_t>(width)) return kOutside;
        return colors[(y - up) * width + static_cast<std::size_t>(column)];
      };
      const auto old = [&](std::ptrdiff_t dx, std::ptrdiff_t dy) -> uint64_t {
        const std::ptrdiff_t column = static_cast<std::ptrdiff_t>(x) + dx;
        const std::ptrdiff_t row = static_cast<std::ptrdiff_t>(y) + dy;
        if (before.empty() || column < 0 || row < 0 || column >= static_cast<std::ptrdiff_t>(width) ||
            row >= static_cast<std::ptrdiff_t>(frame.height))
          return kOutside;
        return before[static_cast<std::size_t>(row) * width + static_cast<std::size_t>(column)];
      };
      const uint64_t w = at(-1, 0), n = at(0, 1), nw = at(-1, 1), ne = at(1, 1), ww = at(-2, 0),
                     nn = at(0, 2);
      const uint64_t nne = at(1, 2), nnw = at(-1, 2), nee = at(2, 1), nww = at(-2, 1), www = at(-3, 0),
                     nnn = at(0, 3);
      const uint64_t close = hashOf({w, n, nw, ne});
      const uint64_t wide = hashOf({close, ww, nn});
      const uint64_t wider = hashOf({wide, nne, nnw, nee, nww});

      std::array<std::optional<uint64_t>, kContexts> contexts;
      std::size_t count = 0;
      const auto add = [&](std::initializer_list<uint64_t> parts) {
        contexts[count++] = hashOf({palette, hashOf(parts)});
      };
      add({0});
      add({w, n});
      add({w});
      add({n});
      add({w, n, nw});
      add({w, n, ne});
      add({close});
      add({wide});
      add({wider});
      add({wider, www, nnn, at(-3, 1), at(3, 1), at(-2, 2), at(2, 2)});
      add({w, ww, www});
      add({n, nn, nnn});
      add({w, ne});
      add({n, nw, nww});
      add({n, ne, nee});
      add({x, n});
      add({y, w});
      add({old(0, 0), w});
      add({old(0, 0), old(1, 0), old(0, 1), w, n});
      add({old(0, 0), old(-1, 0) == w, old(0, -1) == n, old(1, 0)});
      contexts[count++] =
          hashOf({w, n, nw, frame.palette.size()});  // for palettes with the same colors in another order
      contexts[count++] = hashOf({wide, frame.palette.size(), 1});

      std::array<Hint, kNeighborHints + 1 + kMemories> hints;
      const std::size_t pattern = std::size_t{w == n} | std::size_t{w == nw} << 1 |
                                  std::size_t{n == nw} << 2 | std::size_t{n == ne} << 3 |
                                  std::size_t{w == ww} << 4 | std::size_t{n == nn} << 5 |
                                  std::size_t{nw == nww} << 6 | std::size_t{ne == nne} << 7;
      const auto numberFor = [&](uint64_t color) -> std::optional<uint32_t> {
        const auto found = numberOf.find(static_cast<uint32_t>(color));
        return found == numberOf.end() ? std::nullopt : std::optional(found->second);
      };
      const std::array<uint64_t, kNeighborHints> neighbors = {w, n, nw, ne, ww, nn};
      for (std::size_t i = 0; i < kNeighborHints; ++i) hints[i] = {numberFor(neighbors[i]), pattern};
      hints[kNeighborHints] = {numberFor(old(0, 0)), std::min<std::size_t>(agreed, 31) * 4 +
                                                         std::size_t{old(-1, 0) == w} * 2 +
                                                         std::size_t{old(0, -1) == n}};
      const std::array<uint64_t, kMemories> surroundings = {
          hashOf({w, n, nw, ne, 0}), hashOf({wide, 1}), hashOf({wider, 2}),
          hashOf(
              {wider, www, nnn, at(-3, 1), at(3, 1), at(-2, 2), at(2, 2), at(-1, 3), at(1, 3), at(-4, 0)})};
      std::size_t longest = 0;
      for (std::size_t i = 0; i < kMemories; ++i) {
        const auto found = memories_[i].find(surroundings[i]);
        if (found == memories_[i].end()) continue;
        hints[kNeighborHints + 1 + i] = {numberFor(found->second.color),
                                         std::min<uint32_t>(found->second.timesRight, 15)};
        longest = (i + 1) * 16 + std::min<uint32_t>(found->second.timesRight, 15);
      }

      const std::size_t paletteBits = static_cast<std::size_t>(std::bit_width(frame.palette.size() - 1));
      const std::array<std::size_t, 4> aspects = {
          pattern, paletteBits * 4 + std::min<std::size_t>(y, 1) * 2 + std::min<std::size_t>(x, 1),
          hashOf({nne == n, nee == ne, www == ww, nnw == nw, nww == ww, nnn == nn,
                  before.empty() ? uint64_t{2} : uint64_t{old(0, 0) == w}}) >>
              56,
          longest};
      const std::size_t place = y * width + x;
      const uint64_t predicted = gradient(w, n, nw);
      const uint64_t previous = old(0, 0);
      const uint64_t contrast = distance(w, n);
      const uint64_t edge = hashOf({contrast, distance(w, nw), distance(n, ne)});
      const auto active = std::clamp<std::size_t>(frame.palette.size(), 1, 256);
      for (uint32_t i = 0; i < active; ++i) {
        const uint64_t color = frame.palette.empty() ? kOutside : frame.palette[i];
        const uint64_t west = distance(color, w), north = distance(color, n);
        const uint64_t corner = distance(color, nw), aboveRight = distance(color, ne);
        const uint64_t grad = distance(color, predicted), oldColor = distance(color, previous);
        const uint64_t uses = static_cast<uint64_t>(std::bit_width(frequency[i]));
        const uint64_t age = last[i] ? static_cast<uint64_t>(std::bit_width(place + 1 - last[i])) : 32;
        const uint64_t near = (w == color) + 2u * (n == color) + 4u * (nw == color) + 8u * (ne == color);
        scores_.score(i, {hashOf({grad}),
                          hashOf({west}),
                          hashOf({north}),
                          hashOf({corner}),
                          hashOf({aboveRight}),
                          hashOf({west, north}),
                          hashOf({west, contrast, north}),
                          hashOf({grad, contrast, uses}),
                          hashOf({distance(ww, color), west}),
                          hashOf({distance(nn, color), north}),
                          hashOf({near, pattern}),
                          hashOf({age, paletteBits}),
                          hashOf({uses, paletteBits}),
                          hashOf({oldColor, std::min<std::size_t>(agreed, 8)}),
                          hashOf({grad, edge}),
                          hashOf({near, oldColor, old(-1, 0) == w, old(0, -1) == n}),
                          hashOf({near, color == GifFrame::kTransparent}),
                          hashOf({uses, age, near}),
                          hashOf({color, w}),
                          hashOf({color, n}),
                          hashOf({palette, color}),
                          hashOf({age, grad, paletteBits}),
                          hashOf({near, contrast}),
                          hashOf({i, paletteBits})});
      }
      const std::array<std::span<const float>, 1> forecasts = {scores_.probabilities(1, active)};
      model_.begin(contexts, hints, aspects, forecasts);
      const auto pixel = static_cast<std::uint8_t>(coder_.codeWith(model_, frame.pixels[place]));
      scores_.learn(pixel);
      ++frequency[pixel];
      last[pixel] = place + 1;
      frame.pixels[place] = pixel;
      const uint32_t color = pixel < frame.palette.size() ? frame.palette[pixel] : kOutside;
      colors[place] = color;
      agreed = color == old(0, 0) ? agreed + 1 : 0;
      for (std::size_t i = 0; i < kMemories; ++i) {
        Memory& memory = memories_[i][surroundings[i]];
        memory.timesRight = memory.color == color ? memory.timesRight + 1 : 0;
        memory.color = color;
      }
    }
  }
  latest_[{width, frame.height}] = std::move(colors);
}

}  // namespace silpack::mozilla
