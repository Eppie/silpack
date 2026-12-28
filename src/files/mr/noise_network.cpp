#include "files/mr/noise_network.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>

#include "core/hash.h"
#include "core/model/activation.h"
#include "core/model/logistic.h"
#include "core/parallel.h"
#include "core/progress.h"
#include "files/mr/simulated_scan.h"
#include "files/mr/slice.h"

namespace silpack::mr {
namespace {

constexpr std::size_t kSteps = 7;
constexpr std::size_t kRows = kSteps + 1;
constexpr std::size_t kState = 96;            // numbers for each pixel
constexpr std::size_t kSummary = kSteps + 1;  // the last two layers
constexpr std::size_t kOutput = kSteps + 2;

constexpr std::size_t kPixels = 28;
constexpr std::size_t kInputs = 2 * kPixels + kOriginInputs;
constexpr float kMaxPixel = 60.0f;
constexpr float kUsualPixel = 7.7f;
constexpr float kPixelScale = 0.25f;

// What a step looks at: the state of the pixel itself, and those of four neighbors.
constexpr std::array<Place, 5> kNeighbors = {{{0, 0}, {0, -1}, {1, 0}, {1, 1}, {1, -1}}};
constexpr std::size_t kGathered = kNeighbors.size() * kState;

constexpr std::size_t kThreads = 9;  // any number gives the same result
constexpr std::size_t kTiles = 9;    // for each lesson
constexpr std::size_t kTileSide = 16;
constexpr std::size_t kTilePixels = kTileSide * kTileSide;
constexpr std::size_t kScans = 6;  // to pick tiles from
constexpr std::size_t kLessonsPerScan = 32;
constexpr float kRate = 0.0015f;
constexpr float kLastRate = 0.000001f;
constexpr float kWarmUp = 200.0f;  // lessons

void describePixels(const float* at, std::span<const std::ptrdiff_t> offsets, const Origin& origin,
                    float* inputs) {
  for (const std::ptrdiff_t offset : offsets) {
    *inputs++ = (std::min(at[offset], kMaxPixel) - kUsualPixel) * kPixelScale;
  }
  // The square of the magnitude is a sum of products of waves. Provide
  // the quadratic term explicitly, centered and scaled like the magnitude.
  // Limit it to the useful range of the noise model in bright regions.
  for (const std::ptrdiff_t offset : offsets) {
    const float centered = (std::min(at[offset], 26.0f) - 9.0f) * 0.2f;
    *inputs++ = (centered * centered - 0.8f) * 0.7f;
  }
  std::ranges::copy(silpack::mr::describe(origin), inputs);
}

// Adjacent values have very similar likelihoods before quantizing the measurement.
// Smooth the predicted log probabilities along this axis. The same symmetric map
// propagates gradients back from likelihoods to the network.
void smooth(std::span<float> values) {
  std::array<float, NoiseNetwork::kValues + 4> padded{};
  std::copy(values.begin(), values.end(), padded.begin() + 2);
  for (std::size_t p = 0; p < values.size(); ++p) {
    values[p] =
        0.85f * padded[p + 2] + 0.4f * (padded[p + 1] + padded[p + 3]) + 0.25f * (padded[p] + padded[p + 4]);
  }
}

/// Turns numbers into chances that add up to 1.
void toChances(std::span<float> values) {
  // The magnitude of two independent Gaussian components is Rayleigh
  // distributed. Use its log density as a starting point. Keep some weight
  // on high values from the signal and on the bin around zero.
  static const auto prior = [] {
    std::array<float, NoiseNetwork::kValues> scores;
    for (std::size_t i = 0; i < scores.size(); ++i) {
      const float value = std::max(static_cast<float>(i), 0.25f);
      scores[i] = naturalLog(value * 0.2f) - value * value * (0.5f / Scanner::kNoise);
      scores[i] = std::max(scores[i], -5.0f);
    }
    return scores;
  }();
  smooth(values);
  for (std::size_t i = 0; i < values.size(); ++i) values[i] += prior[i];
  const float highest = *std::max_element(values.begin(), values.end());
  float total = 0.0f;
  for (float& value : values) {
    value = exponential(std::max(value - highest, -60.0f));
    total += value;
  }
  for (float& value : values) value /= total;
}

}  // namespace

NoiseNetwork::Grid::Grid(std::size_t width, std::size_t height)
    : stride_((width + 2) * kState), values_(stride_ * (height + 1)) {}

float* NoiseNetwork::Grid::at(std::size_t y, std::size_t x) {
  return &values_[(y + 1) * stride_ + (x + 1) * kState];
}
const float* NoiseNetwork::Grid::at(std::size_t y, std::size_t x) const {
  return &values_[(y + 1) * stride_ + (x + 1) * kState];
}

void NoiseNetwork::Grid::clear() { std::fill(values_.begin(), values_.end(), 0.0f); }

void NoiseNetwork::Grid::gather(std::size_t y, std::size_t x, float* to) const {
  const float* const center = at(y, x);
  for (const auto [up, right] : kNeighbors) {
    const std::ptrdiff_t offset =
        right * static_cast<std::ptrdiff_t>(kState) - up * static_cast<std::ptrdiff_t>(stride_);
    to = std::copy_n(center + offset, kState, to);
  }
}

void NoiseNetwork::Grid::scatter(std::size_t y, std::size_t x, const float* from) {
  float* const center = at(y, x);
  for (const auto [up, right] : kNeighbors) {
    float* const to =
        center + right * static_cast<std::ptrdiff_t>(kState) - up * static_cast<std::ptrdiff_t>(stride_);
    for (std::size_t i = 0; i < kState; ++i) to[i] += from[i];
    from += kState;
  }
}

// A part of a simulated image to learn from, and all that is worked out for it.
struct NoiseNetwork::Tile {
  explicit Tile(std::span<const DenseLayer> layers) : gradients(Trainer::makeGradients(layers)) {
    for (const DenseLayer& layer : layers) {
      inputs.emplace_back(kTilePixels * layer.inputs());
      bends.emplace_back(kTilePixels * layer.outputs());
    }
  }

  std::vector<AlignedVector<float>> inputs;  // by layer
  std::vector<AlignedVector<float>> bends;   // the slopes of the activations, by layer
  std::array<std::size_t, kTilePixels> pixels{};

  Grid states{kTileSide, kTileSide};
  Grid stateSlopes{kTileSide, kTileSide};
  AlignedVector<float> outputs = AlignedVector<float>(kTilePixels * kState);
  AlignedVector<float> chances = AlignedVector<float>(kTilePixels * kValues);
  AlignedVector<float> slopes = AlignedVector<float>(kTilePixels * kGathered);
  Trainer::Gradients gradients;
};

NoiseNetwork::NoiseNetwork(const Placement& placement, std::size_t width, std::size_t slices,
                           std::size_t lessons)
    : offsets_(nearestBefore(kPixels, width)),
      width_(width),
      states_(kSteps + 1, Grid(width, kRows)),
      pixels_(width * kRows * kInputs),
      ready_(width * kRows) {
  const auto addLayer = [this](std::size_t inputs, std::size_t outputs) {
    layers_.emplace_back(inputs, outputs, 1.0f / std::sqrt(static_cast<float>(inputs)), layers_.size());
  };
  addLayer(kInputs, kState);
  for (std::size_t step = 0; step < kSteps; ++step) addLayer(kGathered, kState);
  addLayer(kState, kState);
  addLayer(kState, kValues);
  practice(placement, slices, lessons);
}

void NoiseNetwork::practice(const Placement& placement, std::size_t slices, std::size_t lessons) {
  const Scanner scanner(placement, SimulatedScan::kSide, SimulatedScan::kSide, slices);
  const std::vector<std::ptrdiff_t> offsets = nearestBefore(kPixels, SimulatedScan::kSide);
  WorkerPool workers(kThreads);
  std::vector<SimulatedScan> scans(kScans);
  std::vector<Tile> tiles(kTiles, Tile(layers_));
  std::vector<const Trainer::Gradients*> gradients;
  for (const Tile& tile : tiles) gradients.push_back(&tile.gradients);

  Trainer trainer;
  progress::Stream stage(lessons, "training a noise model");
  for (std::size_t lesson = 0; lesson < lessons; ++lesson, stage.advance()) {
    if (lesson % (kScans * kLessonsPerScan) == 0) {
      workers.run(kScans, [&](std::size_t i) {
        const std::uint64_t seed = hashOf({lesson, i});
        simulateScan(scanner, (seed >> 32) % slices, seed, scans[i]);
      });
    }
    workers.run(kTiles, [&](std::size_t t) {
      constexpr std::size_t kPlaces = SimulatedScan::kSide - kTileSide + 1;
      const std::uint64_t pick = hashOf({lesson, t});
      const SimulatedScan& scan = scans[(pick >> 48) % kScans];
      const std::size_t top = (pick >> 32) % 65536 % kPlaces;
      // The scanner's wider column step leaves the outer eighths nearly blank.
      // Keep a few tiles there to learn the edges, but spend most work in the image.
      const std::size_t margin = t == 0 ? 0 : kPlaces / 8;
      const std::size_t left = margin + (pick >> 16) % 65536 % (kPlaces - 2 * margin);
      Tile& tile = tiles[t];
      for (std::size_t i = 0; i < kTilePixels; ++i) {
        const std::size_t y = top + i / kTileSide;
        const std::size_t x = left + i % kTileSide;
        const float* const at = scan.image.row(y) + x;
        describePixels(at, offsets, scan.origins[y * SimulatedScan::kSide + x], &tile.inputs[0][i * kInputs]);
        tile.pixels[i] = std::min(static_cast<std::size_t>(*at), kValues - 1);
      }
      study(tile);
    });
    // Learn slowly at first, then fast, and then slower and slower.
    const float progress = static_cast<float>(lesson) / static_cast<float>(lessons);
    const float decline = (1.0f + directionAfter(progress * 0.5f).cosine) * 0.5f;
    const float rate = kRate * decline * std::min(static_cast<float>(lesson + 1) / kWarmUp, 1.0f) + kLastRate;
    trainer.learn(layers_, gradients, kTiles * kTilePixels, rate, workers);
  }
  for (DenseLayer& layer : layers_) layer.publish();
}

void NoiseNetwork::study(Tile& tile) const {
  // From the pixels to the chances.
  AlignedVector<float>& outputs = tile.outputs;
  tile.states.clear();
  for (std::size_t i = 0; i < kSummary; ++i) {
    layers_[i].run(tile.inputs[i].data(), outputs.data(), kTilePixels);
    activate(outputs, tile.bends[i]);
    for (std::size_t p = 0; p < kTilePixels; ++p) {
      float* const state = tile.states.at(p / kTileSide, p % kTileSide);
      for (std::size_t k = 0; k < kState; ++k) state[k] += outputs[p * kState + k];
    }
    for (std::size_t p = 0; p < kTilePixels; ++p) {
      float* const next = &tile.inputs[i + 1][p * layers_[i + 1].inputs()];
      if (i + 1 < kSummary) {
        tile.states.gather(p / kTileSide, p % kTileSide, next);
      } else {
        std::copy_n(tile.states.at(p / kTileSide, p % kTileSide), kState, next);
      }
    }
  }
  layers_[kSummary].run(tile.inputs[kSummary].data(), tile.inputs[kOutput].data(), kTilePixels);
  activate(tile.inputs[kOutput], tile.bends[kSummary]);
  layers_[kOutput].run(tile.inputs[kOutput].data(), tile.chances.data(), kTilePixels);

  // And back, to see how the cost of the pixels changes with everything.
  for (std::size_t p = 0; p < kTilePixels; ++p) {
    const std::span<float> chances = std::span(tile.chances).subspan(p * kValues, kValues);
    toChances(chances);
    chances[tile.pixels[p]] -= 1.0f;
    smooth(chances);
  }
  for (AlignedVector<float>& gradient : tile.gradients) std::fill(gradient.begin(), gradient.end(), 0.0f);
  const auto addGradient = [&](std::size_t layer, const float* slopes) {
    layers_[layer].addGradient(tile.inputs[layer].data(), slopes, kTilePixels, tile.gradients[layer].data());
  };
  addGradient(kOutput, tile.chances.data());
  layers_[kOutput].findInputSlopes(tile.chances.data(), outputs.data(), kTilePixels);
  multiply(outputs, tile.bends[kSummary]);
  addGradient(kSummary, outputs.data());
  layers_[kSummary].findInputSlopes(outputs.data(), tile.slopes.data(), kTilePixels);
  tile.stateSlopes.clear();
  for (std::size_t p = 0; p < kTilePixels; ++p) {
    std::copy_n(&tile.slopes[p * kState], kState, tile.stateSlopes.at(p / kTileSide, p % kTileSide));
  }
  for (std::size_t i = kSummary; i-- > 0;) {
    for (std::size_t p = 0; p < kTilePixels; ++p) {
      std::copy_n(tile.stateSlopes.at(p / kTileSide, p % kTileSide), kState, &outputs[p * kState]);
    }
    multiply(outputs, tile.bends[i]);
    addGradient(i, outputs.data());
    if (i == 0) break;
    layers_[i].findInputSlopes(outputs.data(), tile.slopes.data(), kTilePixels);
    for (std::size_t p = 0; p < kTilePixels; ++p) {
      tile.stateSlopes.scatter(p / kTileSide, p % kTileSide, &tile.slopes[p * kGathered]);
    }
  }
}

void NoiseNetwork::visit(const float* at, std::size_t y, std::size_t x, const Origin& origin) {
  y_ = y;
  x_ = x;
  const std::size_t slot = (y % kRows) * width_ + x;
  describePixels(at, offsets_, origin, &pixels_[slot * kInputs]);
  ready_[slot] = 0;
}

// Only the dark parts of the image use this forecast. Fill in the states
// that contribute to a requested forecast, once for each pixel and step.
const float* NoiseNetwork::state(std::size_t y, std::size_t x, std::size_t step) {
  const std::size_t row = y % kRows;
  const std::size_t slot = row * width_ + x;
  std::size_t& ready = ready_[slot];
  if (ready == 0) {
    const std::span first(states_[0].at(row, x), kState);
    layers_[0].predict(&pixels_[slot * kInputs], first.data(), 1);
    activate(first);
    ready = 1;
  }
  while (ready <= step) {
    std::array<float, kGathered> gathered;
    float* next = gathered.data();
    for (const auto [up, right] : kNeighbors) {
      const auto column = static_cast<std::ptrdiff_t>(x) + right;
      const auto above = static_cast<std::size_t>(up);
      if (above > y || column < 0 || static_cast<std::size_t>(column) >= width_) {
        next = std::fill_n(next, kState, 0.0f);
      } else {
        const float* previous = state(y - above, static_cast<std::size_t>(column), ready - 1);
        next = std::copy_n(previous, kState, next);
      }
    }
    const std::span values(states_[ready].at(row, x), kState);
    layers_[ready].predict(gathered.data(), values.data(), 1);
    activate(values);
    // The first neighbor is the same pixel at the previous step.
    for (std::size_t k = 0; k < kState; ++k) values[k] += gathered[k];
    ++ready;
  }
  return states_[step].at(row, x);
}

NoiseNetwork::Chances NoiseNetwork::expect() {
  std::array<float, kState> summary;
  layers_[kSummary].predict(state(y_, x_, kSteps), summary.data(), 1);
  activate(summary);
  Chances chances;
  layers_[kOutput].predict(summary.data(), chances.data(), 1);
  toChances(chances);
  return chances;
}

}  // namespace silpack::mr
