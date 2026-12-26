#include "files/xray/equations.h"

#include <algorithm>
#include <cmath>

#include "core/model/float4.h"

namespace silpack::xray {
namespace {

constexpr float kMinPivot = 1e-3f;

/// to += a * from, for four rows at once.
void addRows(std::array<const float*, 4> from, std::array<float, 4> a, std::size_t begin, std::size_t end,
             float* to) {
  const Float4 a0 = Float4::all(a[0]), a1 = Float4::all(a[1]), a2 = Float4::all(a[2]), a3 = Float4::all(a[3]);
  for (std::size_t i = begin; i < end; i += 4) {
    Float4::load(to + i)
        .plusProduct(a0, Float4::load(from[0] + i))
        .plusProduct(a1, Float4::load(from[1] + i))
        .plusProduct(a2, Float4::load(from[2] + i))
        .plusProduct(a3, Float4::load(from[3] + i))
        .store(to + i);
  }
}

}  // namespace

float dotProduct(const float* a, const float* b, std::size_t size) {
  Float4 sum0 = Float4::zero(), sum1 = sum0;
  std::size_t i = 0;
  for (; i + 8 <= size; i += 8) {
    sum0 = sum0.plusProduct(Float4::load(a + i), Float4::load(b + i));
    sum1 = sum1.plusProduct(Float4::load(a + i + 4), Float4::load(b + i + 4));
  }
  if (i < size) sum0 = sum0.plusProduct(Float4::load(a + i), Float4::load(b + i));
  std::array<float, 4> sums;
  (sum0 + sum1).store(sums.data());
  return (sums[0] + sums[1]) + (sums[2] + sums[3]);
}

Equations::Equations(std::size_t terms) : terms_(terms), width_((terms + 1 + 3) / 4 * 4) {
  for (std::size_t i = 0; i < terms; ++i) {
    rows_.push_back(size_ - rowStart(i));
    size_ += width_ - rowStart(i);
  }
  scratch_.resize(size_);
}

void Equations::add(std::array<const float*, kBatch> examples, std::array<float, kBatch> importance,
                    float* sums) const {
  for (std::size_t i = 0; i < terms_; ++i) {
    addRows(examples,
            {importance[0] * examples[0][i], importance[1] * examples[1][i], importance[2] * examples[2][i],
             importance[3] * examples[3][i]},
            rowStart(i), width_, sums + rows_[i]);
  }
}

// Cholesky decomposition: subtracts multiples of each row from those below, so that every
// equation has one unknown less than the one before.
void Equations::solve(const float* sums, float ridge, float* weights) {
  float* const s = scratch_.data();
  std::copy_n(sums, size_, s);
  for (std::size_t i = 0; i < terms_; ++i) s[rows_[i] + i] += ridge;

  for (std::size_t block = 0; block < terms_; block += 4) {
    const std::size_t blockEnd = std::min(block + 4, terms_);
    for (std::size_t i = block; i < blockEnd; ++i) {
      float* const row = s + rows_[i];
      for (std::size_t k = block; k < i; ++k) {
        const float* const above = s + rows_[k];
        const float factor = -above[i];
        for (std::size_t j = i; j < width_; ++j) row[j] = std::fma(factor, above[j], row[j]);
      }
      const float scale = 1.0f / std::sqrt(std::max(row[i], kMinPivot));
      for (std::size_t j = i; j < width_; ++j) row[j] *= scale;
    }
    if (blockEnd < block + 4) break;
    const std::array<const float*, 4> above = {s + rows_[block], s + rows_[block + 1], s + rows_[block + 2],
                                               s + rows_[block + 3]};
    for (std::size_t i = blockEnd; i < terms_; ++i) {
      addRows(above, {-above[0][i], -above[1][i], -above[2][i], -above[3][i]}, rowStart(i), width_,
              s + rows_[i]);
    }
  }

  for (std::size_t i = terms_; i-- > 0;) {
    const float* const row = s + rows_[i];
    float left = row[terms_];
    std::size_t j = i + 1;
    for (; j < terms_ && j % 4 != 0; ++j) left -= row[j] * weights[j];
    const std::size_t whole = j < terms_ ? (terms_ - j) / 4 * 4 : 0;
    left -= dotProduct(row + j, weights + j, whole);
    for (j += whole; j < terms_; ++j) left -= row[j] * weights[j];
    weights[i] = left / std::max(row[i], kMinPivot);
  }
}

}  // namespace silpack::xray
