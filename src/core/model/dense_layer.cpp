#include "core/model/dense_layer.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "core/model/float16.h"

namespace silpack {
namespace {

constexpr std::size_t kBlock = DenseLayer::kBlock;
constexpr std::size_t kTogether = 4;  // examples, or blocks of one example, that are handled at once

constexpr std::size_t kInGradient = 8;  // the same when adding up gradients

constexpr float kKeepAverage = 0.9f;
constexpr float kKeepSquare = 0.995f;
constexpr float kShrink = 0.1f;       // how fast weights that are not needed go to zero, times the rate
constexpr std::size_t kChunk = 8192;  // weights that one thread adjusts at a time

using Block = Float16;
static_assert(Block::kSize == kBlock);

/// One block of outputs for several examples.
void multiplyExamples(const float* weights, const float* in, std::size_t inputs, float* out,
                      std::size_t outputs) {
  std::array<Block, kTogether> totals;
  totals.fill(Block::zero());
  for (std::size_t i = 0; i < inputs; ++i, weights += kBlock) {
    const Block row = Block::load(weights);
    for (std::size_t e = 0; e < kTogether; ++e)
      totals[e] = totals[e].plusProduct(row, Block::all(in[e * inputs + i]));
  }
  const Block added = Block::load(weights);
  for (std::size_t e = 0; e < kTogether; ++e) {
    totals[e] = totals[e].plusProduct(added, Block::all(1.0f));
    totals[e].store(out + e * outputs);
  }
}

/// Several blocks of outputs for one example.
template <std::size_t kBlocks>
void multiplyBlocks(const float* weights, const float* in, std::size_t inputs, float* out) {
  const std::size_t stride = (inputs + 1) * kBlock;
  std::array<Block, kBlocks> totals;
  totals.fill(Block::zero());
  for (std::size_t i = 0; i <= inputs; ++i, weights += kBlock) {
    const Block factor = Block::all(i < inputs ? in[i] : 1.0f);
    for (std::size_t b = 0; b < kBlocks; ++b)
      totals[b] = totals[b].plusProduct(Block::load(weights + b * stride), factor);
  }
  for (std::size_t b = 0; b < kBlocks; ++b) totals[b].store(out + b * kBlock);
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

void DenseLayer::run(const AlignedVector<float>& weights, const float* in, float* out,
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
    for (std::size_t first = 0; first < examples; first += kInGradient) {
      const std::size_t count = std::min(kInGradient, examples - first);
      std::array<Block, kInGradient> slope;
      for (std::size_t e = 0; e < count; ++e) slope[e] = Block::load(slopes + (first + e) * outputs_ + block);
      float* g = gradient + block * (inputs_ + 1);
      for (std::size_t i = 0; i <= inputs_; ++i, g += kBlock) {
        Block total = Block::load(g);
        for (std::size_t e = 0; e < count; ++e) {
          total = total.plusProduct(slope[e], Block::all(i < inputs_ ? in[(first + e) * inputs_ + i] : 1.0f));
        }
        total.store(g);
      }
    }
  }
}

void DenseLayer::findInputSlopes(const float* slopes, float* inputSlopes, std::size_t examples) const {
  // Adding up the numbers within a block is slow, so do that once for all blocks. The weights
  // of this many inputs fit in the fastest cache, where all examples can use them.
  constexpr std::size_t kInputsAtOnce = 64;
  const std::size_t stride = kBlock * (inputs_ + 1);
  const auto sumsOf = [&]<std::size_t kCount>(const float* slope, std::size_t input,
                                              std::array<Block, kCount>& totals) {
    totals.fill(Block::zero());
    const float* w = &weights_[input * kBlock];
    for (std::size_t block = 0; block < outputs_; block += kBlock, w += stride) {
      const Block s = Block::load(slope + block);
      for (std::size_t k = 0; k < kCount; ++k)
        totals[k] = totals[k].plusProduct(s, Block::load(w + k * kBlock));
    }
  };
  for (std::size_t first = 0; first < inputs_; first += kInputsAtOnce) {
    const std::size_t end = std::min(first + kInputsAtOnce, inputs_);
    for (std::size_t e = 0; e < examples; ++e) {
      const float* const slope = slopes + e * outputs_;
      float* const to = inputSlopes + e * inputs_;
      std::size_t i = first;
      for (; i + 4 <= end; i += 4) {
        std::array<Block, 4> totals;
        sumsOf(slope, i, totals);
        sums(sumOfQuarters(totals[0]), sumOfQuarters(totals[1]), sumOfQuarters(totals[2]),
             sumOfQuarters(totals[3]))
            .store(to + i);
      }
      for (; i < end; ++i) {
        std::array<Block, 1> total;
        sumsOf(slope, i, total);
        to[i] = sum(sumOfQuarters(total[0]));
      }
    }
  }
}

Trainer::Gradients Trainer::makeGradients(std::span<const DenseLayer> layers) {
  Gradients gradients;
  for (const DenseLayer& layer : layers) gradients.emplace_back(layer.weights());
  return gradients;
}

void Trainer::learn(std::span<DenseLayer> layers, std::span<const Gradients* const> parts,
                    std::size_t examples, float rate, WorkerPool& workers, float keepSteady) {
  fadeAverages_ *= kKeepAverage;
  fadeSquares_ *= kKeepSquare;
  lessons_ += 1.0f;
  // At first, only the most recent weights are any good.
  const Float16 catchUp = Float16::all(1.0f - std::min(keepSteady, (1.0f + lessons_) / (10.0f + lessons_)));
  const Float16 step = Float16::all(rate / (1.0f - fadeAverages_));
  const Float16 squareScale = Float16::all(1.0f / (1.0f - fadeSquares_));
  const Float16 share = Float16::all(1.0f / static_cast<float>(examples));
  const Float16 keep = Float16::all(1.0f - rate * kShrink);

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
    for (std::size_t w = begin; w < end; w += kBlock) {
      Float16 gradient = Float16::zero();
      for (const Gradients* part : parts) gradient = gradient + Float16::load(&(*part)[index][w]);
      gradient = gradient * share;
      const Float16 average = (Float16::load(&layer.averages_[w]) * Float16::all(kKeepAverage))
                                  .plusProduct(gradient, Float16::all(1.0f - kKeepAverage));
      const Float16 square = (Float16::load(&layer.squares_[w]) * Float16::all(kKeepSquare))
                                 .plusProduct(gradient * gradient, Float16::all(1.0f - kKeepSquare));
      average.store(&layer.averages_[w]);
      square.store(&layer.squares_[w]);
      const Float16 usual = (square * squareScale).squareRoot() + Float16::all(1e-8f);
      const Float16 weight = Float16::load(&layer.weights_[w]) * keep - step * average / usual;
      weight.store(&layer.weights_[w]);
      const Float16 steady = Float16::load(&layer.steady_[w]);
      steady.plusProduct(weight - steady, catchUp).store(&layer.steady_[w]);
    }
  });
}

}  // namespace silpack
