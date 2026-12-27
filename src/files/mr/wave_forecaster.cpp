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
constexpr std::array<double, WaveForecaster::kForecasts> kSignals = {1000.0, 100.0, 10000.0};
constexpr double kBend = 8.0;
constexpr double kNoise = 38.4;              // the average square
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

struct Complex {
  double real = 0.0;
  double imaginary = 0.0;
};

/// How strongly a row or column responds to a wave when it is interpolated at `position`.
Complex respond(float position, double turnsPerStep) {
  const float base = std::floor(position);
  Complex total;
  for (int i = -1; i <= 2; ++i) {
    const float at = base + static_cast<float>(i);
    const auto [cosine, sine] = directionAfter(static_cast<float>(at * turnsPerStep));
    const double weight = interpolationWeight(position - at);
    total.real += weight * cosine;
    total.imaginary += weight * sine;
  }
  return total;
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

using Strengths = std::array<double, 2 * kWaves>;

/// The strength of each wave for each forecast, once for the real and once for the imaginary part.
std::array<Strengths, WaveForecaster::kForecasts> findStrengths() {
  std::array<Strengths, WaveForecaster::kForecasts> strengths{};
  std::array<double, kWaves> noise{};
  double total = 0.0;
  for (std::size_t i = 0; i < kWaves; ++i) {
    const auto [down, across] = waveAt(i);
    const double seen = Scanner::strengthOf(static_cast<float>(down * Scanner::kSide),
                                            static_cast<float>(across * Scanner::kSide));
    noise[i] = seen * seen * (across > 0.0 ? 2.0 : 1.0);  // those to the left count, too
    total += noise[i];
  }
  for (std::size_t i = 0; i < kWaves; ++i) {
    const auto [down, across] = waveAt(i);
    const double y = down * Scanner::kSide / kBend;
    const double x = across * Scanner::kSide * Scanner::kColumnStep / kBend;
    const double falloff = 1.0 + x * x + y * y;
    for (std::size_t f = 0; f < strengths.size(); ++f) {
      const double strength = noise[i] * (1.0 + kSignals[f] / (falloff * std::sqrt(falloff)));
      strengths[f][2 * i] = strengths[f][2 * i + 1] = strength * kNoise / total;
    }
  }
  return strengths;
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
  static const std::array<Strengths, kForecasts> kStrengths = findStrengths();

  // How strongly the pixels respond to each wave.
  constexpr std::size_t kSize = 2 * kWaves;
  std::vector<double> responses(places_.size() * kSize);
  constexpr int kReach = static_cast<int>(Slice::kBorder);
  std::array<std::array<Complex, kWavesAcross>, 2 * kReach + 1> columns;
  for (int right = -kReach; right <= kReach; ++right) {
    const float step = Scanner::kColumnStep * (1.0f + origin.columnStretch);
    const float column = origin.column + static_cast<float>(right) * step;
    for (std::size_t i = 0; i < kWavesAcross; ++i)
      columns[static_cast<std::size_t>(right + kReach)][i] = respond(column, waveAt(i).across);
  }
  std::array<std::array<Complex, kWavesDown>, kReach + 1> rows;
  for (int up = 0; up <= kReach; ++up) {
    const float row = origin.row - static_cast<float>(up) * (1.0f + origin.rowStretch);
    for (std::size_t i = 0; i < kWavesDown; ++i)
      rows[static_cast<std::size_t>(up)][i] = respond(row, waveAt(i * kWavesAcross).down);
  }
  for (std::size_t p = 0; p < places_.size(); ++p) {
    const auto& row = rows[static_cast<std::size_t>(places_[p].up)];
    const auto& column = columns[static_cast<std::size_t>(places_[p].right + kReach)];
    for (std::size_t i = 0; i < kWaves; ++i) {
      const Complex a = row[i / kWavesAcross];
      const Complex b = column[i % kWavesAcross];
      responses[p * kSize + 2 * i] = a.real * b.real - a.imaginary * b.imaginary;
      responses[p * kSize + 2 * i + 1] = a.real * b.imaginary + a.imaginary * b.real;
    }
  }

  // From that follows how each pair of pixels depends on each other.
  std::vector<double> table(places_.size() * places_.size());
  std::array<double, kSize> scaled;
  for (std::size_t f = 0; f < kForecasts; ++f) {
    for (std::size_t p = 0; p < places_.size(); ++p) {
      for (std::size_t i = 0; i < kSize; ++i) scaled[i] = responses[p * kSize + i] * kStrengths[f][i];
      for (std::size_t q = 0; q <= p; ++q) {
        table[p * places_.size() + q] = dot(scaled.data(), &responses[q * kSize], kSize) + kAnyBrightness;
      }
      table[p * places_.size() + p] += kRoundingNoise;
    }
    solve(table, kNeighbors, weights + f * kNeighbors);
  }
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
