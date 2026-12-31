#pragma once

#include <cmath>
#include <cstddef>

#include "core/array.h"

namespace silpack::xray {

struct Complex {
  double re = 0.0;
  double im = 0.0;

  Complex conjugate() const { return {re, -im}; }
};

inline Complex operator+(Complex a, Complex b) { return {a.re + b.re, a.im + b.im}; }
inline Complex operator*(Complex a, double b) { return {a.re * b, a.im * b}; }
inline Complex operator*(Complex a, Complex b) {
  return {a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re};
}

// The cosine and sine of the angles that divide a full turn into equal steps. Found with nothing
// but basic arithmetic, so they are the same on every computer.
class Circle {
 public:
  explicit Circle(std::size_t steps) : points_(steps) {
    const double angle = 6.283185307179586 / static_cast<double>(steps);
    const double square = angle * angle;
    const double sine = angle * (1.0 - square / 6.0 * (1.0 - square / 20.0));
    const Complex turn = {std::sqrt(1.0 - sine * sine), sine};
    points_[0] = {1.0, 0.0};
    for (std::size_t i = 1; i < steps; ++i) points_[i] = points_[i - 1] * turn;
  }

  std::size_t steps() const { return points_.size(); }
  /// Any number of turns is fine.
  Complex operator[](std::size_t step) const { return points_[step % points_.size()]; }

  /// The step after this many turns, forgetting the full ones.
  std::size_t stepAfter(double turns) const {
    return static_cast<std::size_t>((turns - std::floor(turns)) * static_cast<double>(steps())) % steps();
  }

 private:
  Array<Complex> points_;
};

}  // namespace silpack::xray
