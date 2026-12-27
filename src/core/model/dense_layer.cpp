#include "core/model/dense_layer.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "core/model/float4.h"

namespace silpack {
namespace {

constexpr std::size_t kBlock = DenseLayer::kBlock;
constexpr std::size_t kTogether = 4;  // examples, or blocks of one example, that are handled at once

constexpr float kKeepAverage = 0.9f;
constexpr float kKeepSquare = 0.995f;
constexpr float kKeepSteady = 0.9995f;
constexpr float kShrink = 0.1f;       // how fast weights that are not needed go to zero, times the rate
constexpr std::size_t kChunk = 8192;  // weights that one thread adjusts at a time

using Block = std::array<Float4, kBlock / 4>;

Block loadBlock(const float* from) {
  return {Float4::load(from), Float4::load(from + 4), Float4::load(from + 8), Float4::load(from + 12)};
}

void storeBlock(const Block& block, float* to) {
  for (std::size_t i = 0; i < block.size(); ++i) block[i].store(to + 4 * i);
}

void addProduct(Block& total, const Block& block, Float4 factor) {
  total[0] = total[0].plusProduct(block[0], factor);
  total[1] = total[1].plusProduct(block[1], factor);
  total[2] = total[2].plusProduct(block[2], factor);
  total[3] = total[3].plusProduct(block[3], factor);
}

/// One block of outputs for several examples.
void multiplyExamples(const float* weights, const float* in, std::size_t inputs, float* out,
                      std::size_t outputs) {
  std::array<Block, kTogether> totals;
  for (Block& total : totals) total.fill(Float4::zero());
  for (std::size_t i = 0; i < inputs; ++i, weights += kBlock) {
    const Block row = loadBlock(weights);
    for (std::size_t e = 0; e < kTogether; ++e) addProduct(totals[e], row, Float4::all(in[e * inputs + i]));
  }
  const Block added = loadBlock(weights);
  for (std::size_t e = 0; e < kTogether; ++e) {
    addProduct(totals[e], added, Float4::all(1.0f));
    storeBlock(totals[e], out + e * outputs);
  }
}

/// Several blocks of outputs for one example.
template <std::size_t kBlocks>
void multiplyBlocks(const float* weights, const float* in, std::size_t inputs, float* out) {
  const std::size_t stride = (inputs + 1) * kBlock;
  std::array<Block, kBlocks> totals;
  for (Block& total : totals) total.fill(Float4::zero());
  for (std::size_t i = 0; i <= inputs; ++i, weights += kBlock) {
    const Float4 factor = Float4::all(i < inputs ? in[i] : 1.0f);
    for (std::size_t b = 0; b < kBlocks; ++b) addProduct(totals[b], loadBlock(weights + b * stride), factor);
  }
  for (std::size_t b = 0; b < kBlocks; ++b) storeBlock(totals[b], out + b * kBlock);
}

float dot(const Block& a, const float* b) {
  return sum((a[0] * Float4::load(b)).plusProduct(a[1], Float4::load(b + 4)) +
             (a[2] * Float4::load(b + 8)).plusProduct(a[3], Float4::load(b + 12)));
}

/// Pseudo-random numbers from -1 to 1.
class Noise {
 public:
  explicit Noise(std::uint64_t seed) : state_(seed * 0x9E3779B97F4A7C15 + 1) {}
  float next() {
    state_ ^= state_ << 13;
    state_ ^= state_ >> 7;
    state_ ^= state_ << 17;
    return static_cast<float>(state_ >> 40) * (2.0f / (1 << 24)) - 1.0f;
  }

 private:
  std::uint64_t state_;
};

}  // namespace

DenseLayer::DenseLayer(std::size_t inputs, std::size_t outputs, float size, std::uint64_t seed)
    : inputs_(inputs),
      outputs_(outputs),
      weights_((inputs + 1) * outputs),
      averages_(weights_.size()),
      squares_(weights_.size()) {
  Noise noise(seed);
  for (std::size_t w = 0; w < weights_.size(); ++w) {
    const bool isAdded = w / kBlock % (inputs + 1) == inputs;
    weights_[w] = isAdded ? 0.0f : noise.next() * size;
  }
  steady_ = weights_;
  published_ = weights_;
}

void DenseLayer::run(const std::vector<float>& weights, const float* in, float* out,
                     std::size_t examples) const {
  const std::size_t blockSize = kBlock * (inputs_ + 1);
  const std::size_t inGroups = examples / kTogether * kTogether;
  for (std::size_t block = 0; block < outputs_ / kBlock && inGroups > 0; ++block) {
    for (std::size_t e = 0; e < inGroups; e += kTogether) {
      multiplyExamples(&weights[block * blockSize], in + e * inputs_, inputs_,
                       out + e * outputs_ + block * kBlock, outputs_);
    }
  }
  for (std::size_t e = inGroups; e < examples; ++e) {
    const float* const from = in + e * inputs_;
    float* const to = out + e * outputs_;
    std::size_t block = 0;
    for (; block + kTogether <= outputs_ / kBlock; block += kTogether) {
      multiplyBlocks<kTogether>(&weights[block * blockSize], from, inputs_, to + block * kBlock);
    }
    for (; block < outputs_ / kBlock; ++block) {
      multiplyBlocks<1>(&weights[block * blockSize], from, inputs_, to + block * kBlock);
    }
  }
}

void DenseLayer::addGradient(const float* in, const float* slopes, std::size_t examples,
                             float* gradient) const {
  for (std::size_t block = 0; block < outputs_; block += kBlock) {
    for (std::size_t first = 0; first < examples; first += kTogether) {
      const std::size_t count = std::min(kTogether, examples - first);
      std::array<Block, kTogether> slope;
      for (std::size_t e = 0; e < count; ++e) slope[e] = loadBlock(slopes + (first + e) * outputs_ + block);
      float* g = gradient + block * (inputs_ + 1);
      for (std::size_t i = 0; i <= inputs_; ++i, g += kBlock) {
        Block total = loadBlock(g);
        for (std::size_t e = 0; e < count; ++e) {
          addProduct(total, slope[e], Float4::all(i < inputs_ ? in[(first + e) * inputs_ + i] : 1.0f));
        }
        storeBlock(total, g);
      }
    }
  }
}

void DenseLayer::findInputSlopes(const float* slopes, float* inputSlopes, std::size_t examples) const {
  std::fill_n(inputSlopes, examples * inputs_, 0.0f);
  for (std::size_t block = 0; block < outputs_; block += kBlock) {
    for (std::size_t e = 0; e < examples; ++e) {
      const Block slope = loadBlock(slopes + e * outputs_ + block);
      const float* w = &weights_[block * (inputs_ + 1)];
      for (std::size_t i = 0; i < inputs_; ++i, w += kBlock) inputSlopes[e * inputs_ + i] += dot(slope, w);
    }
  }
}

Trainer::Gradients Trainer::makeGradients(std::span<const DenseLayer> layers) {
  Gradients gradients;
  for (const DenseLayer& layer : layers) gradients.emplace_back(layer.weights());
  return gradients;
}

void Trainer::learn(std::span<DenseLayer> layers, std::span<const Gradients* const> parts,
                    std::size_t examples, float rate, WorkerPool& workers) {
  fadeAverages_ *= kKeepAverage;
  fadeSquares_ *= kKeepSquare;
  lessons_ += 1.0f;
  // At first, only the most recent weights are any good.
  const Float4 catchUp = Float4::all(1.0f - std::min(kKeepSteady, (1.0f + lessons_) / (10.0f + lessons_)));
  const Float4 step = Float4::all(rate / (1.0f - fadeAverages_));
  const Float4 squareScale = Float4::all(1.0f / (1.0f - fadeSquares_));
  const Float4 share = Float4::all(1.0f / static_cast<float>(examples));
  const Float4 keep = Float4::all(1.0f - rate * kShrink);

  struct Chunk {
    std::size_t layer;
    std::size_t begin;
  };
  std::vector<Chunk> chunks;
  for (std::size_t i = 0; i < layers.size(); ++i) {
    for (std::size_t at = 0; at < layers[i].weights_.size(); at += kChunk) chunks.push_back({i, at});
  }
  workers.run(chunks.size(), [&](std::size_t c) {
    const auto [index, begin] = chunks[c];
    DenseLayer& layer = layers[index];
    const std::size_t end = std::min(begin + kChunk, layer.weights_.size());
    for (std::size_t w = begin; w < end; w += 4) {
      Float4 gradient = Float4::zero();
      for (const Gradients* part : parts) gradient = gradient + Float4::load(&(*part)[index][w]);
      gradient = gradient * share;
      const Float4 average = (Float4::load(&layer.averages_[w]) * Float4::all(kKeepAverage))
                                 .plusProduct(gradient, Float4::all(1.0f - kKeepAverage));
      const Float4 square = (Float4::load(&layer.squares_[w]) * Float4::all(kKeepSquare))
                                .plusProduct(gradient * gradient, Float4::all(1.0f - kKeepSquare));
      average.store(&layer.averages_[w]);
      square.store(&layer.squares_[w]);
      const Float4 usual = (square * squareScale).squareRoot() + Float4::all(1e-8f);
      const Float4 weight = Float4::load(&layer.weights_[w]) * keep - step * average / usual;
      weight.store(&layer.weights_[w]);
      const Float4 steady = Float4::load(&layer.steady_[w]);
      steady.plusProduct(weight - steady, catchUp).store(&layer.steady_[w]);
    }
  });
}

}  // namespace silpack
