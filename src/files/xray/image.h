#pragma once

#include <algorithm>
#include <cstddef>
#include <vector>

namespace silpack::xray {

// The pixels coded so far, row by row. Everything is relative to the next pixel. Positions a
// little outside the image are allowed: some pixel nearby stands in for them.
class Image {
 public:
  explicit Image(std::size_t width)
      : width_(static_cast<std::ptrdiff_t>(width)), stride_(width_ + 2 * kMargin) {
    startRow(0.0f);
  }

  std::size_t x() const { return static_cast<std::size_t>(x_); }
  std::size_t y() const { return static_cast<std::size_t>(y_); }

  /// The pixel that is `up` rows above the next one, and `right` columns to the right of it.
  float at(std::ptrdiff_t up, std::ptrdiff_t right) const {
    return isUnknown(up) ? last() : pixels_[index(up, right)];
  }

  /// The sum of the pixels in a part of a row.
  float sum(std::ptrdiff_t up, std::ptrdiff_t first, std::ptrdiff_t end) const {
    if (isUnknown(up)) return last() * static_cast<float>(end - first + 1);
    return sums_[index(up, end)] - sums_[index(up, first - 1)];
  }

  void add(float pixel) {
    append(pixel);
    if (++x_ < width_) return;
    for (std::ptrdiff_t i = 0; i < kMargin; ++i) append(pixel);
    const float first = pixels_[index(0, -width_)];
    x_ = 0;
    ++y_;
    startRow(first);
  }

 private:
  static constexpr std::ptrdiff_t kMargin = 32;  // columns on each side

  bool isUnknown(std::ptrdiff_t up) const { return y_ == 0 && up > 0; }
  float last() const { return pixels_[index(0, -1)]; }

  std::size_t index(std::ptrdiff_t up, std::ptrdiff_t right) const {
    return static_cast<std::size_t>(std::max<std::ptrdiff_t>(y_ - up, 0) * stride_ + kMargin + x_ + right);
  }

  void startRow(float margin) {
    sums_.push_back(margin);
    pixels_.push_back(margin);
    for (std::ptrdiff_t i = 1; i < kMargin; ++i) append(margin);
  }
  void append(float pixel) {
    pixels_.push_back(pixel);
    sums_.push_back(sums_.back() + pixel);
  }

  std::ptrdiff_t width_;
  std::ptrdiff_t stride_;
  std::ptrdiff_t x_ = 0;
  std::ptrdiff_t y_ = 0;
  std::vector<float> pixels_;
  std::vector<float> sums_;  // of the pixel and all to its left. These are whole numbers and stay exact
};

}  // namespace silpack::xray
