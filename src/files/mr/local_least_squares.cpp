#include "files/mr/local_least_squares.h"

#include <algorithm>
#include <cmath>

#include "core/memory.h"
#include "core/model/float32x16.h"
#include "core/team.h"

namespace silpack::mr {
namespace {

constexpr std::size_t kBlockSize = 8;  // pixels, in both directions
constexpr float kKeepPast = 0.8f;      // per slice
constexpr float kBlurPast = 0.3f;      // per block of distance
constexpr float kKeepAcrossSlices = 0.02f;
constexpr float kRidge = 1.0f;           // keeps the weights small where little is known
constexpr float kRelativeRidge = 2e-6f;  // makes up for rounding
constexpr float kMinPivot = 1e-6f;
constexpr std::size_t kTogether = 4;         // columns of a table that are handled at once
constexpr std::size_t kEntriesAtOnce = 128;  // of a table. For a whole row, they fit in the cache

/// to = a + b * factor
void combine(const float* a, const float* b, float factor, float* to, std::size_t size) {
  inVectors(0, size, [=]<typename Floats>(std::size_t i) {
    Floats::load(a + i).plusProduct(Floats::load(b + i), Floats::all(factor)).store(to + i);
  });
}

/// The sums of the products of `x` and each of four columns, from row `begin` to `end`.
Float32x4 productsWith(const float* x, const std::array<const float*, 4>& columns, std::size_t begin,
                       std::size_t end) {
  std::array<Float32x16, 4> wide;
  wide.fill(Float32x16::zero());
  std::size_t i = begin;
  for (; i + Float32x16::kSize <= end; i += Float32x16::kSize) {
    const Float32x16 factors = Float32x16::load(x + i);
    for (std::size_t k = 0; k < 4; ++k)
      wide[k] = wide[k].plusProduct(factors, Float32x16::load(columns[k] + i));
  }
  std::array<Float32x4, 4> totals;
  for (std::size_t k = 0; k < 4; ++k) totals[k] = sumOfQuarters(wide[k]);
  for (; i < end; i += Float32x4::kSize) {
    const Float32x4 factors = Float32x4::load(x + i);
    for (std::size_t k = 0; k < 4; ++k)
      totals[k] = totals[k].plusProduct(factors, Float32x4::load(columns[k] + i));
  }
  return sums(totals[0], totals[1], totals[2], totals[3]);
}

}  // namespace

LocalLeastSquares::LocalLeastSquares(const Options& options, std::size_t width, std::size_t height)
    : neighbors_(options.neighbors),
      inputs_(options.neighbors + WaveForecaster::kForecasts),
      rows_((inputs_ + 1 + 3) / 4 * 4),
      fade_(options.fade),
      shareOfPast_(options.shareOfPast),
      width_(width),
      offsets_(nearestBefore(options.neighbors, width)),
      values_(rows_),
      weights_(rows_),
      blocksAcross_((width + kBlockSize - 1) / kBlockSize),
      blocksDown_((height + kBlockSize - 1) / kBlockSize) {
  for (std::size_t j = 0; j < inputs_; ++j) {
    const std::size_t firstRow = j / 4 * 4;
    starts_.push_back(static_cast<std::ptrdiff_t>(tableSize_) - static_cast<std::ptrdiff_t>(firstRow));
    tableSize_ += rows_ - firstRow;
  }
  above_.resize(tableSize_ * width);
  nearby_.resize(tableSize_ * width);
  left_.resize(tableSize_);
  factor_.resize(tableSize_);
  if (shareOfPast_ > 0.0f) {
    past_.resize(tableSize_ * blocksAcross_ * blocksDown_);
    present_.resize(past_.size());
  }
}

void LocalLeastSquares::beginSlice() {
  for (float& x : above_) x *= kKeepAcrossSlices;
  if (shareOfPast_ == 0.0f) return;
  blurPast();
  combine(present_.data(), past_.data(), kKeepPast, past_.data(), past_.size());
  std::fill(present_.begin(), present_.end(), 0.0f);
}

// Spreads the tables of the finished slice to the blocks around them.
void LocalLeastSquares::blurPast() {
  const auto blurLine = [&](float* first, std::size_t step, std::size_t count) {
    Table forward;
    Table backward(tableSize_);
    forward.assign(first, first + tableSize_);
    forward.resize(count * tableSize_);
    for (std::size_t i = 1; i < count; ++i) {
      combine(first + i * step, &forward[(i - 1) * tableSize_], kBlurPast, &forward[i * tableSize_],
              tableSize_);
    }
    for (std::size_t i = count; i-- > 0;) {
      float* const table = first + i * step;
      for (std::size_t k = 0; k < tableSize_; ++k) {
        const float back = backward[k] * kBlurPast;
        backward[k] = table[k] + back;
        table[k] = forward[i * tableSize_ + k] + back;
      }
    }
  };
  const std::size_t across = tableSize_ * blocksAcross_;
  myTeam().run(present_.size(), [&](std::size_t share, std::size_t shares) {
    const auto [begin, end] = shareOf(blocksDown_, share, shares);
    for (std::size_t y = begin; y < end; ++y) blurLine(&present_[y * across], tableSize_, blocksAcross_);
  });
  myTeam().run(present_.size(), [&](std::size_t share, std::size_t shares) {
    const auto [begin, end] = shareOf(blocksAcross_, share, shares);
    for (std::size_t x = begin; x < end; ++x) blurLine(&present_[x * tableSize_], across, blocksDown_);
  });
}

void LocalLeastSquares::beginRow(std::size_t y) {
  blockRow_ = y / kBlockSize;
  myTeam().run(tableSize_ * width_ / 4, [&](std::size_t share, std::size_t shares) {
    const auto [begin, end] = shareOf(tableSize_, share, shares, kEntriesAtOnce);
    for (std::size_t at = begin; at < end; at += kEntriesAtOnce)
      addUpRow({at, std::min(at + kEntriesAtOnce, end)});
  });
  std::fill(left_.begin(), left_.end(), 0.0f);
}

void LocalLeastSquares::addUpRow(Range entries) {
  const auto [begin, end] = entries;
  const std::size_t size = end - begin;
  const float* const above = &above_[begin];
  float* const nearby = &nearby_[begin];
  std::copy_n(above, size, nearby);
  for (std::size_t x = 1; x < width_; ++x) {
    float* const to = nearby + x * tableSize_;
    combine(above + x * tableSize_, to - tableSize_, fade_, to, size);
  }
  // The same from the right. The table of the column itself must not count twice.
  alignas(kCacheLine) std::array<float, kEntriesAtOnce> right{};
  for (std::size_t x = width_; x-- > 0;) {
    const float* const table = above + x * tableSize_;
    float* const to = nearby + x * tableSize_;
    const float* const past = shareOfPast_ > 0.0f
                                  ? &past_[(blockRow_ * blocksAcross_ + x / kBlockSize) * tableSize_ + begin]
                                  : nullptr;
    inVectors(0, size, [=, &right, fade = fade_, share = shareOfPast_]<typename Floats>(std::size_t i) {
      const Floats faded = Floats::load(&right[i]) * Floats::all(fade);
      const Floats total = Floats::load(to + i) + faded;
      (past ? total.plusProduct(Floats::load(past + i), Floats::all(share)) : total).store(to + i);
      (Floats::load(table + i) + faded).store(&right[i]);
    });
  }
}

void LocalLeastSquares::gather(const float* at, const WaveForecaster::Forecasts& forecasts) {
  // The first four offsets are the pixels to the left, above, and diagonally above.
  const float average = (at[offsets_[0]] + at[offsets_[1]] + at[offsets_[2]] + at[offsets_[3]]) * 0.25f;
  for (std::size_t i = 0; i < neighbors_; ++i) values_[i] = at[offsets_[i]] - average;
  forecast_ = forecasts[0];
  values_[neighbors_] = forecast_ - average;
  for (std::size_t i = 1; i < forecasts.size(); ++i) values_[neighbors_ + i] = forecasts[i] - forecast_;
}

float LocalLeastSquares::predict(const float* at, std::size_t x, const WaveForecaster::Forecasts& forecasts) {
  gather(at, forecasts);
  combine(&nearby_[x * tableSize_], left_.data(), 1.0f, factor_.data(), tableSize_);
  solve();
  float total = 0.0f;
  for (std::size_t i = 0; i < inputs_; ++i) total += weights_[i] * values_[i];
  return total + forecast_;
}

// Splits the table into a triangular one times its mirror image. That turns the search for the
// weights into a series of equations with one unknown each.
void LocalLeastSquares::solve() {
  float* const table = factor_.data();
  // Finish a few columns, then subtract the products of all of them from the columns to the right in
  // one go. This does the same operations as one by one, but moves far less data.
  for (std::size_t first = 0; first < inputs_; first += kTogether) {
    const std::size_t end = std::min(first + kTogether, inputs_);
    std::array<const float*, kTogether> pivots{};
    for (std::size_t j = first; j < end; ++j) {
      float* const pivot = column(table, j);
      pivots[j - first] = pivot;
      const float scale = 1.0f / std::sqrt(std::max(pivot[j] * (1.0f + kRelativeRidge) + kRidge, kMinPivot));
      inVectors(first, rows_, [=]<typename Floats>(std::size_t i) {
        (Floats::load(pivot + i) * Floats::all(scale)).store(pivot + i);
      });
      pivot[j] = scale;
      for (std::size_t k = j + 1; k < end; ++k) {
        float* const to = column(table, k);
        inVectors(first, rows_, [=, factor = -pivot[k]]<typename Floats>(std::size_t i) {
          Floats::load(to + i).plusProduct(Floats::all(factor), Floats::load(pivot + i)).store(to + i);
        });
      }
    }
    // The columns to the right come in groups of four that begin in the same row.
    for (std::size_t group = end; group < inputs_; group += kTogether) {
      subtractProducts(table, pivots, group, std::min(group + kTogether, inputs_));
    }
  }
  backSubstitute();
}

// The last equation has one unknown, and each one before it has one more.
void LocalLeastSquares::backSubstitute() {
  // The row of the pixel itself is on the other side of the equations.
  std::fill(weights_.begin(), weights_.end(), 0.0f);
  weights_[inputs_] = -1.0f;
  for (std::size_t first = (inputs_ - 1) / kTogether * kTogether + kTogether; first > 0;) {
    first -= kTogether;
    // These columns begin in the same row, and what comes after them is known.
    const std::size_t count = std::min(kTogether, inputs_ - first);
    std::array<const float*, kTogether> columns;
    for (std::size_t j = 0; j < kTogether; ++j)
      columns[j] = column(factor_.data(), first + std::min(j, count - 1));
    std::array<float, kTogether> totals;
    productsWith(weights_.data(), columns, first, rows_).store(totals.data());
    for (std::size_t j = count; j-- > 0;) {
      float total = totals[j];
      for (std::size_t i = j + 1; i < count; ++i) total += columns[j][first + i] * weights_[first + i];
      weights_[first + j] = -total * columns[j][first + j];
    }
  }
}

void LocalLeastSquares::subtractProducts(float* table, const std::array<const float*, 4>& pivots,
                                         std::size_t begin, std::size_t end) const {
  const auto [a, b, c, d] = pivots;
  if (end - begin < 4) {
    for (std::size_t k = begin; k < end; ++k) {
      float* const to = column(table, k);
      inVectors(begin, rows_,
                [=, fa = -a[k], fb = -b[k], fc = -c[k], fd = -d[k]]<typename Floats>(std::size_t i) {
                  Floats::load(to + i)
                      .plusProduct(Floats::all(fa), Floats::load(a + i))
                      .plusProduct(Floats::all(fb), Floats::load(b + i))
                      .plusProduct(Floats::all(fc), Floats::load(c + i))
                      .plusProduct(Floats::all(fd), Floats::load(d + i))
                      .store(to + i);
                });
    }
    return;
  }
  std::array<float*, 4> to;
  std::array<std::array<float, 4>, 4> factors;
  for (std::size_t k = 0; k < 4; ++k) {
    to[k] = column(table, begin + k);
    factors[k] = {-a[begin + k], -b[begin + k], -c[begin + k], -d[begin + k]};
  }
  inVectors(begin, rows_, [=]<typename Floats>(std::size_t i) {
    const Floats va = Floats::load(a + i), vb = Floats::load(b + i);
    const Floats vc = Floats::load(c + i), vd = Floats::load(d + i);
    for (std::size_t k = 0; k < 4; ++k) {
      Floats::load(to[k] + i)
          .plusProduct(Floats::all(factors[k][0]), va)
          .plusProduct(Floats::all(factors[k][1]), vb)
          .plusProduct(Floats::all(factors[k][2]), vc)
          .plusProduct(Floats::all(factors[k][3]), vd)
          .store(to[k] + i);
    }
  });
}

// table = table * keep + importance * (products of all pairs)
void LocalLeastSquares::addProducts(float* table, float importance, float keep) const {
  for (std::size_t j = 0; j < inputs_; ++j) {
    float* const to = table + starts_[j];
    const float factor = importance * values_[j];
    inVectors(j / 4 * 4, rows_, [=, values = values_.data()]<typename Floats>(std::size_t i) {
      (Floats::load(to + i) * Floats::all(keep))
          .plusProduct(Floats::all(factor), Floats::load(values + i))
          .store(to + i);
    });
  }
}

void LocalLeastSquares::learn(std::size_t x, float value, float importance) {
  values_[inputs_] = value - forecast_;
  addProducts(left_.data(), importance, fade_);
  addProducts(&above_[x * tableSize_], importance, fade_);
  if (shareOfPast_ > 0.0f) {
    addProducts(&present_[(blockRow_ * blocksAcross_ + x / kBlockSize) * tableSize_], importance, 1.0f);
  }
}

void LocalLeastSquares::skip(std::size_t x) {
  for (float& value : left_) value *= fade_;
  float* const above = &above_[x * tableSize_];
  for (std::size_t i = 0; i < tableSize_; ++i) above[i] *= fade_;
}

}  // namespace silpack::mr
