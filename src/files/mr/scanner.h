#pragma once

#include <array>
#include <cmath>
#include <cstddef>

namespace silpack::mr {

/// Where the slices of a scan were in the magnet, whose center is at 0. The unit is half the width of
/// an image. `y` points from the front to the back, and `z` from the feet to the head.
struct Placement {
  struct Point {
    double y = 0.0;
    double z = 0.0;
  };
  Point top = {-1.0, 0.0};  // of the first slice
  Point down = {2.0, 0.0};  // from there to its bottom
  Point next = {0.0, 0.0};  // from one slice to the next
};

/// Where a pixel comes from. The numbers after the point say how it was interpolated, and that
/// leaves traces.
struct Origin {
  float row = 0.0f;
  float column = 0.0f;
  float rowStretch = 0.0f;  // how much more than usual this changes from one pixel to the next
  float columnStretch = 0.0f;
};

// Knows how a scanner makes its images.
//
// A scanner measures the waves that an image consists of, up to some frequency, and computes the
// image from them. But the image is bent, because the magnets are not perfect. To make up for that,
// the scanner takes each pixel from a slightly different place, and interpolates between the four
// nearest rows and columns there. This class knows those places.
class Scanner {
 public:
  /// The number of rows and columns of the computed image, before it was straightened.
  static constexpr std::size_t kSide = 512;
  /// The computed image has narrower columns than the final one.
  static constexpr float kColumnStep = 4.0f / 3.0f;
  /// The highest frequencies that get measured, in waves per kSide rows or columns.
  static constexpr float kMostWavesDown = 128.0f;
  static constexpr float kMostWavesAcross = 84.0f;
  /// A pixel is the length of a complex number, and noise adds to both of its parts. This is the
  /// average square of what it adds to each.
  static constexpr float kNoise = 38.4f;

  /// The table with the patient is moved so that the middle one of the slices is at the center of the
  /// magnet, whatever `placement` says about that.
  Scanner(const Placement& placement, std::size_t width, std::size_t height, std::size_t slices);

  Origin findOrigin(std::size_t slice, std::size_t y, std::size_t x) const;

  /// How much of a wave is left after the scanner toned down the high frequencies.
  static float strengthOf(float wavesDown, float wavesAcross);
  /// How much is left of a row of the computed image. The first and the last ones fade away.
  static float strengthOfRow(std::size_t row);

 private:
  Placement placement_;
  std::size_t width_;
  std::size_t height_;
};

/// How much a row or column at some distance counts when interpolating.
constexpr float interpolationWeight(float distance) {
  const float d = distance < 0.0f ? -distance : distance;
  if (d < 1.0f) return (d - 2.0f) * d * d + 1.0f;
  if (d < 2.0f) return ((5.0f - d) * d - 8.0f) * d + 4.0f;
  return 0.0f;
}

struct Direction {
  float cosine = 1.0f;
  float sine = 0.0f;
};
/// The direction after this many full turns.
Direction directionAfter(float turns);

/// What a neural network should know about the origin of a pixel. All of it is between -2 and 2.
inline constexpr std::size_t kOriginInputs = 8;
std::array<float, kOriginInputs> describe(const Origin& origin);

}  // namespace silpack::mr
