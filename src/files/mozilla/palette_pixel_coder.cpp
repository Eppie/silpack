#include "files/mozilla/palette_pixel_coder.h"

#include <algorithm>
#include <bit>
#include <cstdlib>
#include <numeric>
#include <optional>

#include "core/hash.h"

namespace silpack::mozilla {
namespace {

using std::uint32_t;
using std::uint64_t;
using std::uint8_t;

constexpr uint32_t kOutside = 0xFFFFFFFE;  // the color of everything around a picture

constexpr std::size_t kContexts = 34;
constexpr std::size_t kNeighborHints = 6;

uint32_t difference(uint64_t a, uint64_t b) {
  const auto component = [](uint64_t color, int shift) { return static_cast<int>((color >> shift) & 255); };
  int sum = 0;
  for (const int shift : {0, 8, 16}) sum += std::abs(component(a, shift) - component(b, shift));
  return static_cast<uint32_t>(sum);
}

[[gnu::noinline]] uint32_t distance(uint64_t a, uint64_t b) {
  if (a == b) return 0;
  if (a > 0xFFFFFF || b > 0xFFFFFF) return 12;
  return static_cast<uint32_t>(std::bit_width(difference(a, b)));
}

// Each pixel scores every entry against the same small set of palette colors.
// Keep a row of distances per color and one more for neighbors outside the picture.
using Distances = std::array<uint8_t, 256>;

[[gnu::noinline]] Array<Distances> paletteDistances(const GifFrame& frame) {
  const auto size = frame.palette.size();
  Array<Distances> rows(size + 1);
  for (std::size_t i = 0; i < size; ++i) {
    for (std::size_t j = 0; j < i; ++j) {
      rows[i][j] = rows[j][i] = static_cast<uint8_t>(distance(frame.palette[i], frame.palette[j]));
    }
    rows[size][i] = static_cast<uint8_t>(distance(kOutside, frame.palette[i]));
  }
  return rows;
}

// Use the same first entry for duplicate colors as the hints do.
[[gnu::noinline]] std::optional<uint32_t> paletteIndex(const HashMap<uint32_t, uint32_t>& numberOf,
                                                       uint64_t color) {
  const auto found = numberOf.find(static_cast<uint32_t>(color));
  return found == numberOf.end() ? std::nullopt : std::optional(found->second);
}

[[gnu::noinline]] uint64_t adjust(uint64_t sourceColor, uint64_t observed, uint64_t prevColor) {
  if (observed > 0xFFFFFF || prevColor > 0xFFFFFF || sourceColor > 0xFFFFFF) return sourceColor;
  uint64_t adjusted = 0;
  for (int shift : {0, 8, 16}) {
    auto channel = [&](uint64_t rgb) { return static_cast<int>((rgb >> shift) & 255); };
    adjusted |= static_cast<uint64_t>(
                    std::clamp(channel(sourceColor) + channel(observed) - channel(prevColor), 0, 255))
                << shift;
  }
  return adjusted;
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

PalettePixelCoder::PalettePixelCoder(SymbolCoder& coder)
    : coder_(coder),
      model_({.bits = 8,
              .contexts = kContexts,
              .hints = kNeighborHints + 3 + kMemories,
              .mixerContextSizes = {256, 64, 256, 128, 4},
              .tableBits = 17,
              .forecasts = 1}) {}

// Put nearby colors next to one another so they often share the first bits of
// their index. Keep all entries, including duplicates, for the original LZW data.
void PalettePixelCoder::code(GifFrame& frame) {
  std::array<uint8_t, 256> order{}, rank{};
  std::iota(order.begin(), order.end(), uint8_t{0});
  const auto original = frame.palette;
  for (std::size_t i = 1; i < original.size(); ++i) {
    const auto previous = original[order[i - 1]];
    const auto nearer = [&](uint8_t a, uint8_t b) {
      return difference(previous, original[a]) < difference(previous, original[b]);
    };
    const auto next = std::min_element(order.begin() + static_cast<std::ptrdiff_t>(i),
                                       order.begin() + static_cast<std::ptrdiff_t>(original.size()), nearer);
    std::swap(order[i], *next);
  }
  for (std::size_t i = 0; i < original.size(); ++i) {
    rank[order[i]] = static_cast<uint8_t>(i);
    frame.palette[i] = original[order[i]];
  }
  for (auto& pixel : frame.colorIndices) pixel = rank[pixel];
  codePixels(frame);
  frame.palette = original;
  for (auto& pixel : frame.colorIndices) pixel = order[pixel];
}

void PalettePixelCoder::codePixels(GifFrame& frame) {
  const std::size_t width = frame.width;
  frame.colorIndices.resize(width * frame.height);
  HashMap<uint32_t, uint32_t> numberOf;  // by color
  for (std::size_t i = frame.palette.size(); i-- > 0;) numberOf[frame.palette[i]] = static_cast<uint32_t>(i);
  uint64_t palette = 0;
  for (const uint32_t color : frame.palette) palette = hashOf({palette, color});

  const auto distances = paletteDistances(frame);
  std::array<bool, 512> possible{};
  for (std::size_t i = 0; i < frame.palette.size(); ++i) {
    for (std::size_t j = i + 256; j; j >>= 1) possible[j] = true;
  }
  std::array<uint32_t, 256> frequency{};
  std::array<float, 257> horizontal{}, vertical{};

  std::size_t repeatX = 2, repeatY = 2;
  // Some toolbars store a button in adjacent panels for its different states.
  // The states can share outlines even where their colors differ.
  const std::size_t stride = width % 4 == 0 && width >= 16 ? width / 4 : width;
  using Counts = std::array<uint32_t, 256>;
  Array<Counts> transitions(6 * 256);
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

      const std::size_t panel = x / stride;
      const std::size_t dx = panel == 0 ? 0 : stride;
      const auto source = [&](std::size_t step) -> uint32_t {
        if (panel == 0) return 0;
        return frame.colorIndices[y * width + x - step];
      };
      const uint32_t c1 = source(dx), c2 = source(dx * panel);
      const uint64_t q1 = panel ? frame.palette[c1] : kOutside;
      const uint64_t q2 = panel ? frame.palette[c2] : kOutside;
      const auto left1 = at(-static_cast<std::ptrdiff_t>(dx) - 1, 0),
                 top1 = at(-static_cast<std::ptrdiff_t>(dx), 1);
      const auto left2 = at(-static_cast<std::ptrdiff_t>(dx * panel) - 1, 0),
                 top2 = at(-static_cast<std::ptrdiff_t>(dx * panel), 1);
      const auto like1 = uint64_t{w == left1} | (uint64_t{n == top1} << 1);
      const auto like2 = uint64_t{w == left2} | (uint64_t{n == top2} << 1);
      Counts& first = transitions[(panel ? panel - 1 : 0) * 256 + c1];
      Counts& second = transitions[(panel ? panel + 2 : 0) * 256 + c2];
      const auto hx = static_cast<std::ptrdiff_t>(repeatX);
      const uint64_t repeat = at(-hx, 0), above = at(0, repeatY);
      const uint64_t leftRepeat = at(-hx - 1, 0), topRepeat = at(-hx, 1);
      const uint64_t leftAbove = at(-1, repeatY), topAbove = at(0, repeatY + 1);
      const uint64_t likeX = uint64_t{leftRepeat == w} | (uint64_t{topRepeat == n} << 1);
      const uint64_t likeY = uint64_t{leftAbove == w} | (uint64_t{topAbove == n} << 1);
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

      add({panel, q1});
      add({panel, q2});
      add({panel, q1, like1});
      add({panel, q2, like2});
      add({q1, w, n, panel});
      add({q1, q2, panel});
      add({repeat, likeX});
      add({above, likeY});
      add({repeat, w, n});
      add({above, w, n});
      add({n, ne, nn, nne});
      add({nw, ww, w, nww});
      std::array<Hint, kNeighborHints + 3 + kMemories> hints;
      const std::size_t pattern = std::size_t{w == n} | std::size_t{w == nw} << 1 |
                                  std::size_t{n == nw} << 2 | std::size_t{n == ne} << 3 |
                                  std::size_t{w == ww} << 4 | std::size_t{n == nn} << 5 |
                                  std::size_t{nw == nww} << 6 | std::size_t{ne == nne} << 7;
      const std::array<uint64_t, kNeighborHints> neighbors = {w, n, nw, ne, ww, nn};
      for (std::size_t i = 0; i < kNeighborHints; ++i)
        hints[i] = {paletteIndex(numberOf, neighbors[i]), pattern};
      hints[kNeighborHints] = {paletteIndex(numberOf, old(0, 0)), std::min<std::size_t>(agreed, 31) * 4 +
                                                                      std::size_t{old(-1, 0) == w} * 2 +
                                                                      std::size_t{old(0, -1) == n}};
      const std::array<uint64_t, kMemories> surroundings = {
          hashOf({w, n, nw, ne, 0}), hashOf({wide, 1}), hashOf({wider, 2}),
          hashOf(
              {wider, www, nnn, at(-3, 1), at(3, 1), at(-2, 2), at(2, 2), at(-1, 3), at(1, 3), at(-4, 0)})};

      hints[kNeighborHints + 1 + kMemories] = {paletteIndex(numberOf, repeat),
                                               likeX + 4 * distance(leftRepeat, w)};
      hints[kNeighborHints + 2 + kMemories] = {paletteIndex(numberOf, above),
                                               likeY + 4 * distance(topAbove, n)};
      std::size_t longest = 0;
      for (std::size_t i = 0; i < kMemories; ++i) {
        const auto found = memories_[i].find(surroundings[i]);
        if (found == memories_[i].end()) continue;
        hints[kNeighborHints + 1 + i] = {paletteIndex(numberOf, found->second.color),
                                         std::min<uint32_t>(found->second.timesRight, 15)};
        longest = (i + 1) * 16 + std::min<uint32_t>(found->second.timesRight, 15);
      }

      const std::size_t paletteBits = static_cast<std::size_t>(std::bit_width(frame.palette.size() - 1));
      const std::array<std::size_t, 5> mixerContexts = {
          pattern, paletteBits * 4 + std::min<std::size_t>(y, 1) * 2 + std::min<std::size_t>(x, 1),
          hashOf({nne == n, nee == ne, www == ww, nnw == nw, nww == ww, nnn == nn,
                  before.empty() ? uint64_t{2} : uint64_t{old(0, 0) == w}}) >>
              56,
          longest, panel};
      const std::size_t place = y * width + x;
      const uint64_t predicted = gradient(w, n, nw);
      const uint64_t previous = old(0, 0);
      const uint64_t contrast = distance(w, n);
      const uint64_t edge = hashOf({contrast, distance(w, nw), distance(n, ne)});
      const auto active = std::clamp<std::size_t>(frame.palette.size(), 1, 256);

      const auto sx = distance(w, ww), sy = distance(n, nn);
      const auto northEdge = distance(n, nw), westEdge = distance(w, nw);
      match_.ask({contrast, sx, sy, northEdge, westEdge, pattern, paletteBits, edge, distance(n, ne),
                  distance(nw, nnw), distance(w, ne), distance(n, ww), likeX, likeY, distance(w, previous),
                  distance(n, previous)});
      const auto light = [](uint64_t rgb) {
        return rgb > 0xFFFFFF
                   ? 32u
                   : static_cast<uint32_t>((((rgb >> 8) & 255) * 2 + ((rgb >> 16) & 255) + (rgb & 255)) >> 5);
      };

      const auto leftShift = adjust(q1, w, left1), topShift = adjust(q1, n, top1);
      const auto earlierLeft = adjust(q2, w, left2), earlierTop = adjust(q2, n, top2);
      const auto row = [&](uint64_t color) -> const Distances& {
        return distances[paletteIndex(numberOf, color).value_or(static_cast<uint32_t>(frame.palette.size()))];
      };
      const auto& fromW = row(w);
      const auto& fromN = row(n);
      const auto& fromNw = row(nw);
      const auto& fromNe = row(ne);
      const auto& fromWw = row(ww);
      const auto& fromNn = row(nn);
      const auto& fromRepeat = row(repeat);
      const auto& fromAbove = row(above);
      const auto& fromQ1 = row(q1);
      const auto& fromQ2 = row(q2);
      const auto& fromNww = row(nww);
      const auto& fromNnw = row(nnw);
      const auto& fromNne = row(nne);
      const auto& fromNee = row(nee);
      const auto oldLeft = old(-1, 0) == w, oldTop = old(0, -1) == n;
      const auto westLight = light(w), northLight = light(n), gradLight = light(predicted);
      const auto farWestLight = light(ww), farNorthLight = light(nn), cornerLight = light(nw);
      const auto q1Light = light(q1), q2Light = light(q2);
      const auto score = [&](uint32_t i) {
        const uint64_t color = frame.palette.empty() ? kOutside : frame.palette[i];
        const uint64_t west = fromW[i], north = fromN[i];
        const uint64_t corner = fromNw[i], aboveRight = fromNe[i];
        const uint64_t grad = distance(color, predicted), oldColor = distance(color, previous);
        const uint64_t uses = static_cast<uint64_t>(std::bit_width(frequency[i]));
        const uint64_t age = last[i] ? static_cast<uint64_t>(std::bit_width(place + 1 - last[i])) : 32;
        const uint64_t near = (w == color) + 2u * (n == color) + 4u * (nw == color) + 8u * (ne == color);

        const auto farWest = fromWw[i], farNorth = fromNn[i];
        const uint64_t dither = (ww == color) + 2u * (nn == color) + 4u * (nw == color) + 8u * (ne == color);
        const uint64_t xdist = fromRepeat[i], ydist = fromAbove[i];

        const uint64_t d1 = fromQ1[i], d2 = fromQ2[i];
        const uint64_t seen1 = static_cast<uint64_t>(std::bit_width(first[i]));
        const uint64_t seen2 = static_cast<uint64_t>(std::bit_width(second[i]));
        const auto l = light(color);
        const float extra =
            match_.offer(i, {west, north, corner, aboveRight, grad, near, dither, uses, age, farWest,
                             farNorth, oldColor, xdist, ydist, l, color == GifFrame::kTransparent});
        scores_.score(i,
                      {hashOf({grad}),
                       hashOf({west}),
                       hashOf({north}),
                       hashOf({corner}),
                       hashOf({aboveRight}),
                       hashOf({west, north}),
                       hashOf({west, contrast, north}),
                       hashOf({grad, contrast, uses}),
                       hashOf({farWest, west}),
                       hashOf({farNorth, north}),
                       hashOf({near, pattern}),
                       hashOf({age, paletteBits}),
                       hashOf({uses, paletteBits}),
                       hashOf({oldColor, std::min<std::size_t>(agreed, 8)}),
                       hashOf({grad, edge}),
                       hashOf({near, oldColor, oldLeft, oldTop}),
                       hashOf({near, color == GifFrame::kTransparent}),
                       hashOf({uses, age, near}),
                       hashOf({color, w}),
                       hashOf({color, n}),
                       hashOf({palette, color}),
                       hashOf({age, grad, paletteBits}),
                       hashOf({near, contrast}),
                       hashOf({i, paletteBits}),
                       hashOf({xdist, likeX}),
                       hashOf({ydist, likeY}),
                       hashOf({west, north, northEdge, westEdge}),
                       hashOf({west, farWest, sx, contrast}),
                       hashOf({north, farNorth, sy, contrast}),
                       hashOf({near, dither, pattern}),
                       hashOf({l, westLight, northLight}),
                       hashOf({l, gradLight}),
                       hashOf({l, farWestLight, westLight}),
                       hashOf({l, farNorthLight, northLight}),
                       hashOf({l, cornerLight, gradLight}),
                       hashOf({i == 0, pattern, near}),
                       hashOf({aboveRight, corner, dither, near}),
                       hashOf({fromNww[i], fromNnw[i], corner}),
                       hashOf({fromNne[i], fromNee[i], aboveRight}),
                       hashOf({near, paletteBits, uses}),
                       hashOf({panel, d1, like1}),
                       hashOf({panel, d2, like2}),
                       hashOf({panel, d1, d2}),
                       hashOf({panel, d1, d2, near}),
                       hashOf({panel, seen1, seen2}),
                       hashOf({panel, seen1, d1}),
                       hashOf({panel, seen2, d2}),
                       hashOf({panel, seen1, uses}),
                       hashOf({panel, seen2, uses}),
                       hashOf({panel, seen1, seen2, near}),
                       hashOf({panel, q1Light, l}),
                       hashOf({panel, q2Light, l}),
                       hashOf({panel, distance(color, leftShift), distance(color, topShift)}),
                       hashOf({panel, distance(color, earlierLeft), distance(color, earlierTop)}),
                       hashOf({panel, color, q1}),
                       hashOf({panel, color, q2})},
                      extra);
      };
      scores_.scoreAll(active, match_.kTime, score);
      const std::array<std::span<const float>, 1> forecasts = {scores_.probabilities(1)};
      model_.begin(contexts, hints, mixerContexts, forecasts);
      const auto pixel =
          static_cast<std::uint8_t>(coder_.codePossible(model_, frame.colorIndices[place], possible));
      match_.learnWith(scores_, pixel, 0.1f);
      if (panel) {
        ++first[pixel];
        ++second[pixel];
      }
      ++frequency[pixel];
      last[pixel] = place + 1;
      frame.colorIndices[place] = pixel;
      const uint32_t color = pixel < frame.palette.size() ? frame.palette[pixel] : kOutside;

      colors[place] = color;
      // Look for repeated rows and columns. Flat areas favor short repeats
      // even when the icons line up at a longer interval.
      if (color != w && color != n) {
        const auto update = [&](auto& scores, std::size_t& best, std::size_t available, std::size_t step) {
          for (std::size_t d = 3; d <= std::min<std::size_t>(256, available); ++d) {
            const auto gap = distances[pixel][frame.colorIndices[place - d * step]];
            scores[d] = scores[d] * 0.999f + (gap == 0 ? 2.0f : gap <= 4 ? 1.0f : 0.0f);
            if (scores[d] > scores[best]) best = d;
          }
        };
        update(horizontal, repeatX, x, 1);
        update(vertical, repeatY, y, width);
      }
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
