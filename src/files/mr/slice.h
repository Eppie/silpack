#pragma once

#include <algorithm>
#include <cstddef>
#include <vector>

namespace silpack::mr {

// One number per pixel of an image, with a border of zeros so that every pixel has neighbors.
class Slice {
 public:
  static constexpr std::size_t kBorder = 16;

  Slice(std::size_t width, std::size_t height)
      : stride_(width + 2 * kBorder), values_(stride_ * (height + kBorder)) {}

  float* row(std::size_t y) { return &values_[(y + kBorder) * stride_ + kBorder]; }
  const float* row(std::size_t y) const { return &values_[(y + kBorder) * stride_ + kBorder]; }

 private:
  std::size_t stride_;
  std::vector<float> values_;
};

/// A pixel near another one.
struct Place {
  int up = 0;
  int right = 0;
};

/// The nearest `count` pixels that come before a pixel, nearest first.
inline std::vector<Place> nearestPlaces(std::size_t count) {
  constexpr int kReach = static_cast<int>(Slice::kBorder);
  std::vector<Place> places;
  for (int up = 0; up <= kReach; ++up) {
    for (int right = -kReach; right <= (up == 0 ? -1 : kReach); ++right) places.push_back({up, right});
  }
  const auto distance = [](const Place& p) { return p.up * p.up + p.right * p.right; };
  std::stable_sort(places.begin(), places.end(),
                   [&](const Place& a, const Place& b) { return distance(a) < distance(b); });
  places.resize(count);
  return places;
}

/// The same as offsets in memory, for an image that is `width` pixels wide.
inline std::vector<std::ptrdiff_t> nearestBefore(std::size_t count, std::size_t width) {
  const auto stride = static_cast<std::ptrdiff_t>(width + 2 * Slice::kBorder);
  std::vector<std::ptrdiff_t> offsets;
  for (const auto [up, right] : nearestPlaces(count)) offsets.push_back(right - up * stride);
  return offsets;
}

}  // namespace silpack::mr
