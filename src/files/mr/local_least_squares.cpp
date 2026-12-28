#include "files/mr/local_least_squares.h"

#include <algorithm>
#include <cmath>

#include "core/model/float16.h"

namespace silpack::mr {
namespace {

constexpr std::size_t kBlockSize = 8;  // pixels, in both directions
constexpr float kKeepPast = 0.8f;      // per slice
constexpr float kBlurPast = 0.3f;      // per block of distance
constexpr float kKeepAcrossSlices = 0.02f;
constexpr float kRidge = 1.0f;           // keeps the weights small where little is known
constexpr float kRelativeRidge = 2e-6f;  // makes up for rounding
constexpr float kMinPivot = 1e-6f;

/// to = a + b * factor
void combine(const float* a, const float* b, float factor, float* to, std::size_t size) {
  inVectors(0, size, [=]<typename Floats>(std::size_t i) {
    Floats::load(a + i).plusProduct(Floats::load(b + i), Floats::all(factor)).store(to + i);
  });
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
  Table forward;
  Table backward(tableSize_);
  const auto blurLine = [&](float* first, std::size_t step, std::size_t count) {
    forward.assign(first, first + tableSize_);
    forward.resize(count * tableSize_);
    for (std::size_t i = 1; i < count; ++i) {
      combine(first + i * step, &forward[(i - 1) * tableSize_], kBlurPast, &forward[i * tableSize_],
              tableSize_);
    }
    std::fill(backward.begin(), backward.end(), 0.0f);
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
  for (std::size_t y = 0; y < blocksDown_; ++y) blurLine(&present_[y * across], tableSize_, blocksAcross_);
  for (std::size_t x = 0; x < blocksAcross_; ++x) blurLine(&present_[x * tableSize_], across, blocksDown_);
}

void LocalLeastSquares::beginRow(std::size_t y) {
  blockRow_ = y / kBlockSize;
  std::copy_n(above_.begin(), tableSize_, nearby_.begin());
  for (std::size_t x = 1; x < width_; ++x) {
    float* const to = &nearby_[x * tableSize_];
    combine(&above_[x * tableSize_], to - tableSize_, fade_, to, tableSize_);
  }
  // The same from the right. The table of the column itself must not count twice.
  std::vector<float>& right = factor_;
  std::fill(right.begin(), right.end(), 0.0f);
  for (std::size_t x = width_; x-- > 0;) {
    const float* const table = &above_[x * tableSize_];
    float* const to = &nearby_[x * tableSize_];
    inVectors(0, tableSize_, [=, &right, fade = fade_]<typename Floats>(std::size_t i) {
      const Floats faded = Floats::load(&right[i]) * Floats::all(fade);
      (Floats::load(to + i) + faded).store(to + i);
      (Floats::load(table + i) + faded).store(&right[i]);
    });
  }
  if (shareOfPast_ > 0.0f) {
    for (std::size_t x = 0; x < width_; ++x) {
      const float* const past = &past_[(blockRow_ * blocksAcross_ + x / kBlockSize) * tableSize_];
      float* const to = &nearby_[x * tableSize_];
      combine(to, past, shareOfPast_, to, tableSize_);
    }
  }
  std::fill(left_.begin(), left_.end(), 0.0f);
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
  constexpr std::size_t kColumns = 4;
  for (std::size_t first = 0; first < inputs_; first += kColumns) {
    const std::size_t end = std::min(first + kColumns, inputs_);
    std::array<const float*, kColumns> pivots{};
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
    for (std::size_t group = end; group < inputs_; group += kColumns) {
      subtractProducts(table, pivots, group, std::min(group + kColumns, inputs_));
    }
  }
  for (std::size_t j = inputs_; j-- > 0;) {
    const float* const values = column(table, j);
    float rest = values[inputs_];
    for (std::size_t i = j + 1; i < inputs_; ++i) rest -= values[i] * weights_[i];
    weights_[j] = rest * values[j];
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
