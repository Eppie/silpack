#include "files/samba/screenshot_finder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <map>
#include <utility>

#include "core/array.h"
#include "core/callback.h"
#include "core/sort.h"
#include "files/samba/screenshot_solver.h"

namespace silpack::samba {
namespace {

using std::size_t;
using Axis = Screenshot::Axis;
using Rows = ScreenshotSolver::Rows;

constexpr int kSamples = Screenshot::kSamplesPerPixel;
constexpr std::uint8_t kWhite = 255;
constexpr std::uint8_t kBlack = 0;

// All screenshots were scaled by about the same factor. The largest difference seen would
// shift the last sample by a small part of a pixel.
constexpr int kStep = 310000;
constexpr int kMaxTilt = 45;

// What makes a change worth it, in the units of ScreenshotSolver.
constexpr double kBetter = 1.0;
constexpr double kWorthAColor = 60.0;

/// The axis with the middle of the screenshot moved, and the step from sample to sample changed.
Axis moved(Axis axis, size_t pixels, int distance, int tilt) {
  const auto middle = static_cast<int>(pixels) * kSamples / 2;
  int offset = static_cast<int>(axis.offset) + distance - tilt * middle;
  while (offset < 0) offset += static_cast<int>(Axis::kUnit);
  axis.offset = static_cast<std::uint32_t>(offset);
  axis.step = static_cast<std::uint32_t>(static_cast<int>(axis.step) + tilt);
  return axis;
}

// A pair of adjacent pixels shares eight samples along this axis. Which
// consecutive samples come from the same source pixel depends on the step
// and offset. Tally the observed pairs that each pattern can explain using
// two of the likely shades.
bool estimateAxis(const Bytes& picture, const Bytes& shades, Axis& axis, size_t pixels, size_t stride) {
  constexpr int unit = Axis::kUnit;
  using Scores = std::array<int, 128>;
  Array<Scores> votes(pixels);
  const auto other = picture.size() / pixels;
  const auto move = stride == 1 ? pixels : 1;
  int total = 0, bestStep = -1, bestOffset = -1;

  int best = 0;
  int penalty[128] = {};
  auto fillVotes = [&](size_t bitmask) {
    int j[8] = {};
    for (size_t t = 1; t < 8; t++) j[t] = j[t - 1] + static_cast<int>((bitmask >> (t - 1)) & 1);
    std::array<int, 65536> score{};
    for (auto low : shades)
      for (auto high : shades) {
        if (low >= high) continue;
        for (int mask = 1; mask + 1 < 1 << (j[7] + 1); mask++) {
          int a = 0, b = 0;
          for (size_t t = 0; t < 8; t++) (t < 4 ? a : b) += (mask >> j[t]) & 1 ? low : high;
          score[static_cast<size_t>(averageOfFour(a) * 256 + averageOfFour(b))] = 1;
        }
      }
    int totalVote = 0, n = 0;
    for (size_t x = 2; x + 3 < pixels; ++x) {
      int v = 0;
      for (size_t y = 2; y + 2 < other; ++y) {
        size_t here = x * stride + y * move;
        int a = picture[here], b = picture[here + stride];
        if (a == b) continue;
        v += score[static_cast<size_t>(a * 256 + b)];
        ++n;
      }
      votes[x][bitmask] = v;
      totalVote += v;
    }
    total = n;
    penalty[bitmask] = totalVote;
  };
  std::array<bool, 128> ready{};
  auto search = [&](int from, int to, int stepSize) {
    for (int step = from; step <= to; step += stepSize) {
      std::array<int, 8> limits{};
      std::array<size_t, 8> masks{};
      for (size_t t = 0; t < 8; t++) limits[t] = (unit - static_cast<int>(t) * step % unit) % unit;
      std::ranges::sort(limits);
      for (size_t i = 0; i < 8; i++) {
        int phase = limits[i];
        for (int t = 0; t < 7; t++) {
          int edge = (phase + (t + 1) * step) / unit - (phase + t * step) / unit;
          masks[i] += static_cast<size_t>(edge << t);
        }
        size_t m = masks[i];
        if (!ready[m]) {
          ready[m] = true;
          fillVotes(m);
        }
      }
      constexpr int resolution = 1000;
      std::array<int, unit / resolution> scores{};
      int current = 0;
      long long error = 0;
      for (size_t t = 0; t < 8; ++t)
        error +=
            static_cast<long long>(t == 7 ? unit - limits[t] : limits[t + 1] - limits[t]) * penalty[masks[t]];
      current -= static_cast<int>(error / unit);
      for (size_t x = 2; x + 3 < pixels; ++x) {
        int phase = static_cast<int>(x * 4 * static_cast<size_t>(step) % unit);
        for (size_t t = 0; t < 8; ++t) {
          if (phase >= limits[t] && (t + 1 == 8 || phase < limits[t + 1])) current += votes[x][masks[t]];
          int boundary = (limits[t] - phase + unit) % unit;
          if (!boundary) continue;
          int index = (boundary + resolution - 1) / resolution;
          if (index < unit / resolution)
            scores[static_cast<size_t>(index)] += votes[x][masks[t]] - votes[x][masks[(t + 7) % 8]];
        }
      }
      for (size_t i = 0; i < scores.size(); i++) {
        current += scores[i];
        if (current <= best) continue;
        best = current;
        bestStep = step;
        bestOffset = static_cast<int>(i * resolution);
      }
    }
  };
  search(250000, 460000, 100);
  if (bestStep < 0) return false;
  search(bestStep - 100, bestStep + 100, 5);
  search(bestStep - 6, bestStep + 6, 1);
  if (bestStep < 250000 || bestStep > 460000 || best * 20 < total) return false;
  axis.step = static_cast<std::uint32_t>(bestStep);
  axis.offset = static_cast<std::uint32_t>(bestOffset);
  return true;
}

std::uint8_t inkOnBlack(const Bytes& picture, size_t width) {
  if (static_cast<size_t>(std::ranges::count(picture, 0)) < picture.size() / 5) return 0;
  std::array<int, 256> edges{};
  for (size_t i = width; i < picture.size(); ++i)
    if (picture[i - 1] == 0 && picture[i - width] == 0) ++edges[picture[i]];
  // At an edge against black, letters have one of sixteen intensities.
  // Taking roots rewards a broad match rather than a single common shade.
  double best = 0.0;
  std::uint8_t brightest = 0;
  for (int level = 144; level < 255; ++level) {
    double score = 0;
    for (int i = 1; i <= 16; ++i) score += std::sqrt(edges[static_cast<size_t>((i * level + 8) / 16)]);
    if (score > best) {
      best = score;
      brightest = static_cast<std::uint8_t>(level);
    }
  }
  return brightest;
}

// The console uses a fixed 10 by 18 bitmap font. Find the blank rows and columns
// around those cells. In an ambiguous reconstruction the same letter can have
// many slightly different shapes. Prefer the common one if, sampled at the new
// location, it explains the picture just as well.
void unifyCharacters(Screenshot& shot, const Bytes& picture, size_t width, std::uint8_t ink) {
  constexpr size_t dx = 10, dy = 18;
  const auto dark = std::ranges::find(shot.palette, 0);
  const auto bright = std::ranges::find(shot.palette, ink);
  if (dark == shot.palette.end() || bright == shot.palette.end()) return;
  const auto black = static_cast<std::uint8_t>(dark - shot.palette.begin());
  const auto light = static_cast<std::uint8_t>(bright - shot.palette.begin());
  std::array<size_t, dx> columns{};
  std::array<size_t, dy> rows{};
  size_t total = 0;
  Array<size_t> across(shot.width), down(shot.height);
  for (size_t i = 0; i < shot.pixels.size(); ++i) {
    if (shot.pixels[i] != black) continue;
    ++across[i % shot.width];
    ++down[i / shot.width];
  }
  for (size_t i = 0; i < shot.pixels.size(); ++i) {
    const auto x = i % shot.width, y = i / shot.width;
    if (shot.pixels[i] != light || across[x] * 3 < shot.height || down[y] * 2 < shot.width) continue;
    ++columns[x % dx];
    ++rows[y % dy];
    ++total;
  }
  if (total < 500) return;
  const auto gap = [&](const auto& counts) {
    const auto n = counts.size();
    size_t where = 0;
    auto sum = [&](size_t i) { return counts[i] + counts[(i + 1) % n]; };
    for (size_t i = 1; i < n; ++i)
      if (sum(i) < sum(where)) where = i;
    return sum(where) * n < total / 2 ? where : n;
  };
  const auto gx = gap(columns), gy = gap(rows);
  if (gx == dx || gy == dy) return;
  using Glyph = std::array<std::uint8_t, dx * dy>;
  std::map<Glyph, size_t> variants;
  Array<size_t> cells;
  for (size_t top = gy; top + dy <= shot.height; top += dy) {
    for (size_t left = (gx + 1) % dx; left + dx <= shot.width; left += dx) {
      if (across[left] * 3 < shot.height || down[top] * 2 < shot.width) continue;
      const size_t start = top * shot.width + left;
      Glyph g{};
      size_t other = 0, lit = 0;
      for (size_t i = 0; i < g.size(); ++i) {
        const auto v = shot.pixels[start + i / dx * shot.width + i % dx];
        if (v != black && v != light) ++other;
        if (v == light) {
          g[i] = ink;
          ++lit;
        }
      }
      if (other > 4 || lit < 2) continue;
      ++variants[g];
      cells.push_back(start);
      if (variants.size() > 512 || cells.size() > 4096) return;
    }
  }
  // Keep the glyphs in the map. Sort at most 512 pointers, retaining
  // the map's lexicographic order for equal frequencies.
  using Entry = decltype(variants)::value_type;
  Array<const Entry*> candidates;
  candidates.reserve(variants.size());
  for (const auto& entry : variants) candidates.push_back(&entry);
  insertionSort(candidates.data(), candidates.size(),
                [](const Entry* a, const Entry* b) { return a->second > b->second; });
  const auto xs = shot.across.samples(width), ys = shot.down.samples(picture.size() / width);
  // Only use output pixels entirely inside this character's rectangle.
  auto interior = [](const Array<int>& samples, size_t begin, size_t size) {
    Array<size_t> where;
    for (size_t i = 0; i < samples.size(); i += 4) {
      if (samples[i] >= static_cast<int>(begin) && samples[i + 3] >= 0 &&
          samples[i + 3] < static_cast<int>(begin + size))
        where.push_back(i);
    }
    return where;
  };
  for (const auto start : cells) {
    const size_t x = start % shot.width, y = start / shot.width;
    const auto col = interior(xs, x, dx), row = interior(ys, y, dy);
    const Glyph* selected = nullptr;
    int best = 7;
    for (const auto* entry : candidates) {
      const auto& g = entry->first;
      int miss = 0;
      for (const auto j : row) {
        for (const auto i : col) {
          int sum = 0;
          for (size_t sx = 0; sx < 4; ++sx) {
            const auto a = static_cast<size_t>(xs[i + sx]) - x;
            int part = 0;
            for (size_t sy = 0; sy < 4; ++sy) part += g[a + (static_cast<size_t>(ys[j + sy]) - y) * dx];
            sum += averageOfFour(part);
          }
          if (averageOfFour(sum) != picture[(j / 4) * width + i / 4]) ++miss;
          if (miss >= best) break;
        }
        if (miss >= best) break;
      }
      if (miss < best) {
        best = miss;
        selected = &g;
      }
      if (!best) break;
    }
    if (selected) {
      for (size_t i = 0; i < selected->size(); ++i)
        shot.pixels[start + i / dx * shot.width + i % dx] = (*selected)[i] ? light : black;
    }
  }
}

class Finder {
 public:
  Finder(const Bytes& picture, size_t width, size_t height)
      : picture_(picture), width_(width), height_(height), solver_(picture, width, height) {}

  std::optional<Screenshot> find();
  std::optional<Screenshot> tryAlternate();

 private:
  // One of the axes of the screenshot, and how many pixels of the picture it is for.
  struct Direction {
    Axis Screenshot::* axis;
    size_t pixels;
  };

  bool findBox();
  /// The shades of areas that have only one.
  Bytes flatShades() const;
  /// Chooses rows where much is going on.
  void chooseSections();

  double costOfSections();
  /// Solves everything again, and keeps the better one.
  void startOver();
  /// Tries places from `from` to `to`, relative to the current one.
  void scan(Direction direction, int from, int to, int step);
  /// Moves and tilts the axis as long as it helps, by less and less. `tryOut` returns the cost.
  void climb(Direction direction, std::initializer_list<int> distances, FunctionRef<double()> tryOut);

  /// Colors that would make wrong pixels right if one of their samples had it, the most useful first.
  Array<std::uint8_t> missingColors() const;
  void addColors(size_t limit, int attempts);
  void dropColors();

  /// How many pixels are wrong, for each one that differs from the one before it. Pixels that
  /// do not have to be right may count or not.
  double shareOfWrong(bool countsIgnored) const;

  const Bytes& picture_;
  const size_t width_;
  const size_t height_;
  const Direction across_{&Screenshot::across, width_};
  const Direction down_{&Screenshot::down, height_};
  ScreenshotSolver solver_;

  Screenshot screenshot_;
  Array<Rows> sections_;
  double cost_ = 0.0;
};

std::optional<Screenshot> Finder::find() {
  if (!findBox()) return std::nullopt;
  const Bytes flat = flatShades();
  screenshot_.palette = flat;
  screenshot_.resizeFor(width_, height_);
  constexpr int kMinSize = 100;
  if (screenshot_.width < kMinSize || screenshot_.height < kMinSize) return std::nullopt;

  // Find out roughly where the samples are.
  constexpr int kHalf = Axis::kUnit / 2;
  solver_.setBeamWidth(12);
  chooseSections();
  cost_ = costOfSections();
  for (const Direction direction : {across_, down_, across_}) scan(direction, -kHalf, kHalf, 25000);
  for (const Direction direction : {down_, across_}) scan(direction, -20000, 20000, 10000);

  const auto solveAll = [&] {
    screenshot_.resizeFor(width_, height_);
    solver_.solve(screenshot_);
    solver_.ignoreHopeless(screenshot_);
    solver_.improve(screenshot_, 3);
    cost_ = solver_.cost(screenshot_);
  };
  solveAll();
  addColors(std::max<size_t>(7, flat.size() + 2), 6);

  // Then more precisely, looking at a few sections only.
  solver_.setBeamWidth(24);
  chooseSections();
  const auto trySections = [&] { return costOfSections(); };
  cost_ = trySections();
  for (const Direction direction : {across_, down_}) climb(direction, {12000, 6000, 3000}, trySections);

  // Now it should be clear which colors there are.
  screenshot_.palette = flat;
  solver_.setBeamWidth(40);
  solveAll();
  addColors(12, 10);
  startOver();
  if (shareOfWrong(false) > 0.25) return std::nullopt;
  const auto tryAll = [&] {
    solver_.improve(screenshot_, 2);
    return solver_.cost(screenshot_);
  };
  for (const Direction direction : {across_, down_}) climb(direction, {6000, 2000}, tryAll);
  startOver();
  addColors(12, 5);
  dropColors();
  solver_.setBeamWidth(100);
  startOver();
  if (shareOfWrong(true) > 0.5) return std::nullopt;
  return screenshot_;
}

// A larger or smaller source grid can have a different sampling period.
// Estimate it independently in each direction, and require agreement.
std::optional<Screenshot> Finder::tryAlternate() {
  if (width_ < 80 || height_ < 80 || width_ > 1024 || height_ > 1024 || !findBox()) return std::nullopt;
  Bytes shades = flatShades();
  const auto ink = inkOnBlack(picture_, width_);
  if (ink && !std::ranges::count(shades, ink)) shades.push_back(ink);
  if (!estimateAxis(picture_, shades, screenshot_.across, width_, 1) ||
      !estimateAxis(picture_, shades, screenshot_.down, height_, width_))
    return std::nullopt;
  const auto step = static_cast<int>(screenshot_.across.step);
  if (std::abs(step - static_cast<int>(screenshot_.down.step)) > 600 || std::abs(step - kStep) < 1000)
    return std::nullopt;
  screenshot_.palette = shades;
  screenshot_.resizeFor(width_, height_);
  solver_.setBeamWidth(18);
  solver_.solve(screenshot_);
  solver_.ignoreHopeless(screenshot_);
  solver_.improve(screenshot_, 1);
  cost_ = solver_.cost(screenshot_);
  if (!ink) {
    addColors(8, 4);
  }
  if (shareOfWrong(false) > 0.25 || shareOfWrong(true) > 0.5) return std::nullopt;
  if (ink) unifyCharacters(screenshot_, picture_, width_, ink);
  return screenshot_;
}

bool Finder::findBox() {
  // The first pixel from an edge that is not white has the start of a line. How dark it is
  // tells how many of its samples are black.
  const auto blackSamples = [](std::uint8_t shade) { return kSamples - (shade + 32) / 64; };
  constexpr size_t kMargin = 4;
  const auto findLines = [&](Axis& axis, size_t pixels, FunctionRef<std::uint8_t(size_t)> shadeAt) {
    size_t first = 0;
    while (first < kMargin && shadeAt(first) == kWhite) ++first;
    size_t last = pixels - 1;
    while (last > pixels - kMargin && shadeAt(last) == kWhite) --last;
    const int atStart = blackSamples(shadeAt(first));
    const int atEnd = blackSamples(shadeAt(last));
    if (first == kMargin || atStart == 0 || atEnd == 0) return false;
    // The lines are three samples thick. If the pixel has fewer of them, the next one has the others.
    axis.boxStart = static_cast<std::uint32_t>(static_cast<int>(first) * kSamples +
                                               (atStart >= 3 ? 1 : kSamples - atStart));
    axis.boxEnd = static_cast<std::uint32_t>(static_cast<int>(last) * kSamples + atEnd - 3);
    axis.offset = Axis::kUnit / 2;
    axis.step = kStep;
    return true;
  };
  if (width_ < 4 * kMargin || height_ < 4 * kMargin) return false;
  return findLines(screenshot_.across, width_,
                   [&](size_t x) { return picture_[height_ / 2 * width_ + x]; }) &&
         findLines(screenshot_.down, height_, [&](size_t y) { return picture_[y * width_ + 2 * kMargin]; });
}

Bytes Finder::flatShades() const {
  constexpr size_t kSize = 3;
  constexpr int kEnough = 40;
  constexpr size_t kMost = 7;
  std::array<int, 256> counts{};
  for (size_t y = 2; y + kSize + 2 < height_; ++y) {
    for (size_t x = 2; x + kSize + 2 < width_; ++x) {
      const std::uint8_t* const corner = &picture_[y * width_ + x];
      bool isFlat = true;
      for (size_t i = 0; i < kSize; ++i) {
        for (size_t j = 0; j < kSize; ++j) isFlat = isFlat && corner[i * width_ + j] == *corner;
      }
      counts[*corner] += isFlat;
    }
  }
  Array<std::pair<int, std::uint8_t>> found;
  for (size_t shade = 0; shade < counts.size(); ++shade) {
    if (counts[shade] >= kEnough) found.emplace_back(-counts[shade], static_cast<std::uint8_t>(shade));
  }
  std::ranges::sort(found);
  Bytes shades = {kWhite, kBlack};
  for (const auto& [count, shade] : found) {
    if (shades.size() < kMost && shade != kWhite && shade != kBlack) shades.push_back(shade);
  }
  return shades;
}

void Finder::chooseSections() {
  constexpr int kSections = 7;
  constexpr int kRows = 12;
  const Array<int> samples = screenshot_.down.samples(height_);
  const auto height = static_cast<int>(screenshot_.height);
  Array<int> changes(screenshot_.height);
  for (size_t y = 0; y < height_; ++y) {
    if (samples[y * kSamples] < 0) continue;
    int& ofRow = changes[static_cast<size_t>(samples[y * kSamples])];
    for (size_t i = y * width_ + 1; i < (y + 1) * width_; ++i)
      ofRow += picture_[i] != picture_[i - 1] && !solver_.isIgnored(i);
  }
  sections_.clear();
  for (int i = 0; i < kSections; ++i) {
    int most = -1;
    int best = 0;
    for (int row = height * i / kSections; row + kRows <= height * (i + 1) / kSections; ++row) {
      int count = 0;
      for (int r = row; r < row + kRows; ++r) count += std::min(changes[static_cast<size_t>(r)], 60);
      if (count > most) {
        most = count;
        best = row;
      }
    }
    if (most >= 0) sections_.push_back({best, best + kRows});
  }
}

double Finder::costOfSections() {
  double cost = 0.0;
  for (const Rows rows : sections_) {
    if (rows.end > static_cast<int>(screenshot_.height)) continue;
    solver_.solve(screenshot_, rows);
    // The first and the last row lack what is next to them.
    cost += solver_.cost(screenshot_, {rows.begin + 1, rows.end - 1});
  }
  return cost;
}

void Finder::startOver() {
  Screenshot old = screenshot_;
  screenshot_.resizeFor(width_, height_);
  solver_.solve(screenshot_);
  solver_.improve(screenshot_, 4);
  const double cost = solver_.cost(screenshot_);
  if (cost <= cost_) {
    cost_ = cost;
  } else {
    screenshot_ = std::move(old);
  }
}

void Finder::scan(Direction direction, int from, int to, int step) {
  Axis& axis = screenshot_.*direction.axis;
  const Axis start = axis;
  Axis best = start;
  for (int distance = from; distance < to; distance += step) {
    axis = moved(start, direction.pixels, distance, 0);
    screenshot_.resizeFor(width_, height_);
    const double cost = costOfSections();
    if (cost >= cost_) continue;
    cost_ = cost;
    best = axis;
  }
  axis = best;
  screenshot_.resizeFor(width_, height_);
}

void Finder::climb(Direction direction, std::initializer_list<int> distances, FunctionRef<double()> tryOut) {
  for (const int distance : distances) {
    // At the edges, a tilt has about the same effect as the distance.
    const int tilt = std::max(1, distance / static_cast<int>(direction.pixels * kSamples / 2));
    const std::array<std::pair<int, int>, 8> moves = {{{distance, 0},
                                                       {-distance, 0},
                                                       {0, tilt},
                                                       {0, -tilt},
                                                       {distance, tilt},
                                                       {-distance, -tilt},
                                                       {distance, -tilt},
                                                       {-distance, tilt}}};
    for (bool isBetter = true; isBetter;) {
      isBetter = false;
      for (const auto& [by, tiltBy] : moves) {
        const Screenshot old = screenshot_;
        Axis& axis = screenshot_.*direction.axis;
        axis = moved(axis, direction.pixels, by, tiltBy);
        if (std::abs(static_cast<int>(axis.step) - kStep) <= kMaxTilt &&
            screenshot_.hasSizeFor(width_, height_)) {
          const double cost = tryOut();
          if (cost < cost_ - kBetter) {
            cost_ = cost;
            isBetter = true;
            break;
          }
        }
        screenshot_ = old;
      }
    }
  }
}

Array<std::uint8_t> Finder::missingColors() const {
  constexpr int kEnough = 8;
  constexpr int kPureVotes = 20;
  const Bytes rendered = render(screenshot_, width_, height_);
  const Array<int> rows = screenshot_.down.samples(height_);
  const Array<int> columns = screenshot_.across.samples(width_);
  std::array<int, 256> votes{};
  for (size_t i = 0; i < picture_.size(); ++i) {
    if (rendered[i] == picture_[i] || solver_.isIgnored(i)) continue;
    const int* const row = &rows[i / width_ * kSamples];
    const int* const column = &columns[i % width_ * kSamples];
    if (row[0] < 0 || row[kSamples - 1] < 0 || column[0] < 0 || column[kSamples - 1] < 0) continue;
    // If all samples are in the same place, that is the color. In lines, it is enough if they are
    // in the same row or column.
    const std::uint8_t shade = picture_[i];
    const auto isLine = [&](size_t step) {
      return picture_[i - step] == shade || picture_[i + step] == shade;
    };
    const bool isOneRow = row[0] == row[kSamples - 1];
    const bool isOneColumn = column[0] == column[kSamples - 1];
    if ((isOneRow && isOneColumn) || (isOneRow && isLine(1)) || (isOneColumn && isLine(width_)))
      votes[shade] += kPureVotes;

    // Try every color in each pixel of the screenshot that has a part in this one.
    std::array<bool, 256> helps{};
    for (int r = row[0]; r <= row[kSamples - 1]; ++r) {
      for (int c = column[0]; c <= column[kSamples - 1]; ++c) {
        for (int other = 0; other < 256; ++other) {
          int sum = 0;
          for (int x = 0; x < kSamples; ++x) {
            int ofColumn = 0;
            for (int y = 0; y < kSamples; ++y) {
              const bool isThisOne = row[y] == r && column[x] == c;
              ofColumn += isThisOne ? other : screenshot_.shadeAt(row[y], column[x]);
            }
            sum += averageOfFour(ofColumn);
          }
          if (averageOfFour(sum) == shade) helps[static_cast<size_t>(other)] = true;
        }
      }
    }
    for (size_t other = 0; other < votes.size(); ++other) votes[other] += helps[other];
  }

  Array<std::pair<int, std::uint8_t>> found;
  for (size_t shade = 0; shade < votes.size(); ++shade) {
    const auto color = static_cast<std::uint8_t>(shade);
    if (votes[shade] >= kEnough &&
        std::ranges::find(screenshot_.palette, color) == screenshot_.palette.end()) {
      found.emplace_back(votes[shade], color);
    }
  }
  std::ranges::sort(found);
  Array<std::uint8_t> colors;
  for (auto it = found.rbegin(); it != found.rend(); ++it) colors.push_back(it->second);
  return colors;
}

void Finder::addColors(size_t limit, int attempts) {
  std::array<bool, 256> isTried{};
  for (bool isBetter = true; isBetter;) {
    isBetter = false;
    for (const std::uint8_t color : missingColors()) {
      if (isTried[color]) continue;
      if (screenshot_.palette.size() >= limit || attempts-- == 0) return;
      isTried[color] = true;
      const Screenshot old = screenshot_;
      screenshot_.palette.push_back(color);
      solver_.improve(screenshot_, 2);
      const double cost = solver_.cost(screenshot_);
      if (cost < cost_ - kWorthAColor) {
        cost_ = cost;
        isBetter = true;
        break;
      }
      screenshot_ = old;
    }
  }
}

void Finder::dropColors() {
  for (size_t i = screenshot_.palette.size(); i-- > 2;) {
    const Screenshot old = screenshot_;
    Bytes& palette = screenshot_.palette;
    const int shade = palette[i];
    palette.erase(palette.begin() + static_cast<std::ptrdiff_t>(i));
    const auto closest =
        std::ranges::min_element(palette, {}, [&](int other) { return std::abs(other - shade); });
    const auto replacement = static_cast<std::uint8_t>(closest - palette.begin());
    for (std::uint8_t& pixel : screenshot_.pixels)
      pixel = pixel == i ? replacement : pixel > i ? pixel - 1 : pixel;
    solver_.improve(screenshot_, 3);
    const double cost = solver_.cost(screenshot_);
    if (cost < cost_ + kWorthAColor) {
      cost_ = cost;
    } else {
      screenshot_ = old;
    }
  }
}

double Finder::shareOfWrong(bool countsIgnored) const {
  const Bytes rendered = render(screenshot_, width_, height_);
  int wrong = 0;
  int changes = 0;
  for (size_t i = 1; i < picture_.size(); ++i) {
    wrong += rendered[i] != picture_[i] && (countsIgnored || !solver_.isIgnored(i));
    changes += picture_[i] != picture_[i - 1];
  }
  return static_cast<double>(wrong) / std::max(changes, 1);
}

}  // namespace

std::optional<Screenshot> findScreenshot(const Bytes& picture, size_t width, size_t height) {
  if (auto found = Finder(picture, width, height).find()) return found;
  return Finder(picture, width, height).tryAlternate();
}

}  // namespace silpack::samba
