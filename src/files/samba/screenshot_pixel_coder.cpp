#include "files/samba/screenshot_pixel_coder.h"

#include <algorithm>
#include <bit>
#include <cassert>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>

#include "core/fail.h"
#include "core/hash.h"

namespace silpack::samba {
namespace {

using std::uint64_t;

constexpr uint64_t kOutside = 255;  // the shade beyond the edges

// Gives each color of a palette a number that says what it looks like, so that pictures
// with different palettes can learn from each other. For gray, that is how bright it is.
// Other colors, and gray that occurs twice, get the numbers that are left.
class Shades {
 public:
  explicit Shades(const Bytes& colors) {
    std::array<bool, 256> taken{};
    std::array<bool, 256> done{};
    for (std::size_t i = 0; i * 3 < colors.size(); ++i) {
      const std::uint8_t red = colors[i * 3];
      if (red != colors[i * 3 + 1] || red != colors[i * 3 + 2] || taken[red]) continue;
      ofColor_[i] = red;
      taken[red] = done[i] = true;
    }
    std::size_t next = 0;
    for (std::size_t i = 0; i < 256; ++i) {
      if (!done[i]) {
        while (taken[next]) ++next;
        ofColor_[i] = static_cast<std::uint8_t>(next++);
      }
      colorOf_[ofColor_[i]] = static_cast<std::uint8_t>(i);
    }
  }

  std::uint8_t ofColor(std::size_t color) const { return ofColor_[color]; }
  std::uint8_t colorOf(std::size_t shade) const { return colorOf_[shade]; }

 private:
  std::array<std::uint8_t, 256> ofColor_{};
  std::array<std::uint8_t, 256> colorOf_{};
};

// Keep a border of the outside shade around the rows that can still be used.
// The longest runs look 40 pixels left, 24 right and 24 rows up. The rendered
// image also looks two rows ahead. Reuse the oldest row for each new one.
class PixelRows {
 public:
  PixelRows(std::size_t width, std::size_t count, std::size_t height = 25) : count_(count) {
    assert(count && count <= lines_.size());
    if (!width || !height) return;
    // A short, wide screenshot may need far fewer rows. Advance takes the
    // last pointer first, so all earlier, never-written rows can share one.
    const auto allocated = std::min(height, count - 1) + 1;
    const auto stride = width + kLeft + kRight;
    if (stride < width || stride > std::numeric_limits<std::size_t>::max() / allocated)
      fail<std::length_error>("image width");
    pixels_.assign(stride * allocated, kOutside);
    for (std::size_t r = 0; r < count; ++r)
      lines_[count - 1 - r] = pixels_.data() + std::min(r, allocated - 1) * stride + kLeft;
  }

  // During decoding only rows above and already written pixels to the
  // left are read. Rendered rows, which look ahead, are filled in advance.
  void advance() {
    auto* oldest = lines_[count_ - 1];
    for (auto i = count_ - 1; i; --i) lines_[i] = lines_[i - 1];
    lines_[0] = oldest;
  }

  void append(ByteView guesses, std::size_t width) {
    advance();
    std::copy(guesses.begin(), guesses.end(), lines_[0]);
    std::fill(lines_[0] + guesses.size(), lines_[0] + width, kOutside);
  }

  std::uint8_t* current() { return lines_[0]; }
  const std::uint8_t* const* lines() const { return lines_.data(); }

 private:
  static constexpr std::size_t kLeft = 40, kRight = 24;
  Bytes pixels_;
  std::size_t count_;
  std::array<std::uint8_t*, 25> lines_{};
};

// The pixels around the one that comes next, named by where they are: n for north, w for
// west, and so on. All of those are known already.
struct Neighbors {
  Neighbors(const std::uint8_t* const* rows, std::size_t x)
      : rows_(rows), x_(static_cast<std::ptrdiff_t>(x)) {}

  uint64_t at(std::ptrdiff_t right, std::ptrdiff_t up) const { return rows_[up][x_ + right]; }

  /// How many pixels in a row are the same as `w`, up to `limit`, in one direction.
  uint64_t run(std::ptrdiff_t right, std::ptrdiff_t up, std::ptrdiff_t stepRight, std::ptrdiff_t stepUp,
               uint64_t limit) const {
    uint64_t length = 0;
    while (length < limit && at(right, up) == w) {
      ++length;
      right += stepRight;
      up += stepUp;
    }
    return length;
  }

 private:
  const std::uint8_t* const* rows_;  // rows_[0] is the current row, rows_[1] the previous one
  std::ptrdiff_t x_;

 public:
  uint64_t w = at(-1, 0), ww = at(-2, 0), www = at(-3, 0), wwww = at(-4, 0);
  uint64_t n = at(0, 1), nw = at(-1, 1), ne = at(1, 1), nww = at(-2, 1), nee = at(2, 1);
  uint64_t nn = at(0, 2), nnw = at(-1, 2), nne = at(1, 2), nnww = at(-2, 2), nnee = at(2, 2);
};

PixelNeighborIndex::Surroundings surroundingsOf(const Neighbors& p) {
  const std::array<uint64_t, 32> shades = {
      p.w,        p.w,         p.w,         p.n,        p.n,    p.n,        p.nw,       p.nw,
      p.ne,       p.ne,        p.ne,        p.ww,       p.ww,   p.nn,       p.nn,       p.nww,
      p.nee,      p.nee,       p.nnw,       p.nne,      p.www,  p.nnww,     p.nnee,     p.at(3, 1),
      p.at(0, 3), p.at(-3, 1), p.at(-1, 3), p.at(1, 3), p.wwww, p.at(4, 1), p.at(3, 2), p.at(-3, 2)};
  PixelNeighborIndex::Surroundings surroundings{};
  std::ranges::transform(shades, surroundings.begin(),
                         [](uint64_t shade) { return static_cast<std::uint8_t>(shade); });
  return surroundings;
}

/// The distance of a match on a scale from 0 to 31.
uint64_t levelOf(std::uint32_t distance) {
  if (distance == PixelNeighborIndex::Match::kNone) return 31;
  if (distance < 8) return distance / 2;
  if (distance < 16) return 4 + (distance - 8) / 4;
  const int length = std::bit_width(distance);
  return std::min(static_cast<uint64_t>(length) * 2 + (distance >> (length - 2) & 1), uint64_t{30});
}

/// The average shade of the matches. The smaller the distance, the more a match counts.
uint64_t averageOf(const PixelNeighborIndex::Matches& matches, uint64_t ifNone) {
  std::uint32_t sum = 0;
  std::uint32_t weights = 0;
  for (const auto& [shade, distance] : matches) {
    if (distance == PixelNeighborIndex::Match::kNone) continue;
    const std::uint32_t weight = 65536 / (distance + 16);
    sum += weight * shade;
    weights += weight;
  }
  return weights == 0 ? ifNone : sum / weights;
}

// Code whether the rendered shade agrees with the current pixel.
bool codeIsRight(SymbolCoder& coder, SymbolModel& isRight, uint64_t shade, uint64_t guess, const Neighbors& p,
                 const Neighbors& g, const Neighbors& e) {
  const uint64_t east = g.at(1, 0);
  const uint64_t south = g.at(0, -1);
  const uint64_t look = hashOf({guess, g.w, g.n, east, south});
  const uint64_t widerLook =
      hashOf({look, g.nw, g.ne, g.ww, g.nn, g.at(2, 0), g.at(0, -2), g.at(1, -1), g.at(-1, -1)});
  const bool isPlain = guess == g.w && guess == g.n && guess == east && guess == south;

  // Where one is wrong, others are too.
  const auto isWrong = [&](std::ptrdiff_t right, std::ptrdiff_t up) { return e.at(right, up) == 1; };
  const uint64_t closest = hashOf({isWrong(-1, 0), isWrong(0, 1), isWrong(-1, 1), isWrong(1, 1),
                                   isWrong(-2, 0), isWrong(0, 2), isWrong(2, 1)});
  uint64_t count = 0;
  for (std::ptrdiff_t right = -5; right < 0; ++right) count += isWrong(right, 0);
  for (std::ptrdiff_t right = -5; right <= 5; ++right) count += isWrong(right, 1);
  for (std::ptrdiff_t right = -4; right <= 4; ++right) count += isWrong(right, 2);

  return coder.code(isRight, shade == guess,
                    {hashOf({closest, isPlain}), hashOf({count, isPlain}), hashOf({look, count > 0}),
                     widerLook, hashOf({count, guess, isWrong(-1, 0), isWrong(0, 1)}),
                     hashOf({p.w == g.w, p.n == g.n, guess, p.w, p.n, p.nw, p.ne})});
}

}  // namespace

void ScreenshotPixelCoder::code(GifPicture& picture) {
  codePacking(picture);

  // Pictures use their palette from the start, so the highest one in use says it all.
  Bytes& pixels = picture.pixels;
  const auto last = pixels.empty() ? 0 : *std::max_element(pixels.begin(), pixels.end());
  const auto colors = numbers_.codeBounded(coder_, static_cast<std::size_t>(last), 255, 1) + 1;
  const Shades shades(picture.colors);
  possible_ = {};
  for (std::size_t i = 0; i < colors; ++i) allowShade(shades.ofColor(i));

  pixels.resize(picture.width * picture.height);
  for (std::uint8_t& pixel : pixels) pixel = shades.ofColor(pixel);
  const Bytes guesses =
      picture.screenshot ? render(*picture.screenshot, picture.width, picture.height) : Bytes{};
  codeShades(pixels, picture.width, guesses);
  for (std::uint8_t& pixel : pixels) pixel = shades.colorOf(pixel);
}

void ScreenshotPixelCoder::codeScreenshot(Bytes& shades, std::size_t width, const Bytes& palette) {
  possible_ = {};
  for (const std::uint8_t shade : palette) allowShade(shade);
  codeShades(shades, width);
}

void ScreenshotPixelCoder::allowShade(std::uint8_t shade) {
  for (std::size_t bits = 256u + shade; bits > 0; bits /= 2) possible_[bits] = true;
}

void ScreenshotPixelCoder::codePacking(GifPicture& picture) {
  constexpr auto maxField = std::numeric_limits<std::uint32_t>::max();
  const auto number = [&](std::uint32_t& value, uint64_t context,
                          std::size_t limit = std::numeric_limits<std::uint32_t>::max()) {
    value = static_cast<std::uint32_t>(numbers_.codeBounded(coder_, value, limit, context));
  };
  number(picture.spareBytes, 2, std::min<std::size_t>(maxField, coder_.limit()));
  number(picture.blockSize, 3, 255);
  picture.oddBlocks.resize(
      numbers_.codeBounded(coder_, picture.oddBlocks.size(), coder_.limit() / sizeof(OddBlock), 4));
  for (OddBlock& block : picture.oddBlocks) {
    number(block.number, 5);
    number(block.size, 6, 255);
  }
  picture.exceptions.resize(
      numbers_.codeBounded(coder_, picture.exceptions.size(), coder_.limit() / sizeof(LzwException), 7));
  for (LzwException& exception : picture.exceptions) {
    number(exception.step, 8);
    number(exception.length, 9);
  }
}

void ScreenshotPixelCoder::codeShades(Bytes& shades, std::size_t width, const Bytes& guesses) {
  const bool hasGuesses = !guesses.empty();
  const auto height = shades.empty() ? 0 : 1 + (shades.size() - 1) / width;
  PixelRows past(width, 25, height);
  PixelRows renderedRows(hasGuesses ? width : 0, 5), errors(hasGuesses ? width : 0, 3);
  // The center of the five rendered rows is the current row.
  ByteView remaining = guesses;
  const auto loadRenderedRow = [&] {
    auto row = remaining.first(std::min(remaining.size(), width));
    renderedRows.append(row, width);
    remaining = remaining.subspan(row.size());
  };
  if (hasGuesses) {
    loadRenderedRow();
    loadRenderedRow();
  }
  for (std::size_t i = 0; i < shades.size(); ++i) {
    const std::size_t x = i % width;
    if (x == 0) {
      past.advance();
      if (hasGuesses) {
        loadRenderedRow();
        errors.advance();
      }
    }
    const Neighbors p(past.lines(), x);
    const uint64_t near = hashOf({p.w, p.n, p.nw, p.ne});
    const uint64_t middle = hashOf({near, p.ww, p.nn, p.nww, p.nee});
    const uint64_t far = hashOf({middle, p.nnw, p.nne, p.www, p.nnww, p.nnee, p.at(3, 1)});
    const uint64_t farthest = hashOf({far, p.wwww, p.at(0, 3), p.at(-3, 1), p.at(-1, 3), p.at(1, 3),
                                      p.at(3, 2), p.at(-3, 2), p.at(-5, 0), p.at(-4, 1), p.at(4, 1)});

    // What followed the most similar surroundings that we have seen.
    std::array<std::uint16_t*, 3> seen = {&memories_[0][farthest * 3], &memories_[1][far * 3],
                                          &memories_[2][middle * 3]};
    uint64_t guess = p.w;
    uint64_t similarity = 0;
    for (std::size_t j = 0; j < seen.size() && similarity == 0; ++j) {
      if (*seen[j] == 0) continue;
      guess = *seen[j] - 1u;
      similarity = seen.size() - j;
    }
    // The same for surroundings that are only roughly similar.
    const auto roughly = [](uint64_t shade) { return (shade + 8) / 16; };
    const auto veryRoughly = [](uint64_t shade) { return (shade + 16) / 32; };
    const uint64_t rough =
        hashOf({roughly(p.w), roughly(p.n), roughly(p.nw), roughly(p.ne), roughly(p.ww), roughly(p.nn),
                roughly(p.nww), roughly(p.nee), roughly(p.nne), roughly(p.nnw), 7});
    const uint64_t veryRough =
        hashOf({veryRoughly(p.w), veryRoughly(p.n), veryRoughly(p.nw), veryRoughly(p.ne), veryRoughly(p.ww),
                veryRoughly(p.nn), veryRoughly(p.nee), 9});
    std::uint16_t& seenRough = memories_[3][rough];
    std::uint16_t& seenVeryRough = memories_[4][veryRough];

    const auto isSame = [&](uint64_t shade) { return shade == p.w; };
    const bool isFlat = isSame(p.n) && isSame(p.nw) && isSame(p.ne) && isSame(p.ww) && isSame(p.nn) &&
                        isSame(p.nww) && isSame(p.nee) && isSame(p.nnw) && isSame(p.nne) && isSame(guess);
    bool isDone = false;
    const uint64_t rendered = hasGuesses ? guesses[i] : 0;
    if (hasGuesses) {
      const Neighbors g(renderedRows.lines() + 2, x), e(errors.lines(), x);
      isDone = codeIsRight(coder_, isRight_, shades[i], guesses[i], p, g, e);
      if (isDone) shades[i] = guesses[i];
      errors.current()[x] = !isDone;
    } else if (isFlat) {
      const uint64_t up = p.run(0, 1, 0, 1, 24);
      const uint64_t left = p.run(-1, 0, -1, 0, 40);
      const uint64_t right = p.run(1, 1, 1, 0, 24);
      isDone = coder_.code(
          flat_, shades[i] == p.w,
          {p.w, farthest, hashOf({p.w, up, left}), hashOf({p.w, up, right}), hashOf({p.w, x}),
           hashOf({p.w, up, left, right}), hashOf({p.w, x, left}), hashOf({far, p.at(0, 3), p.wwww, p.w})});
      if (isDone) shades[i] = static_cast<std::uint8_t>(p.w);
    }
    if (!isDone) {
      const auto sum = [](uint64_t a, uint64_t b, uint64_t minus) {
        return static_cast<uint64_t>(std::clamp(static_cast<int>(a + b) - static_cast<int>(minus), 0, 255));
      };
      const PixelNeighborIndex::Surroundings surroundings = surroundingsOf(p);
      const std::array<uint64_t, PixelNeighborIndex::kKeys> keys = {
          rough, veryRough,
          hashOf({veryRoughly(p.w), veryRoughly(p.n), veryRoughly(p.ne), veryRoughly(p.nw), 11})};
      const PixelNeighborIndex::Matches matches = pixelIndex_.find(surroundings, keys);
      const uint64_t best = matches[0].shade;
      const uint64_t second = matches[1].shade;
      const uint64_t distance = levelOf(matches[0].sad);
      const uint64_t average = averageOf(matches, p.w);

      // A letter can have the same outline against different backgrounds.
      // Keep equality and contrast order separately from the actual shades.
      uint64_t mask = 0;
      uint64_t rank = 0;
      for (const uint64_t c : {p.n, p.nw, p.ne, p.nn, p.ww, p.nww, p.nee, p.nne, p.nnw, p.www, p.nnww, p.nnee,
                               p.at(0, 3), p.at(3, 1), p.at(-3, 1), p.wwww}) {
        mask = mask * 2 + (c == p.w);
        rank = rank * 3 + (c > p.w ? 1u : c < p.w ? 2u : 0u);
      }

      const std::array<std::optional<uint64_t>, kShadeContexts> contexts = {
          distance,
          // Which of the shades nearby are the same.
          hashOf({p.w == p.n, p.w == p.nw, p.n == p.ne, p.w == p.ww, p.n == p.nn, best == p.w, best == p.n,
                  best == second}),
          p.w,
          near,
          middle,
          far,
          farthest,
          hashOf({p.w, p.n}),
          hashOf({p.w, p.nw}),
          hashOf({p.w, p.ne}),
          hashOf({p.n, p.ne}),
          hashOf({p.w, p.ww}),
          p.n,
          hashOf({p.n, p.nn}),
          hashOf({p.w, p.n, p.nw}),
          hashOf({p.w, p.n, p.ne, p.nn, p.ww}),
          hashOf({p.w, p.ww, p.www, p.n, p.nw}),
          hashOf({p.n, p.ne, p.nee, p.nn}),
          hashOf({p.n, p.nw, p.ne, p.nn, p.nnw, p.nne}),
          guess,
          hashOf({guess, similarity}),
          pictures_,
          hashOf({pictures_, p.w}),
          hashOf({pictures_, p.n}),
          // Rough versions, for soft edges and for what little there is of photographs.
          hashOf({p.w / 16, p.n / 16, p.nw / 16, p.ne / 16}),
          hashOf({p.w / 32, p.n / 32, p.nw / 32, p.ne / 32, p.ww / 32, p.nn / 32, p.nee / 32}),
          hashOf({p.w / 8, p.n / 8, p.ne / 8}),
          hashOf({p.w / 4, p.n / 4, p.ww / 16, p.nn / 16}),
          (p.w + p.n) / 2,
          sum(p.w, p.n, p.nw),
          hashOf({sum(p.w, p.ne, p.n), p.w / 8}),
          rough,
          veryRough,
          hashOf({seenRough, seenVeryRough}),
          hashOf({seenRough, p.w}),
          hashOf({best, distance}),
          hashOf({best, second, distance / 4}),
          hashOf({best, p.w, distance / 4}),
          hashOf({best, second, matches[2].shade}),
          hashOf({average, distance / 2}),
          hashOf({average / 4, p.w / 4, p.n / 4}),
          rendered,
          hashOf({rendered, p.w}),
          hashOf({rendered, best}),
          mask,
          rank,
          hashOf({mask, p.w, p.n}),
          hashOf({rank, p.w}),
          hashOf({p.w, p.n, p.ww, p.nn}),
          hashOf({p.w, p.n, p.nw, p.ne, p.ww, p.nn, pictures_}),
          hashOf({p.w, p.ww, p.www, p.wwww, p.at(-5, 0), p.at(-6, 0)}),
          hashOf({p.n, p.nn, p.at(0, 3), p.at(0, 4), p.at(0, 5), p.at(0, 6)}),
          hashOf({farthest, p.at(-6, 0), p.at(-7, 0), p.at(-8, 0), p.at(0, 4), p.at(0, 5), p.at(1, 4),
                  p.at(-1, 4)}),
          hashOf({farthest, p.at(-6, 0), p.at(-7, 0), p.at(-8, 0), p.at(-9, 0), p.at(-7, 1), p.at(-8, 1),
                  p.at(-9, 1), p.at(0, 4), p.at(0, 5), p.at(0, 6), p.at(0, 7)}),
      };
      // Separate weights for copying each neighbor at different kinds of edges.
      const auto edges =
          static_cast<uint64_t>((p.w == p.n) | ((p.w == p.nw) << 1) | ((p.w == p.ww) << 2) |
                                ((p.n == p.nn) << 3) | ((p.n == p.ne) << 4) | ((best == second) << 5));
      const std::array<Hint, 10> hints = {{
          {best, distance * 2 + (best == second)},
          {second, distance},
          {p.w, edges},
          {p.n, edges},
          {p.nw, edges},
          {p.ne, edges},
          {guess, similarity * 64 + edges},
          {average, distance},
          {sum(p.w, p.n, p.nw), edges},
          {seenRough ? seenRough - 1u : 0u, distance},
      }};
      const std::array<std::size_t, 6> mixerContexts = {distance,
                                                        edges,
                                                        p.w,
                                                        p.n,
                                                        (p.w / 32) * 8 + p.n / 32 + 64 * hasGuesses,
                                                        similarity * 4 + 2 * (p.w == p.n) + (best == second)};
      // A scaled black letter has 0 to 16 bright samples per pixel. Estimate
      // the bright shade from nearby pixels. Two stages of rounding can
      // change a shade by one, so learn how often that happens. Other
      // colors share a separate class with a uniform fallback.
      const auto background = std::max(
          {p.w, p.ww, p.www, p.n, p.nn, p.ne, p.nw, p.nee, p.nww, p.nnw, p.nne, p.nnee, p.nnww, uint64_t{1}});
      const auto level = [&](uint64_t v) {
        return std::min<uint64_t>(16, (16 * v + background / 2) / background);
      };
      const auto tone = [&](uint64_t c) { return (c * background + 8) / 16; };
      const auto code = [&](uint64_t v) {
        const auto c = level(v);
        return (v + 1 >= tone(c) && v <= tone(c) + 1) ? c : uint64_t{17};
      };
      const auto w = code(p.w), n = code(p.n), ne = code(p.ne), nw = code(p.nw);
      const auto nn = code(p.nn), ww = code(p.ww);
      const std::array<uint64_t, 18> clues{
          hashOf({0, background}),
          hashOf({1, w}),
          hashOf({2, n}),
          hashOf({3, w, n}),
          hashOf({4, w, nw}),
          hashOf({5, n, ne}),
          hashOf({6, w, ww}),
          hashOf({7, n, nn}),
          hashOf({8, w, n, nw, ne}),
          hashOf({9, w, n, nw, ne, nn, ww}),
          hashOf({10, w, n, nw, ne, nn, ww, code(p.nee), code(p.nww), code(p.nne), code(p.nnw)}),
          hashOf({11, code(best), distance / 4}),
          hashOf({12, code(best), code(second)}),
          hashOf({13, rank}),
          hashOf({14, edges}),
          hashOf({15, w, n, background}),
          hashOf({16, w, n, ne}),
          hashOf({17, w, n, nw})};
      // ValueHistory uses a binary tree, so pad the 18 choices to 32.
      std::array<float, 32> initial{};
      std::fill_n(initial.begin(), 18, 1.0f / 18);
      coverage_.begin(clues, initial);
      std::array<float, 256> probabilities{};
      probabilities.fill(coverage_.probabilities()[17] / 256);
      for (unsigned lev = 0; lev <= 16; ++lev) {
        const auto& counts = rounding_[background][lev];
        const float unit =
            coverage_.probabilities()[lev] / static_cast<float>(10 + counts[0] + counts[1] + counts[2]);
        for (unsigned k = 0; k < 3; ++k) {
          const auto here = tone(lev) + k - 1;
          if (here < 256) probabilities[here] += unit * static_cast<float>((k == 1 ? 8 : 1) + counts[k]);
        }
      }
      // The second forecast also remembers absolute shades, so colors
      // that do not fit the two-color hypothesis still get strong guesses.
      std::array<uint64_t, kShadeContexts> raw{};
      for (std::size_t j = 0; j < contexts.size(); j++) raw[j] = hashOf({j, *contexts[j]});
      recentValues_.begin(raw, probabilities);
      std::array<std::span<const float>, 2> forecasts = {probabilities, recentValues_.probabilities()};
      shade_.begin(contexts, hints, mixerContexts, forecasts);
      shades[i] = static_cast<std::uint8_t>(coder_.codePossible(shade_, shades[i], possible_));
      const auto lev = static_cast<std::uint32_t>(code(shades[i]));
      coverage_.update(lev);
      recentValues_.update(shades[i]);
      if (lev < 17) ++rounding_[background][lev][shades[i] + 1 - tone(lev)];
      pixelIndex_.add(surroundings, keys, shades[i]);
    }
    past.current()[x] = shades[i];
    const auto shade = static_cast<std::uint16_t>(shades[i] + 1);
    for (std::uint16_t* memory : seen) *memory = shade;
    seenRough = seenVeryRough = shade;
  }
  ++pictures_;
}

}  // namespace silpack::samba
