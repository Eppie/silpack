#include "files/mr/simulated_scan.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <random>
#include <utility>

#include "core/model/stretch_squash.h"

namespace silpack::mr {
namespace {

constexpr std::size_t kSide = SimulatedScan::kSide;

// Half of the images have a signal. It is like the noise, but stronger the lower the frequency.
constexpr float kMinSignal = 0.5f;
constexpr float kSignalRange = 4.1f;  // as a logarithm
constexpr float kMinBend = 6.0f;      // the frequency from which it gets weaker
constexpr float kBendRange = 2.3f;

struct Complex {
  float real = 0.0f;
  float imaginary = 0.0f;

  Complex operator+(Complex other) const { return {real + other.real, imaginary + other.imaginary}; }
  Complex operator-(Complex other) const { return {real - other.real, imaginary - other.imaginary}; }
  Complex operator*(Complex other) const {
    return {real * other.real - imaginary * other.imaginary, real * other.imaginary + imaginary * other.real};
  }
};
using Waves = std::vector<Complex>;  // kSide rows and columns

/// Pseudo-random numbers from 0 to 1. Adjacent draws set adjacent Fourier coefficients, so
/// correlations between them would create spurious features in the image.
class Random {
 public:
  explicit Random(std::uint64_t seed) : engine_(seed) {}
  float next() { return static_cast<float>(engine_() >> 40) * (1.0f / (1 << 24)); }

 private:
  std::mt19937_64 engine_;
};

/// How strong each frequency gets, from 0 up. The highest ones are not measured.
std::vector<float> findStrengths(float signal, float bend) {
  constexpr std::size_t kDown = static_cast<std::size_t>(Scanner::kMostWavesDown);
  constexpr std::size_t kAcross = static_cast<std::size_t>(Scanner::kMostWavesAcross);
  std::vector<float> noises(kSide * kSide);
  std::vector<float> signals(kSide * kSide);
  float totalNoise = 0.0f;
  float totalSignal = 0.0f;
  for (std::size_t y = 0; y < kSide; ++y) {
    // The second half of the rows and columns stands for negative frequencies.
    const std::size_t down = std::min(y, kSide - y);
    for (std::size_t x = 0; x < kSide; ++x) {
      const std::size_t across = std::min(x, kSide - x);
      if (down > kDown || across > kAcross) continue;
      const auto wavesDown = static_cast<float>(down);
      const auto wavesAcross = static_cast<float>(across);
      const float strength = Scanner::strengthOf(wavesDown, wavesAcross);
      const float v = wavesDown / bend;
      const float u = wavesAcross * Scanner::kColumnStep / bend;
      const float falloff = 1.0f / (1.0f + u * u + v * v);
      const std::size_t i = y * kSide + x;
      noises[i] = strength * strength;
      signals[i] = noises[i] * falloff * falloff;
      totalNoise += noises[i];
      totalSignal += signals[i];
    }
  }
  for (std::size_t i = 0; i < noises.size(); ++i) {
    noises[i] =
        std::sqrt(noises[i] * Scanner::kNoise / totalNoise + signals[i] * signal * signal / totalSignal);
  }
  return noises;
}

/// The first half of the points that divide a circle into kSide parts.
const std::array<Complex, kSide / 2> kTwiddleFactors = [] {
  std::array<Complex, kSide / 2> points;
  for (std::size_t i = 0; i < points.size(); ++i) {
    const auto [cosine, sine] = directionAfter(static_cast<float>(i) / kSide);
    points[i] = {cosine, sine};
  }
  return points;
}();

/// Turns the strengths of waves into the sum of the waves. This is the fast Fourier transform.
void unnormalizedInverseFft(Complex* line) {
  for (std::size_t i = 0; i < kSide; ++i) {
    std::size_t bitReversed = 0;
    for (std::size_t bit = 1; bit < kSide; bit *= 2) bitReversed = bitReversed * 2 + (i & bit ? 1 : 0);
    if (i < bitReversed) std::swap(line[i], line[bitReversed]);
  }
  for (std::size_t half = 1; half < kSide; half *= 2) {
    for (std::size_t begin = 0; begin < kSide; begin += 2 * half) {
      for (std::size_t i = 0; i < half; ++i) {
        const Complex even = line[begin + i];
        const Complex odd = line[begin + half + i] * kTwiddleFactors[i * (kSide / 2 / half)];
        line[begin + i] = even + odd;
        line[begin + half + i] = even - odd;
      }
    }
  }
}

void transpose(Waves& waves) {
  constexpr std::size_t kTile = 16;  // is faster than one by one
  for (std::size_t top = 0; top < kSide; top += kTile) {
    for (std::size_t left = top; left < kSide; left += kTile) {
      for (std::size_t y = top; y < top + kTile; ++y) {
        for (std::size_t x = std::max(left, y + 1); x < left + kTile; ++x) {
          std::swap(waves[y * kSide + x], waves[x * kSide + y]);
        }
      }
    }
  }
}

/// The image that the scanner computes from the waves, before it is straightened.
std::vector<float> computeImage(Random& random) {
  const float signal = kMinSignal * exponential(random.next() * kSignalRange);
  const float bend = kMinBend * exponential(random.next() * kBendRange);
  const bool hasSignal = random.next() < 0.5f;
  const std::vector<float> strengths = findStrengths(hasSignal ? signal : 0.0f, bend);
  constexpr float kSpread = 3.4641016f;  // makes the average square of evenly spread numbers 1
  Waves waves(kSide * kSide);
  for (std::size_t i = 0; i < waves.size(); ++i) {
    if (strengths[i] == 0.0f) continue;
    const float strength = strengths[i] * kSpread;
    waves[i].real = (random.next() - 0.5f) * strength;
    waves[i].imaginary = (random.next() - 0.5f) * strength;
  }
  for (int direction = 0; direction < 2; ++direction) {
    for (std::size_t y = 0; y < kSide; ++y) unnormalizedInverseFft(&waves[y * kSide]);
    transpose(waves);
  }
  std::vector<float> image(waves.size());
  for (std::size_t y = 0; y < kSide; ++y) {
    const float strength = Scanner::strengthOfRow(y);
    for (std::size_t x = 0; x < kSide; ++x) {
      const auto [real, imaginary] = waves[y * kSide + x];
      image[y * kSide + x] = std::sqrt(real * real + imaginary * imaginary) * strength;
    }
  }
  return image;
}

/// Interpolates between the pixels around a place. Outside of the image, all is 0.
float bicubicInterpolate(const std::vector<float>& image, const Origin& origin) {
  const float top = std::floor(origin.row);
  const float left = std::floor(origin.column);
  std::array<float, 4> columnWeights;
  for (std::size_t j = 0; j < 4; ++j)
    columnWeights[j] = cubicKernelWeight(origin.column - left + 1.0f - static_cast<float>(j));
  constexpr auto kEnd = static_cast<std::ptrdiff_t>(kSide);
  float total = 0.0f;
  for (std::size_t i = 0; i < 4; ++i) {
    const std::ptrdiff_t y = static_cast<std::ptrdiff_t>(top) - 1 + static_cast<std::ptrdiff_t>(i);
    if (y < 0 || y >= kEnd) continue;
    float row = 0.0f;
    for (std::size_t j = 0; j < 4; ++j) {
      const std::ptrdiff_t x = static_cast<std::ptrdiff_t>(left) - 1 + static_cast<std::ptrdiff_t>(j);
      if (x >= 0 && x < kEnd) row += image[static_cast<std::size_t>(y * kEnd + x)] * columnWeights[j];
    }
    total += row * cubicKernelWeight(origin.row - top + 1.0f - static_cast<float>(i));
  }
  return total;
}

}  // namespace

void simulateScan(const Scanner& scanner, std::size_t slice, std::uint64_t seed, SimulatedScan& scan) {
  Random random(seed);
  const std::vector<float> computed = computeImage(random);
  for (std::size_t y = 0; y < kSide; ++y) {
    for (std::size_t x = 0; x < kSide; ++x) {
      Origin& origin = scan.origins[y * kSide + x];
      origin = scanner.findOrigin(slice, y, x);
      scan.image.row(y)[x] = std::floor(std::max(bicubicInterpolate(computed, origin), 0.0f) + 0.5f);
    }
  }
}

}  // namespace silpack::mr
