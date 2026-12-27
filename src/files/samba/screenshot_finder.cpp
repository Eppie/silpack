#include "files/samba/screenshot_finder.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <initializer_list>
#include <utility>
#include <vector>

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

class Finder {
 public:
  Finder(const Bytes& picture, size_t width, size_t height)
      : picture_(picture), width_(width), height_(height), solver_(picture, width, height) {}

  std::optional<Screenshot> find();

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
  void climb(Direction direction, std::initializer_list<int> distances, const std::function<double()>& tryOut);

  /// Colors that would make wrong pixels right if one of their samples had it, the most useful first.
  std::vector<std::uint8_t> missingColors() const;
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
  std::vector<Rows> sections_;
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
  solver_.setEffort(12);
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
  solver_.setEffort(24);
  chooseSections();
  const auto trySections = [&] { return costOfSections(); };
  cost_ = trySections();
  for (const Direction direction : {across_, down_}) climb(direction, {12000, 6000, 3000}, trySections);

  // Now it should be clear which colors there are.
  screenshot_.palette = flat;
  solver_.setEffort(40);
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
  solver_.setEffort(100);
  startOver();
  if (shareOfWrong(true) > 0.5) return std::nullopt;
  return screenshot_;
}

bool Finder::findBox() {
  // The first pixel from an edge that is not white has the start of a line. How dark it is
  // tells how many of its samples are black.
  const auto blackSamples = [](std::uint8_t shade) { return kSamples - (shade + 32) / 64; };
  constexpr size_t kMargin = 4;
  const auto findLines = [&](Axis& axis, size_t pixels, const std::function<std::uint8_t(size_t)>& shadeAt) {
    size_t first = 0;
    while (first < kMargin && shadeAt(first) == kWhite) ++first;
    size_t last = pixels - 1;
    while (last > pixels - kMargin && shadeAt(last) == kWhite) --last;
    const int atStart = blackSamples(shadeAt(first));
    const int atEnd = blackSamples(shadeAt(last));
    if (first == kMargin || atStart == 0 || atEnd == 0) return false;
    // The lines are three samples thick. If the pixel has fewer of them, the next one has the others.
    axis.boxStart = static_cast<std::uint32_t>(static_cast<int>(first) * kSamples + (atStart >= 3 ? 1 : kSamples - atStart));
    axis.boxEnd = static_cast<std::uint32_t>(static_cast<int>(last) * kSamples + atEnd - 3);
    axis.offset = Axis::kUnit / 2;
    axis.step = kStep;
    return true;
  };
  if (width_ < 4 * kMargin || height_ < 4 * kMargin) return false;
  return findLines(screenshot_.across, width_, [&](size_t x) { return picture_[height_ / 2 * width_ + x]; }) &&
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
  std::vector<std::pair<int, std::uint8_t>> found;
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
  const std::vector<int> samples = screenshot_.down.samples(height_);
  const auto height = static_cast<int>(screenshot_.height);
  std::vector<int> changes(screenshot_.height);
  for (size_t y = 0; y < height_; ++y) {
    if (samples[y * kSamples] < 0) continue;
    int& ofRow = changes[static_cast<size_t>(samples[y * kSamples])];
    for (size_t i = y * width_ + 1; i < (y + 1) * width_; ++i) ofRow += picture_[i] != picture_[i - 1] && !solver_.isIgnored(i);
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

void Finder::climb(Direction direction, std::initializer_list<int> distances, const std::function<double()>& tryOut) {
  for (const int distance : distances) {
    // At the edges, a tilt has about the same effect as the distance.
    const int tilt = std::max(1, distance / static_cast<int>(direction.pixels * kSamples / 2));
    const std::array<std::pair<int, int>, 8> moves = {{{distance, 0}, {-distance, 0}, {0, tilt}, {0, -tilt},
                                                       {distance, tilt}, {-distance, -tilt}, {distance, -tilt}, {-distance, tilt}}};
    for (bool isBetter = true; isBetter;) {
      isBetter = false;
      for (const auto& [by, tiltBy] : moves) {
        const Screenshot old = screenshot_;
        Axis& axis = screenshot_.*direction.axis;
        axis = moved(axis, direction.pixels, by, tiltBy);
        if (std::abs(static_cast<int>(axis.step) - kStep) <= kMaxTilt && screenshot_.hasSizeFor(width_, height_)) {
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

std::vector<std::uint8_t> Finder::missingColors() const {
  constexpr int kEnough = 8;
  constexpr int kPureVotes = 20;
  const Bytes rendered = render(screenshot_, width_, height_);
  const std::vector<int> rows = screenshot_.down.samples(height_);
  const std::vector<int> columns = screenshot_.across.samples(width_);
  std::array<int, 256> votes{};
  for (size_t i = 0; i < picture_.size(); ++i) {
    if (rendered[i] == picture_[i] || solver_.isIgnored(i)) continue;
    const int* const row = &rows[i / width_ * kSamples];
    const int* const column = &columns[i % width_ * kSamples];
    if (row[0] < 0 || row[kSamples - 1] < 0 || column[0] < 0 || column[kSamples - 1] < 0) continue;
    // If all samples are in the same place, that is the color. In lines, it is enough if they are
    // in the same row or column.
    const std::uint8_t shade = picture_[i];
    const auto isLine = [&](size_t step) { return picture_[i - step] == shade || picture_[i + step] == shade; };
    const bool isOneRow = row[0] == row[kSamples - 1];
    const bool isOneColumn = column[0] == column[kSamples - 1];
    if ((isOneRow && isOneColumn) || (isOneRow && isLine(1)) || (isOneColumn && isLine(width_))) votes[shade] += kPureVotes;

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

  std::vector<std::pair<int, std::uint8_t>> found;
  for (size_t shade = 0; shade < votes.size(); ++shade) {
    const auto color = static_cast<std::uint8_t>(shade);
    if (votes[shade] >= kEnough && std::ranges::find(screenshot_.palette, color) == screenshot_.palette.end()) {
      found.emplace_back(votes[shade], color);
    }
  }
  std::ranges::sort(found, std::greater<>());
  std::vector<std::uint8_t> colors;
  for (const auto& [count, color] : found) colors.push_back(color);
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
    const auto closest = std::ranges::min_element(palette, {}, [&](int other) { return std::abs(other - shade); });
    const auto replacement = static_cast<std::uint8_t>(closest - palette.begin());
    for (std::uint8_t& pixel : screenshot_.pixels) pixel = pixel == i ? replacement : pixel > i ? pixel - 1 : pixel;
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
  return Finder(picture, width, height).find();
}

}  // namespace silpack::samba
