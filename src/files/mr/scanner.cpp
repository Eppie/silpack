#include "files/mr/scanner.h"

#include <algorithm>

#include "core/model/stretch_squash.h"

namespace silpack::mr {
namespace {

// How far the magnets bend the image: the coefficients of the polynomials of third and fifth
// degree that a magnetic field can consist of.
constexpr float kThirdAcross = 0.0202f;
constexpr float kThirdDown = 0.01926f;
constexpr float kThirdAlong = -0.00293f;
constexpr float kFifth = -0.00179f;
constexpr float kScaleDown = 0.000066f;
constexpr float kShiftDown = 0.005f;

// The high frequencies are toned down outside of an ellipse.
constexpr float kFlattening = 1.58f;
constexpr float kRadius = 145.0f;
constexpr float kSoftness = 9.0f;

// The image fades away at the top and at the bottom.
constexpr float kFadeWidth = 8.9f;
constexpr float kFadeSoftness = 3.4f;

constexpr float kStretchScale = 20.0f;  // for the inputs of networks

}  // namespace

Scanner::Scanner(const Placement& placement, std::size_t width, std::size_t height, std::size_t slices)
    : placement_(placement), width_(width), height_(height) {
  const auto steps = static_cast<double>(slices) - 1.0;
  placement_.top.z = -0.5 * (steps * placement.next.z + placement.down.z);
}

Origin Scanner::findOrigin(std::size_t slice, std::size_t y, std::size_t x) const {
  constexpr float kHalfSide = static_cast<float>(kSide / 2);
  const auto number = [](std::size_t n) { return static_cast<float>(n); };
  const float right = number(x) / number(width_ / 2) - 1.0f;
  const float below = number(y) / number(height_ / 2) - 1.0f;

  // The place in the magnet.
  const auto [top, down, next] = placement_;
  const auto along = [&](double Placement::Point::* axis) {
    const double middle = top.*axis + static_cast<double>(slice) * (next.*axis) + 0.5 * (down.*axis);
    return static_cast<float>(middle + static_cast<double>(below) * 0.5 * (down.*axis));
  };
  const float v = along(&Placement::Point::y) + kShiftDown;
  const float w = along(&Placement::Point::z);
  const float cosine = static_cast<float>(down.y * 0.5);
  const float sine = static_cast<float>(down.z * 0.5);

  // The shifts in all directions, and how fast they change.
  const float r = right * right + v * v;
  const float ww = w * w;
  const float third = r - 4.0f * ww;
  const float fifth = r * r - 12.0f * r * ww + 8.0f * ww * ww;
  const float fifthByR = 2.0f * r - 12.0f * ww;
  const float across = kThirdAcross * third + kFifth * fifth;
  const float acrossByR = kThirdAcross + kFifth * fifthByR;
  const float downward = kThirdDown * third + kFifth * fifth;
  const float downwardByR = kThirdDown + kFifth * fifthByR;
  const float downwardByW = -8.0f * kThirdDown * w + kFifth * (32.0f * ww - 24.0f * r) * w;

  Origin origin;
  const float shiftDown =
      cosine * v * downward + sine * kThirdAlong * w * (2.0f * ww - 3.0f * r) + kScaleDown * below;
  origin.row = (below + 1.0f + shiftDown) * kHalfSide;
  origin.rowStretch =
      cosine * (cosine * (downward + 2.0f * v * v * downwardByR) + sine * v * downwardByW) + kScaleDown;
  origin.column = ((right + right * across) * kColumnStep + 1.0f) * kHalfSide;
  origin.columnStretch = across + 2.0f * right * right * acrossByR;
  return origin;
}

float Scanner::strengthOf(float wavesDown, float wavesAcross) {
  const float across = wavesAcross * kFlattening;
  const float distance = std::sqrt(across * across + wavesDown * wavesDown);
  return squash((kRadius - distance) / kSoftness);
}

float Scanner::strengthOfRow(std::size_t row) {
  const auto fade = [](std::size_t fromEdge) {
    // At 18 the result has already rounded to 1. Keep the argument inside the
    // supported range of the exponential even at the far edge of the image.
    return squash(std::min((static_cast<float>(fromEdge) - kFadeWidth) / kFadeSoftness, 18.0f));
  };
  return fade(row) * fade(kSide - 1 - row);
}

Direction directionAfter(float turns) {
  // Fold everything into a quarter turn around 0, where a short series is enough.
  const auto sineAfter = [](float t) {
    t -= std::floor(t + 0.5f);
    if (t > 0.25f) t = 0.5f - t;
    if (t < -0.25f) t = -0.5f - t;
    const float a = t * 6.28318531f;
    const float s = a * a;
    return a * (1.0f + s * (-1.0f / 6 + s * (1.0f / 120 + s * (-1.0f / 5040 + s * (1.0f / 362880)))));
  };
  return {sineAfter(turns + 0.25f), sineAfter(turns)};
}

std::array<float, kOriginInputs> describe(const Origin& origin) {
  const auto [cosine, sine] = directionAfter(origin.row);
  const auto [columnCosine, columnSine] = directionAfter(origin.column);
  return {cosine,
          sine,
          cosine * cosine - sine * sine,
          2.0f * sine * cosine,
          origin.rowStretch * kStretchScale,
          columnCosine,
          columnSine,
          origin.columnStretch * kStretchScale};
}

}  // namespace silpack::mr
