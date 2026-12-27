#include "files/mr/wave_forecaster.h"

#include <algorithm>
#include <cmath>

#include "core/model/float4.h"
#include "core/model/worker_pool.h"

namespace silpack::mr {
namespace {

constexpr std::size_t kThreads = 3;

// The table has an entry for each combination of these.
constexpr std::size_t kRowPhases = 8;  // where between two rows
constexpr std::size_t kColumnPhases = 32;
constexpr std::size_t kStretches = 7;  // of rows, and also of columns
constexpr std::size_t kEntries = kRowPhases * kColumnPhases * kStretches * kStretches;
constexpr float kMinStretch = -0.035f;
constexpr float kMaxStretch = 0.075f;

// The waves that are considered: some of the frequencies up to the highest. Those that go to the
// left are the same as others that go to the right.
constexpr std::size_t kWavesDown = 33;
constexpr std::size_t kWavesAcross = 13;
constexpr std::size_t kWaves = kWavesDown * kWavesAcross;

// How strong the waves are in what was scanned, compared to the noise. High frequencies are weaker.
constexpr std::array<double, WaveForecaster::kForecasts> kSignals = {1000, 100, 10000, 10000, 10000, 0};
// Bright areas mostly show the part of the noise parallel to the signal. The
// perpendicular part contributes its square, increasingly so where the signal is
// weak. For pure noise the leading term of the magnitude covariance is pi/8
// times the variance of either component times the squared correlation.
constexpr double kPureNoise = Scanner::kNoise * 0.3926990817;
constexpr std::array<double, WaveForecaster::kForecasts> kSquaredNoise = {0, 0, 0, 0.4, 3.2, kPureNoise};
constexpr double kBend = 8.0;
constexpr double kRoundingNoise = 1.0 / 12;  // of a number that was rounded
constexpr double kAnyBrightness = 40000.0;

float toStretch(std::size_t i) {
  return kMinStretch + (static_cast<float>(i) + 0.5f) / kStretches * (kMaxStretch - kMinStretch);
}
float toPhase(std::size_t i, std::size_t phases) {
  return (static_cast<float>(i) + 0.5f) / static_cast<float>(phases);
}
/// Finds out which of `count` equal parts of the range from 0 to 1 this is in.
std::size_t partOf(float x, std::size_t count) {
  const float scaled = std::clamp(x * static_cast<float>(count), 0.0f, static_cast<float>(count - 1));
  return static_cast<std::size_t>(scaled);
}
std::size_t stretchPart(float stretch) {
  return partOf((stretch - kMinStretch) / (kMaxStretch - kMinStretch), kStretches);
}

struct Wave {
  double down = 0.0;  // turns per row
  double across = 0.0;
};
Wave waveAt(std::size_t i) {
  const double down = static_cast<double>(i / kWavesAcross) / (kWavesDown - 1) * 2.0 - 1.0;
  const double across = static_cast<double>(i % kWavesAcross) / (kWavesAcross - 1);
  constexpr double kSide = Scanner::kSide;
  return {down * Scanner::kMostWavesDown / kSide, across * Scanner::kMostWavesAcross / kSide};
}

double dot(const double* a, const double* b, std::size_t size) {
  std::array<double, 8> totals{};
  std::size_t i = 0;
  for (; i + totals.size() <= size; i += totals.size()) {
    for (std::size_t k = 0; k < totals.size(); ++k) totals[k] = std::fma(a[i + k], b[i + k], totals[k]);
  }
  double total = 0.0;
  for (const double t : totals) total += t;
  for (; i < size; ++i) total += a[i] * b[i];
  return total;
}

// The column step stays below 1.5 even at the largest stretch. The margin
// covers rounding and both four-point interpolations.
constexpr int kLag = 3 * static_cast<int>(Slice::kBorder) + 4;
struct Covariance {
  static constexpr std::size_t kStride = 2 * kLag + 1;
  std::vector<double> values = std::vector<double>(kStride * kStride);

  static std::size_t index(int down, int right) {
    return static_cast<std::size_t>(down + kLag) * kStride + static_cast<std::size_t>(right + kLag);
  }
};
using Kernels = std::array<Covariance, WaveForecaster::kForecasts>;

/// The covariance at each integer displacement before the scanner interpolates.
/// Squaring a Gaussian field gives correlations equal to the square of its
/// correlations. This introduces frequencies above the highest one measured.
Kernels findKernels() {
  std::array<double, kWaves> noise{}, signal{};
  double total = 0.0;
  for (std::size_t i = 0; i < kWaves; ++i) {
    const auto [down, across] = waveAt(i);
    const double seen = Scanner::strengthOf(static_cast<float>(down * Scanner::kSide),
                                            static_cast<float>(across * Scanner::kSide));
    noise[i] = seen * seen * (across > 0.0 ? 2.0 : 1.0);
    total += noise[i];
    const double y = down * Scanner::kSide / kBend;
    const double x = across * Scanner::kSide * Scanner::kColumnStep / kBend;
    const double falloff = 1.0 + x * x + y * y;
    signal[i] = noise[i] / (falloff * std::sqrt(falloff));
  }

  Kernels result;
  for (int y = -kLag; y <= kLag; ++y) {
    for (int x = -kLag; x <= kLag; ++x) {
      double noisePart = 0.0;
      double signalPart = 0.0;
      for (std::size_t i = 0; i < kWaves; ++i) {
        const auto [down, across] = waveAt(i);
        const double response = directionAfter(static_cast<float>(down * y + across * x)).cosine;
        noisePart += noise[i] * response;
        signalPart += signal[i] * response;
      }
      noisePart /= total;
      signalPart /= total;
      for (std::size_t f = 0; f < result.size(); ++f) {
        const double linear =
            kSignals[f] > 0.0 ? Scanner::kNoise * (noisePart + kSignals[f] * signalPart) : 0.0;
        const double quadratic = kSquaredNoise[f] * noisePart * noisePart;
        result[f].values[Covariance::index(y, x)] = linear + quadratic;
      }
    }
  }
  return result;
}

struct Interpolation {
  int base;
  std::array<double, 4> weights;

  explicit Interpolation(float position) : base(static_cast<int>(std::floor(position))) {
    for (std::size_t i = 0; i < weights.size(); ++i) {
      const int at = base + static_cast<int>(i) - 1;
      weights[i] = interpolationWeight(position - static_cast<float>(at));
    }
  }
};

// Group pairs of points by the difference in their positions.
struct Difference {
  int start;
  std::array<double, 7> weights{};

  Difference(const Interpolation& a, const Interpolation& b) : start(a.base - b.base - 3) {
    for (std::size_t i = 0; i < a.weights.size(); ++i) {
      for (std::size_t j = 0; j < b.weights.size(); ++j) weights[i + 3 - j] += a.weights[i] * b.weights[j];
    }
  }
};

/// The covariance between two pixels after both have been interpolated.
double covariance(const Covariance& kernel, const Difference& y, const Difference& x) {
  const double* values = &kernel.values[Covariance::index(y.start, x.start)];
  double total = 0.0;
  for (std::size_t j = 0; j < y.weights.size(); ++j) {
    double row = 0.0;
    for (std::size_t i = 0; i < x.weights.size(); ++i)
      row += x.weights[i] * values[j * Covariance::kStride + i];
    total += y.weights[j] * row;
  }
  return total;
}

/// Solves a system of linear equations. Row `size` of the symmetric table has the right side. Only
/// the lower half of the table is used.
void solve(std::vector<double>& table, std::size_t size, float* solution) {
  const std::size_t stride = size + 1;
  const auto row = [&](std::size_t i) { return &table[i * stride]; };
  // Split the table into a triangular one times its mirror image. This solves half of it, too.
  for (std::size_t i = 0; i <= size; ++i) {
    for (std::size_t j = 0; j < std::min(i + 1, size); ++j) {
      const double rest = row(i)[j] - dot(row(i), row(j), j);
      row(i)[j] = i == j ? std::sqrt(rest) : rest / row(j)[j];
    }
  }
  double* const rest = row(size);
  for (std::size_t j = size; j-- > 0;) {
    rest[j] /= row(j)[j];
    solution[j] = static_cast<float>(rest[j]);
    for (std::size_t k = 0; k < j; ++k) rest[k] -= row(j)[k] * rest[j];
  }
}

}  // namespace

WaveForecaster::WaveForecaster(std::size_t width)
    : places_(nearestPlaces(kNeighbors)),
      offsets_(nearestBefore(kNeighbors, width)),
      weights_(kEntries * kForecasts * kNeighbors) {
  places_.push_back({0, 0});
  WorkerPool workers(kThreads);
  workers.run(kEntries, [&](std::size_t entry) {
    Origin origin;
    origin.columnStretch = toStretch(entry % kStretches);
    origin.rowStretch = toStretch(entry / kStretches % kStretches);
    const std::size_t phases = entry / (kStretches * kStretches);
    origin.column = toPhase(phases % kColumnPhases, kColumnPhases);
    origin.row = toPhase(phases / kColumnPhases, kRowPhases);
    findWeights(origin, &weights_[entry * kForecasts * kNeighbors]);
  });
}

void WaveForecaster::findWeights(const Origin& origin, float* weights) const {
  static const Kernels kernels = findKernels();
  const std::size_t size = places_.size();
  std::vector<Interpolation> rows, columns;
  rows.reserve(size);
  columns.reserve(size);
  const float rowStep = 1.0f + origin.rowStretch;
  const float columnStep = Scanner::kColumnStep * (1.0f + origin.columnStretch);
  for (const auto& place : places_) {
    rows.emplace_back(origin.row - static_cast<float>(place.up) * rowStep);
    columns.emplace_back(origin.column + static_cast<float>(place.right) * columnStep);
  }
  std::array<std::vector<double>, kForecasts> tables;
  for (auto& table : tables) table.resize(size * size);
  for (std::size_t p = 0; p < size; ++p) {
    for (std::size_t q = 0; q <= p; ++q) {
      const Difference y(rows[p], rows[q]), x(columns[p], columns[q]);
      for (std::size_t f = 0; f < kForecasts; ++f)
        tables[f][p * size + q] =
            covariance(kernels[f], y, x) + kAnyBrightness + (p == q ? kRoundingNoise : 0);
    }
  }
  for (std::size_t f = 0; f < kForecasts; ++f) solve(tables[f], kNeighbors, weights + f * kNeighbors);
}

WaveForecaster::Forecasts WaveForecaster::predict(const float* at, const Origin& origin) const {
  std::size_t entry = partOf(origin.row - std::floor(origin.row), kRowPhases);
  entry = entry * kColumnPhases + partOf(origin.column - std::floor(origin.column), kColumnPhases);
  entry = entry * kStretches + stretchPart(origin.rowStretch);
  entry = entry * kStretches + stretchPart(origin.columnStretch);

  const float base = at[offsets_[0]];
  std::array<float, kNeighbors> values;
  for (std::size_t i = 0; i < kNeighbors; ++i) values[i] = at[offsets_[i]] - base;
  Forecasts forecasts;
  for (std::size_t f = 0; f < kForecasts; ++f) {
    const float* const weights = &weights_[(entry * kForecasts + f) * kNeighbors];
    Float4 total = Float4::zero();
    Float4 other = Float4::zero();
    for (std::size_t i = 0; i < kNeighbors; i += 8) {
      total = total.plusProduct(Float4::load(weights + i), Float4::load(&values[i]));
      other = other.plusProduct(Float4::load(weights + i + 4), Float4::load(&values[i + 4]));
    }
    forecasts[f] = sum(total + other) + base;
  }
  return forecasts;
}

}  // namespace silpack::mr
