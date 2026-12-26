#pragma once

#include <cstddef>
#include <vector>

namespace silpack::xray {

// The average of a number that comes with every pixel, over the pixels coded so far. The
// closer a pixel, the more it counts: each column or row of distance takes some of its weight.
class LocalAverage {
 public:
  /// The part of the weight that is left after one column, and after one row.
  LocalAverage(std::size_t width, float keepColumn, float keepRow)
      : keepColumn_(keepColumn), keepRow_(keepRow), row_(width), above_(width) {}

  /// The average around the next pixel. It starts from `usual`, which counts as much as
  /// `examples` pixels.
  float at(std::size_t x, float usual, float examples) const {
    const Sum sum = above_[x] + left_;
    return (sum.total + usual * examples) / (sum.weight + examples);
  }

  void add(std::size_t x, float value) {
    row_[x] = value;
    left_ = (left_ + Sum{value, 1.0f}) * keepColumn_;
    if (x + 1 == row_.size()) endRow();
  }

 private:
  struct Sum {
    float total = 0.0f;
    float weight = 0.0f;
    Sum operator+(Sum other) const { return {total + other.total, weight + other.weight}; }
    Sum operator*(float factor) const { return {total * factor, weight * factor}; }
  };

  void endRow() {
    Sum sum;
    for (std::size_t x = 0; x < row_.size(); ++x) {
      sum = sum * keepColumn_ + Sum{row_[x], 1.0f};
      above_[x] = above_[x] + sum;
    }
    sum = {};
    for (std::size_t x = row_.size(); x-- > 0;) {
      above_[x] = (above_[x] + sum) * keepRow_;
      sum = (sum + Sum{row_[x], 1.0f}) * keepColumn_;
    }
    left_ = {};
  }

  float keepColumn_;
  float keepRow_;
  std::vector<float> row_;
  std::vector<Sum> above_;  // from all earlier rows
  Sum left_;                // from this row
};

}  // namespace silpack::xray
