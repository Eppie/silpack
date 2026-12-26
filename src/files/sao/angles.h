#pragma once

namespace silpack::sao {

inline constexpr double kPi = 3.14159265358979323846;

/// The sine of an angle from -90 to 90 degrees. Uses basic arithmetic only: the one of the standard
/// library may differ from one system to the next.
inline double sine(double radians) {
  const double square = radians * radians;
  double term = radians;
  double sum = radians;
  for (int n = 2; n <= 20; n += 2) {
    term *= -square / (n * (n + 1));
    sum += term;
  }
  return sum;
}

/// The cosine of an angle from -90 to 90 degrees.
inline double cosine(double radians) { return sine(kPi / 2 - (radians < 0 ? -radians : radians)); }

}  // namespace silpack::sao
