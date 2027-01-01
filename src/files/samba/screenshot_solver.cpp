#include "files/samba/screenshot_solver.h"

#include <algorithm>
#include <limits>

namespace silpack::samba {
namespace {

using std::size_t;

constexpr int kSamples = Screenshot::kSamplesPerPixel;

// What a wrong pixel costs. This is more than it takes to store one, because where one is
// wrong, others that seem right are too.
constexpr float kWrongPixel = 14.0f;
// Ways that cost this much more than the best one are given up.
constexpr float kMargin = 16.0f;

/// What it costs to store a pixel. Most are the same as the ones next to them.
float costOf(std::uint8_t color, std::uint8_t left, std::uint8_t above) {
  if (color == left && color == above) return 0.05f;
  return color == left || color == above ? 2.0f : 6.0f;
}

/// The average of samples of which the last few show one shade, and the others show another.
int blend(int last, int samples, int before) {
  return averageOfFour(last * samples + before * (kSamples - samples));
}

}  // namespace

ScreenshotSolver::ScreenshotSolver(const Bytes& picture, size_t width, size_t height)
    : picture_(picture), width_(width), height_(height), wrongCosts_(picture.size(), kWrongPixel) {}

ScreenshotSolver::Plan ScreenshotSolver::planFor(const Screenshot& screenshot) const {
  const auto endsOf = [](const Array<int>& samples, size_t count) {
    Array<End> ends(count);
    for (size_t i = 0; i < samples.size(); i += kSamples) {
      const int last = samples[i + kSamples - 1];
      if (samples[i] < 0 || last < 0) continue;
      const auto here = std::count(&samples[i], &samples[i] + kSamples, last);
      ends[static_cast<size_t>(last)] = {static_cast<int>(i / kSamples), static_cast<int>(here),
                                         last - samples[i] == 2};
    }
    return ends;
  };
  Plan plan;
  plan.rowSamples = screenshot.down.samples(height_);
  plan.columnSamples = screenshot.across.samples(width_);
  plan.rows = endsOf(plan.rowSamples, screenshot.height);
  plan.columns = endsOf(plan.columnSamples, screenshot.width);
  return plan;
}

void ScreenshotSolver::solve(Screenshot& screenshot, Rows rows) {
  const Plan plan = planFor(screenshot);
  const Columns all{0, static_cast<int>(screenshot.width)};
  for (int row = rows.begin; row + 1 < rows.end; ++row) solveTwoRows(screenshot, plan, row, false, all);
}

void ScreenshotSolver::solveTwoRows(Screenshot& screenshot, const Plan& plan, int row, bool knowsNext,
                                    Columns columns) {
  // Most screenshots cannot span a third source cell. Keep the extra
  // test out of the inner loop for these.
  if (std::max(screenshot.across.step, screenshot.down.step) > Screenshot::Axis::kUnit / 3)
    solveRows<true>(screenshot, plan, row, knowsNext, columns);
  else
    solveRows<false>(screenshot, plan, row, knowsNext, columns);
}

template <bool MaySpanThree>
void ScreenshotSolver::solveRows(Screenshot& screenshot, const Plan& plan, int row, bool knowsNext,
                                 Columns columns) {
  const auto width = static_cast<int>(screenshot.width);
  const auto colorsOf = [&](int r) { return &screenshot.pixels[static_cast<size_t>(r) * screenshot.width]; };
  std::uint8_t* const upper = colorsOf(row);
  std::uint8_t* const lower = colorsOf(row + 1);
  const std::uint8_t* const above = row > 0 ? colorsOf(row - 1) : nullptr;
  const std::uint8_t* const below =
      knowsNext && row + 2 < static_cast<int>(screenshot.height) ? colorsOf(row + 2) : nullptr;
  const Bytes& shades = screenshot.palette;

  // The rows of the picture that these rows have a part in.
  struct Strip {
    int rowOfLast;  // relative to the upper row, from 0 to 3
    int samples;    // how many are in there
    bool three;
    const std::uint8_t* shades;
    const float* wrongCosts;
  };
  std::array<Strip, MaySpanThree ? 4 : 3> strips;
  size_t stripCount = 0;
  for (int i = 0;
       i < (below ? (MaySpanThree ? 4 : 3) : 2) && static_cast<size_t>(row + i) < screenshot.height; ++i) {
    const End end = plan.rows[static_cast<size_t>(row + i)];
    if (end.pixel < 0 || (i == 3 && !end.three) || (i == 2 && end.samples == kSamples)) continue;
    const size_t start = static_cast<size_t>(end.pixel) * width_;
    strips[stripCount++] = {i, end.samples, end.three, &picture_[start], &wrongCosts_[start]};
  }

  // The columns next to those that we solve take part, with the pixels that they have.
  const int first =
      std::max(columns.begin - (screenshot.across.step > Screenshot::Axis::kUnit / 3 ? 2 : 1), 0);
  const int last =
      std::min(columns.end + (screenshot.across.step > Screenshot::Axis::kUnit / 3 ? 1 : 0), width - 1);
  const auto colorCount = static_cast<int>(shades.size());
  beams_.resize(screenshot.width);
  Array<BeamEntry> found;
  for (int column = first; column <= last; ++column) {
    const auto x = static_cast<size_t>(column);
    const End end = plan.columns[x];
    const std::uint8_t colorAbove = above ? above[x] : 0;
    const Array<BeamEntry>* const before = column > first ? &beams_[x - 1] : nullptr;
    float best = std::numeric_limits<float>::max() / 2;
    found.clear();

    const auto consider = [&](int upperColor, int lowerColor) {
      BeamEntry entry{.upper = static_cast<std::uint8_t>(upperColor),
                      .lower = static_cast<std::uint8_t>(lowerColor)};
      float cost = below && lowerColor != below[x] ? 1.0f : 0.0f;
      const int upperShade = shades[entry.upper];
      const int lowerShade = shades[entry.lower];
      for (size_t i = 0; i < stripCount; ++i) {
        const Strip& strip = strips[i];
        // At steps between 1/3 and 1/2, four samples sometimes span
        // three rows or columns. The middle one then has two samples.
        const auto shadeAt = [&](int r) {
          if (r == 0) return upperShade;
          if (r == 1) return lowerShade;
          return static_cast<int>(shades[colorsOf(row + r)[x]]);
        };
        const int r = strip.rowOfLast;
        const int average = MaySpanThree && strip.three
                                ? averageOfFour(shadeAt(r - 2) + 2 * shadeAt(r - 1) + shadeAt(r))
                            : strip.rowOfLast == 0 ? blend(upperShade, strip.samples, shades[colorAbove])
                            : strip.rowOfLast == 1 ? blend(lowerShade, strip.samples, upperShade)
                                                   : blend(shades[below[x]], strip.samples, lowerShade);
        entry.averages[i] = static_cast<std::int16_t>(average);
        if (end.pixel >= 0 && end.samples == kSamples && average != strip.shades[end.pixel])
          cost += strip.wrongCosts[end.pixel];
      }
      if (!before) {
        entry.cost = cost + (entry.upper == colorAbove ? 0.0f : 3.0f);
      } else {
        // The ways to the column before are sorted, so later ones can only be better by so much.
        entry.cost = std::numeric_limits<float>::max();
        for (size_t i = 0; i < before->size(); ++i) {
          const BeamEntry& previous = (*before)[i];
          float total = previous.cost + cost;
          if (total >= entry.cost || total > best + kMargin) break;
          total += costOf(entry.upper, previous.upper, colorAbove) +
                   0.9f * costOf(entry.lower, previous.lower, entry.upper);
          if (end.pixel >= 0 && end.samples < kSamples) {
            for (size_t j = 0; j < stripCount && total < entry.cost; ++j) {
              const int shade = MaySpanThree && end.three && column > first + 1
                                    ? averageOfFour(entry.averages[j] + 2 * previous.averages[j] +
                                                    beams_[x - 2][previous.backpointer].averages[j])
                                    : blend(entry.averages[j], end.samples, previous.averages[j]);
              if (shade != strips[j].shades[end.pixel]) total += strips[j].wrongCosts[end.pixel];
            }
          }
          if (total >= entry.cost) continue;
          entry.cost = total;
          entry.backpointer = static_cast<std::uint16_t>(i);
        }
      }
      best = std::min(best, entry.cost);
      if (entry.cost <= best + kMargin) found.push_back(entry);
    };

    if (column < columns.begin || column >= columns.end) {
      consider(upper[x], lower[x]);
    } else {
      // Starting with a good one soon rules out most of the others.
      const int likelyUpper = before ? before->front().upper : 0;
      const int likelyLower = before ? before->front().lower : 0;
      consider(likelyUpper, likelyLower);
      for (int i = 0; i < colorCount; ++i) {
        for (int j = 0; j < colorCount; ++j) {
          if (i != likelyUpper || j != likelyLower) consider(i, j);
        }
      }
    }

    Array<BeamEntry>& beam = beams_[x];
    beam.clear();
    // Keep just the cheapest paths. A new path follows earlier paths
    // of equal cost, including at the cutoff when the beam is full.
    for (const auto& entry : found) {
      if (entry.cost > best + kMargin) continue;
      if (beam.size() < beamWidth_)
        beam.push_back(entry);
      else if (beam.empty() || entry.cost >= beam.back().cost)
        continue;
      auto i = beam.size() - 1;
      while (i && entry.cost < beam[i - 1].cost) {
        beam[i] = beam[i - 1];
        --i;
      }
      beam[i] = entry;
    }
  }

  size_t i = 0;
  for (int column = last; column >= first; --column) {
    const auto x = static_cast<size_t>(column);
    const BeamEntry& entry = beams_[x][i];
    upper[x] = entry.upper;
    lower[x] = entry.lower;
    i = entry.backpointer;
  }
}

void ScreenshotSolver::improve(Screenshot& screenshot, int times) {
  constexpr int kAround = 5;  // this many columns get solved again on both sides
  const Plan plan = planFor(screenshot);
  const auto width = static_cast<int>(screenshot.width);
  const auto height = static_cast<int>(screenshot.height);
  for (int time = 0; time < times; ++time) {
    const Array<Array<bool>> suspects = this->suspects(screenshot, plan);
    const auto solveAround = [&](int row) {
      Array<bool> isSuspect(screenshot.width);
      for (int r = std::max(row - 2, 0); r <= std::min(row + 3, height - 1); ++r) {
        const Array<bool>& ofRow = suspects[static_cast<size_t>(r)];
        for (size_t x = 0; x < ofRow.size(); ++x) isSuspect[x] = isSuspect[x] || ofRow[x];
      }
      for (int x = 0; x < width; ++x) {
        if (!isSuspect[static_cast<size_t>(x)]) continue;
        // Suspects that are close to each other belong together.
        int last = x;
        for (int next = x; next < width && next <= last + 2 * kAround; ++next) {
          if (isSuspect[static_cast<size_t>(next)]) last = next;
        }
        solveTwoRows(screenshot, plan, row, true,
                     {std::max(x - kAround, 0), std::min(last + kAround + 1, width)});
        x = last + 2 * kAround;
      }
    };
    if (time % 2 == 0) {
      for (int row = height - 2; row >= 0; --row) solveAround(row);
    } else {
      for (int row = 0; row + 1 < height; ++row) solveAround(row);
    }
  }
}

Array<Array<bool>> ScreenshotSolver::suspects(const Screenshot& screenshot, const Plan& plan) const {
  Array<Array<bool>> suspects(screenshot.height);
  const Bytes rendered = render(screenshot, width_, height_);
  for (size_t i = 0; i < picture_.size(); ++i) {
    if (rendered[i] == picture_[i] || isIgnored(i)) continue;
    const size_t x = i % width_ * kSamples;
    const size_t y = i / width_ * kSamples;
    const int left = plan.columnSamples[x];
    const int right = plan.columnSamples[x + kSamples - 1];
    if (left < 0 || right < 0) continue;
    for (const int row : {plan.rowSamples[y], plan.rowSamples[y + kSamples - 1]}) {
      if (row < 0) continue;
      Array<bool>& ofRow = suspects[static_cast<size_t>(row)];
      ofRow.resize(screenshot.width);
      ofRow[static_cast<size_t>(left)] = ofRow[static_cast<size_t>(right)] = true;
    }
  }
  return suspects;
}

double ScreenshotSolver::cost(const Screenshot& screenshot, Rows rows) const {
  double cost = 0.0;
  for (auto row = static_cast<size_t>(rows.begin); row < static_cast<size_t>(rows.end); ++row) {
    const std::uint8_t* const colors = &screenshot.pixels[row * screenshot.width];
    for (size_t x = 1; x < screenshot.width; ++x) {
      cost += costOf(colors[x], colors[x - 1], row > 0 ? *(colors + x - screenshot.width) : 0);
    }
  }
  const Array<int> samples = screenshot.down.samples(height_);
  const Bytes rendered = render(screenshot, width_, height_);
  for (size_t y = 0; y < height_; ++y) {
    if (samples[y * kSamples] < rows.begin || samples[y * kSamples + kSamples - 1] >= rows.end) continue;
    for (size_t i = y * width_; i < (y + 1) * width_; ++i) {
      if (rendered[i] != picture_[i]) cost += wrongCosts_[i];
    }
  }
  return cost;
}

void ScreenshotSolver::ignoreHopeless(const Screenshot& screenshot) {
  constexpr size_t kReach = 4;
  const Bytes rendered = render(screenshot, width_, height_);
  // How many are wrong above and to the left of a place.
  Array<std::uint32_t> wrong((width_ + 1) * (height_ + 1));
  const auto wrongBefore = [&](size_t x, size_t y) -> std::uint32_t& { return wrong[y * (width_ + 1) + x]; };
  for (size_t y = 0; y < height_; ++y) {
    std::uint32_t ofRow = 0;
    for (size_t x = 0; x < width_; ++x) {
      ofRow += rendered[y * width_ + x] != picture_[y * width_ + x];
      wrongBefore(x + 1, y + 1) = wrongBefore(x + 1, y) + ofRow;
    }
  }
  for (size_t y = 0; y < height_; ++y) {
    const size_t top = y - std::min(y, kReach);
    const size_t bottom = std::min(y + kReach + 1, height_);
    for (size_t x = 0; x < width_; ++x) {
      const size_t left = x - std::min(x, kReach);
      const size_t right = std::min(x + kReach + 1, width_);
      const std::uint32_t count = wrongBefore(right, bottom) + wrongBefore(left, top) -
                                  wrongBefore(left, bottom) - wrongBefore(right, top);
      wrongCosts_[y * width_ + x] = count * 2 > (right - left) * (bottom - top) ? 0.0f : kWrongPixel;
    }
  }
}

}  // namespace silpack::samba
