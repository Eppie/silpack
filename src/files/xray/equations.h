#pragma once

#include <array>
#include <cstddef>
#include <vector>

namespace silpack::xray {

// Least squares: finds the weights with which a sum of terms comes closest to a target, given
// many examples. All that has to be remembered of the examples are the sums of the products of
// every two terms, and of every term with the target. An array of size() floats holds these
// sums. They can be added up and scaled like any other numbers.
//
// An example is an array of width() floats: the terms, then the target, then zeros.
class Equations {
 public:
  static constexpr std::size_t kBatch = 4;  // examples are added this many at a time

  explicit Equations(std::size_t terms);

  std::size_t terms() const { return terms_; }
  std::size_t width() const { return width_; }
  std::size_t size() const { return size_; }

  void add(std::array<const float*, kBatch> examples, std::array<float, kBatch> importance,
           float* sums) const;

  /// The `ridge` pulls the weights toward 0, as if there were that many examples for it.
  void solve(const float* sums, float ridge, float* weights);

 private:
  // Only the products of a term with later ones are stored. Each row starts at a multiple of
  // four, so that four numbers can be handled at once.
  static std::size_t rowStart(std::size_t row) { return row / 4 * 4; }

  std::size_t terms_;
  std::size_t width_;
  std::size_t size_ = 0;
  std::vector<std::size_t> rows_;  // where each row would have its column 0
  std::vector<float> scratch_;
};

/// The sum of the products of two arrays. The size must be a multiple of 4.
float dotProduct(const float* a, const float* b, std::size_t size);

}  // namespace silpack::xray
