#pragma once

#include <algorithm>
#include <cstddef>
#include <span>
#include <vector>

namespace silpack::xray {

// The pixels coded so far, row by row. Everything is relative to the next pixel. Positions a
// little outside the image are allowed: some pixel nearby stands in for them.
class PixelHistory {
 public:
  explicit PixelHistory(std::size_t width)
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
    return static_cast<float>(sums_[index(up, end)] - sums_[index(up, first - 1)]);
  }

  /// Adds a pixel. True if that was the last one of a row.
  bool add(float pixel) {
    append(pixel);
    if (++x_ < width_) return false;
    for (std::ptrdiff_t i = 0; i < kMargin; ++i) append(pixel);
    const float first = pixels_[index(0, -width_)];
    x_ = 0;
    ++y_;
    startRow(first);
    return true;
  }

  /// Subtracts these from the pixels of the row above.
  void subtractAbove(std::span<const float> changes) {
    const std::size_t start = index(1, -kMargin);
    float* const row = &pixels_[start + kMargin];
    for (std::size_t i = 0; i < changes.size(); ++i) row[i] -= changes[i];
    std::fill_n(row - kMargin, kMargin, row[0]);
    std::fill_n(row + changes.size(), kMargin, row[changes.size() - 1]);
    double sum = 0.0;
    for (std::size_t i = start; i < start + static_cast<std::size_t>(stride_); ++i)
      sums_[i] = sum += pixels_[i];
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
  std::vector<double> sums_;  // of the pixel and all to its left
};

}  // namespace silpack::xray
