#include "files/mr/noise_network.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>

#include "core/attributes.h"
#include "core/hash.h"
#include "core/model/activation.h"
#include "core/model/stretch_squash.h"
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

constexpr std::size_t kTiles = 9;  // for each lesson
constexpr std::size_t kTileSide = 16;
constexpr std::size_t kTilePixels = kTileSide * kTileSide;
constexpr std::size_t kPartPixels = kTileSide;  // that a thread does at once
constexpr std::size_t kScans = 6;               // to pick tiles from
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

/// Smooth the scores, add the Rayleigh log prior and normalize by softmax.
void applyRayleighPriorAndSoftmax(std::span<float> values) {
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
  silpack::softmaxInPlace(values, 60.0f);
}

/// The numbers for the pixels of a part of a tile, which is one row.
std::span<float> partOf(AlignedVector<float>& values, std::size_t firstPixel) {
  const std::size_t each = values.size() / kTilePixels;
  return std::span(values).subspan(firstPixel * each, kPartPixels * each);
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

void NoiseNetwork::Grid::gather(std::size_t y, std::size_t x, float* to) const {
  const float* const center = at(y, x);
  for (const auto [up, right] : kNeighbors) {
    const std::ptrdiff_t offset =
        right * static_cast<std::ptrdiff_t>(kState) - up * static_cast<std::ptrdiff_t>(stride_);
    to = std::copy_n(center + offset, kState, to);
  }
}

// A part of a simulated image to learn from, and all that is worked out for it.
struct NoiseNetwork::Tile {
  explicit Tile(std::span<const DenseLayer> layers) : states(kSteps + 1, Grid(kTileSide, kTileSide)) {
    for (const DenseLayer& layer : layers) {
      bends.emplace_back(kTilePixels * layer.outputs());
      slopes.emplace_back(kTilePixels * layer.outputs());
    }
  }

  const SimulatedScan* scan = nullptr;
  std::size_t top = 0, left = 0;

  AlignedVector<float> pixels = AlignedVector<float>(kTilePixels * kInputs);
  Array<Grid> states;  // after each step
  AlignedVector<float> summaries = AlignedVector<float>(kTilePixels * kState);
  // By layer: the slopes of the activations, and how the cost changes with what goes into them.
  Array<AlignedVector<float>> bends, slopes;
  AlignedVector<float> stateSlopes = AlignedVector<float>(kTilePixels * kState);
};

void NoiseNetwork::Grid::copyRow(std::size_t y, std::size_t neighbor, std::span<float> to) const {
  const auto [up, right] = kNeighbors[neighbor];
  const float* const from =
      at(y, 0) + right * static_cast<std::ptrdiff_t>(kState) - up * static_cast<std::ptrdiff_t>(stride_);
  std::copy_n(from, to.size(), to.begin());
}

SILPACK_MINSIZE NoiseNetwork::NoiseNetwork(const Placement& placement, std::size_t width, std::size_t slices,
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
  const Array<std::ptrdiff_t> offsets = nearestBefore(kPixels, SimulatedScan::kSide);
  WorkerPool workers(fastProcessors());  // any number gives the same result
  Array<SimulatedScan> scans(kScans);
  Array<Tile> tiles(kTiles, Tile(layers_));
  AdamWTrainer::Gradients gradients = AdamWTrainer::makeGradients(layers_);
  AdamWTrainer trainer;
  progress::Stream stage(lessons, "training a noise model");
  for (std::size_t lesson = 0; lesson < lessons; ++lesson, stage.advance()) {
    if (lesson % (kScans * kLessonsPerScan) == 0) {
      workers.run(kScans, [&](std::size_t i) {
        const std::uint64_t seed = hashOf({lesson, i});
        simulateScan(scanner, (seed >> 32) % slices, seed, scans[i]);
      });
    }
    for (std::size_t t = 0; t < kTiles; ++t) {
      constexpr std::size_t kPlaces = SimulatedScan::kSide - kTileSide + 1;
      const std::uint64_t pick = hashOf({lesson, t});
      tiles[t].scan = &scans[(pick >> 48) % kScans];
      tiles[t].top = (pick >> 32) % 65536 % kPlaces;
      // The scanner's wider column step leaves the outer eighths nearly blank.
      // Keep a few tiles there to learn the edges, but spend most work in the image.
      const std::size_t margin = t == 0 ? 0 : kPlaces / 8;
      tiles[t].left = margin + (pick >> 16) % 65536 % (kPlaces - 2 * margin);
    }
    study(tiles, offsets, gradients, workers);
    // Learn slowly at first, then fast, and then slower and slower.
    const float progress = static_cast<float>(lesson) / static_cast<float>(lessons);
    const float decline = (1.0f + directionAfter(progress * 0.5f).cosine) * 0.5f;
    const float rate = kRate * decline * std::min(static_cast<float>(lesson + 1) / kWarmUp, 1.0f) + kLastRate;
    trainer.step(layers_, std::array<const AdamWTrainer::Gradients*, 1>{&gradients}, kTiles * kTilePixels,
                 rate, workers);
  }
  for (DenseLayer& layer : layers_) layer.publishWeights();
}

// All tiles go through the network together, one layer after the other. Within a layer, different
// threads can do different parts of the tiles.
void NoiseNetwork::study(std::span<Tile> tiles, std::span<const std::ptrdiff_t> offsets,
                         AdamWTrainer::Gradients& gradients, WorkerPool& workers) const {
  const auto forAllParts = [&](const auto& work) {
    constexpr std::size_t kParts = kTilePixels / kPartPixels;
    workers.run(tiles.size() * kParts,
                [&](std::size_t i) { work(tiles[i / kParts], i % kParts * kPartPixels); });
  };
  forAllParts([&](Tile& tile, std::size_t first) {
    for (std::size_t p = first; p < first + kPartPixels; ++p) {
      const std::size_t y = tile.top + p / kTileSide, x = tile.left + p % kTileSide;
      describePixels(tile.scan->image.row(y) + x, offsets, tile.scan->origins[y * SimulatedScan::kSide + x],
                     &tile.pixels[p * kInputs]);
    }
    takeStep(tile, 0, first);
  });
  for (std::size_t step = 1; step < kSummary; ++step) {
    forAllParts([&](Tile& tile, std::size_t first) { takeStep(tile, step, first); });
  }
  forAllParts([&](Tile& tile, std::size_t first) { compare(tile, first); });
  for (std::size_t step = kSummary; step-- > 0;) {
    forAllParts([&](Tile& tile, std::size_t first) { goBack(tile, step, first); });
  }

  // Each piece is about the weights between one neighbor and some of the outputs.
  struct Piece {
    std::size_t layer, neighbor;
    Range blocks;
  };
  Array<Piece> pieces;
  for (std::size_t layer = 0; layer < layers_.size(); ++layer) {
    const std::size_t neighbors = layer > 0 && layer < kSummary ? kNeighbors.size() : 1;
    const std::size_t blocks = layers_[layer].blocks();
    for (std::size_t neighbor = 0; neighbor < neighbors; ++neighbor) {
      // Reuse each gathered tile for all pairs of output blocks.
      const std::size_t group = blocks % 2 == 0 ? blocks : 2;
      for (std::size_t block = 0; block < blocks; block += group)
        pieces.push_back({layer, neighbor, {block, std::min(block + group, blocks)}});
    }
  }
  workers.run(pieces.size(), [&](std::size_t i) {
    const auto [layer, neighbor, blocks] = pieces[i];
    findGradient(tiles, layer, neighbor, blocks, gradients[layer].data());
  });
}

void NoiseNetwork::takeStep(Tile& tile, std::size_t step, std::size_t first) const {
  alignas(kCacheLine) std::array<float, kPartPixels * kGathered> gathered;
  const float* in = &tile.pixels[first * kInputs];
  if (step > 0) {
    in = gathered.data();
    for (std::size_t i = 0; i < kPartPixels; ++i) {
      const std::size_t p = first + i;
      tile.states[step - 1].gather(p / kTileSide, p % kTileSide, &gathered[i * kGathered]);
    }
  }
  const std::span out = partOf(tile.slopes[step], first);  // there is nothing else in there yet
  layers_[step].forward(in, out.data(), kPartPixels);
  applySwish(out, partOf(tile.bends[step], first));
  // A part covers one contiguous row. Read the previous state directly
  // instead of stepping over the other four neighbors in the gathered input.
  static_assert(kPartPixels == kTileSide);
  const std::size_t row = first / kTileSide;
  const float* previous = step > 0 ? tile.states[step - 1].at(row, 0) : nullptr;
  float* state = tile.states[step].at(row, 0);
  for (std::size_t i = 0; i < kPartPixels * kState; ++i)
    state[i] = (previous ? previous[i] : 0.0f) + out[i];
}

void NoiseNetwork::compare(Tile& tile, std::size_t first) const {
  // From the last state to the chances.
  const DenseLayer &summary = layers_[kSummary], &output = layers_[kOutput];
  alignas(kCacheLine) std::array<float, kPartPixels * kState> states;
  tile.states.back().copyRow(first / kTileSide, 0, states);
  const std::span summaries = partOf(tile.summaries, first);
  const std::span probabilities = partOf(tile.slopes[kOutput], first);
  summary.forward(states.data(), summaries.data(), kPartPixels);
  applySwish(summaries, partOf(tile.bends[kSummary], first));
  output.forward(summaries.data(), probabilities.data(), kPartPixels);

  // How the cost of the pixels changes with those, and with the last state.
  const float* const row = tile.scan->image.row(tile.top + first / kTileSide) + tile.left;
  for (std::size_t i = 0; i < kPartPixels; ++i) {
    const std::span<float> ofPixel = probabilities.subspan(i * kValues, kValues);
    applyRayleighPriorAndSoftmax(ofPixel);
    ofPixel[std::min(static_cast<std::size_t>(row[i]), kValues - 1)] -= 1.0f;
    smooth(ofPixel);
  }
  const std::span slopes = partOf(tile.slopes[kSummary], first);
  std::ranges::fill(slopes, 0.0f);
  output.accumulateInputGradients({0, kState}, probabilities.data(), slopes.data(), kPartPixels);
  multiply(slopes, partOf(tile.bends[kSummary], first));
  const std::span stateSlopes = partOf(tile.stateSlopes, first);
  std::ranges::fill(stateSlopes, 0.0f);
  summary.accumulateInputGradients({0, kState}, slopes.data(), stateSlopes.data(), kPartPixels);
}

void NoiseNetwork::goBack(Tile& tile, std::size_t step, std::size_t first) const {
  const std::span stateSlopes = partOf(tile.stateSlopes, first);
  if (step + 1 < kSummary) {
    // The step after this one used the states for other pixels, too.
    const std::size_t y = first / kTileSide;
    for (std::size_t neighbor = 0; neighbor < kNeighbors.size(); ++neighbor) {
      const auto [up, right] = kNeighbors[neighbor];
      const std::size_t userY = y + static_cast<std::size_t>(up);
      if (userY >= kTileSide) continue;
      const float* from = &tile.slopes[step + 1][userY * kTileSide * kState];
      alignas(kCacheLine) std::array<float, kPartPixels * kState> shifted;
      if (right != 0) {
        // Shift rows only when the neighbor is in a different column.
        const std::size_t gap = static_cast<std::size_t>(std::abs(right)) * kState;
        const std::size_t start = right > 0 ? gap : 0;
        const std::size_t count = shifted.size() - gap;
        std::copy_n(from + (gap - start), count, shifted.data() + start);
        std::fill_n(shifted.data() + (start ? 0 : count), gap, 0.0f);
        from = shifted.data();
      }
      layers_[step + 1].accumulateInputGradients({neighbor * kState, (neighbor + 1) * kState}, from,
                                                 stateSlopes.data(), kPartPixels);
    }
  }
  const std::span slopes = partOf(tile.slopes[step], first);
  std::ranges::copy(stateSlopes, slopes.begin());
  multiply(slopes, partOf(tile.bends[step], first));
}

void NoiseNetwork::findGradient(std::span<const Tile> tiles, std::size_t layer, std::size_t neighbor,
                                Range blocks, float* gradient) const {
  const DenseLayer& all = layers_[layer];
  const std::size_t width = layer > 0 ? kState : kInputs;
  const Range inputs = {neighbor * width, (neighbor + 1) * width};
  for (std::size_t block = blocks.begin; block < blocks.end; ++block) {
    const std::size_t constants = inputs.end == all.inputs();
    std::fill_n(gradient + (block * (all.inputs() + 1) + inputs.begin) * DenseLayer::kBlock,
                (width + constants) * DenseLayer::kBlock, 0.0f);
  }
  // Visit the pixels in the same order, holding the gradient accumulators
  // for a whole tile instead of loading and storing them every two rows.
  alignas(kCacheLine) std::array<float, kTilePixels * kState> states;
  for (const Tile& tile : tiles) {
    const float* in = states.data();
    if (layer == 0) {
      in = tile.pixels.data();
    } else if (layer == kOutput) {
      in = tile.summaries.data();
    } else {
      for (std::size_t y = 0; y < kTileSide; ++y) {
        tile.states[layer - 1].copyRow(
            y, neighbor, std::span(states).subspan(y * kTileSide * kState, kTileSide * kState));
      }
    }
    all.accumulateParameterGradients(blocks, inputs, in, tile.slopes[layer].data(), kTilePixels, gradient);
  }
}

void NoiseNetwork::visit(const float* at, std::size_t y, std::size_t x, const Origin& origin) {
  y_ = y;
  x_ = x;
  const std::size_t slot = (y % kRows) * width_ + x;
  describePixels(at, offsets_, origin, &pixels_[slot * kInputs]);
  ready_[slot] = 0;
  isExpected_ = false;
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
    applySwish(first);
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
    applySwish(values);
    // The first neighbor is the same pixel at the previous step.
    for (std::size_t k = 0; k < kState; ++k) values[k] += gathered[k];
    ++ready;
  }
  return states_[step].at(row, x);
}

const NoiseNetwork::Probabilities& NoiseNetwork::expect() {
  if (isExpected_) return probabilities_;
  std::array<float, kState> summary;
  layers_[kSummary].predict(state(y_, x_, kSteps), summary.data(), 1);
  applySwish(summary);
  layers_[kOutput].predict(summary.data(), probabilities_.data(), 1);
  applyRayleighPriorAndSoftmax(probabilities_);
  isExpected_ = true;
  return probabilities_;
}

}  // namespace silpack::mr
