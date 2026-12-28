#include "core/model/dense_layer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <type_traits>

#include "core/model/float16.h"
#include "core/team.h"

namespace silpack {
namespace {

constexpr std::size_t kBlock = DenseLayer::kBlock;
constexpr std::size_t kTogether = 4;  // examples, or blocks of one example, that are handled at once

// The same when adding up gradients: as many as there are registers for.
#if defined(__AVX512F__)
constexpr std::size_t kInGradient = 8;
#else
constexpr std::size_t kInGradient = 4;
#endif
constexpr std::size_t kInputsAtOnce = 96;

constexpr float kKeepAverage = 0.9f;
constexpr float kKeepSquare = 0.995f;
constexpr float kShrink = 0.1f;       // how fast weights that are not needed go to zero, times the rate
constexpr std::size_t kChunk = 8192;  // weights that one thread adjusts at a time

using Block = Float16;
static_assert(Block::kSize == kBlock);

/// Four numbers to multiply blocks with, one at a time.
struct Factors {
#if defined(__ARM_NEON)
  explicit Factors(const float* from) : v(vld1q_f32(from)) {}
  /// total + block * the kth number
  template <int k>
  Block addProduct(Block total, Block block) const {
    return {{{vfmaq_laneq_f32(total.low.low.v, block.low.low.v, v, k)},
             {vfmaq_laneq_f32(total.low.high.v, block.low.high.v, v, k)}},
            {{vfmaq_laneq_f32(total.high.low.v, block.high.low.v, v, k)},
             {vfmaq_laneq_f32(total.high.high.v, block.high.high.v, v, k)}}};
  }
  float32x4_t v;
#else
  explicit Factors(const float* from) : v(from) {}
  template <int k>
  Block addProduct(Block total, Block block) const {
    return total.plusProduct(block, Block::all(v[k]));
  }
  const float* v;
#endif
};

template <typename Work>
void forEachLane(const Work& work) {
  work(std::integral_constant<int, 0>());
  work(std::integral_constant<int, 1>());
  work(std::integral_constant<int, 2>());
  work(std::integral_constant<int, 3>());
}

/// One block of outputs for several examples, without the constants. Can add to what is there.
template <std::size_t kExamples, bool kAdds>
void multiplyExamples(const float* weights, const float* in, std::size_t inputs, float* out,
                      std::size_t outputs) {
  std::array<Block, kExamples> totals;
  for (std::size_t e = 0; e < kExamples; ++e)
    totals[e] = kAdds ? Block::load(out + e * outputs) : Block::zero();
  std::size_t i = 0;
  for (; i + 4 <= inputs; i += 4, weights += 4 * kBlock) {
    const auto addRow = [&]<int k>(std::integral_constant<int, k>) {
      const Block row = Block::load(weights + k * kBlock);
      for (std::size_t e = 0; e < kExamples; ++e)
        totals[e] = Factors(in + e * inputs + i).addProduct<k>(totals[e], row);
    };
    forEachLane(addRow);
  }
  for (; i < inputs; ++i, weights += kBlock) {
    const Block row = Block::load(weights);
    for (std::size_t e = 0; e < kExamples; ++e)
      totals[e] = totals[e].plusProduct(row, Block::all(in[e * inputs + i]));
  }
  for (std::size_t e = 0; e < kExamples; ++e) totals[e].store(out + e * outputs);
}

/// Adds up the gradient of the weights between some inputs and a block of outputs.
template <std::size_t kExamples>
void addExamples(const float* in, std::size_t inputs, const float* slopes, std::size_t outputs, Range some,
                 float* rows) {
  std::array<Block, kExamples> slope;
  for (std::size_t e = 0; e < kExamples; ++e) slope[e] = Block::load(slopes + e * outputs);
  std::size_t i = some.begin;
  for (; i + 4 <= some.end; i += 4) {
    const auto addTo = [&]<int k>(std::integral_constant<int, k>) {
      float* const row = rows + (i + k) * kBlock;
      Block total = Block::load(row);
      for (std::size_t e = 0; e < kExamples; ++e)
        total = Factors(in + e * inputs + i).addProduct<k>(total, slope[e]);
      total.store(row);
    };
    forEachLane(addTo);
  }
  for (; i < some.end; ++i) {
    Block total = Block::load(rows + i * kBlock);
    for (std::size_t e = 0; e < kExamples; ++e)
      total = total.plusProduct(slope[e], Block::all(in[e * inputs + i]));
    total.store(rows + i * kBlock);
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
      squares_(weights_.size()),
      inputBlocks_((inputs + kBlock - 1) / kBlock),
      turned_(inputBlocks_ * kBlock * outputs) {
  Noise noise(seed);
  for (std::size_t w = 0; w < weights_.size(); ++w) {
    const bool isAdded = w / kBlock % (inputs + 1) == inputs;
    weights_[w] = isAdded ? 0.0f : noise.next() * size;
  }
  steady_ = weights_;
  published_ = weights_;
  for (std::size_t block = 0; block < inputBlocks_; ++block) turn(block);
}

void DenseLayer::run(const AlignedVector<float>& weights, const float* in, float* out,
                     std::size_t examples) const {
  const std::size_t blockSize = kBlock * (inputs_ + 1);
  const std::size_t inGroups = examples / kTogether * kTogether;
  for (std::size_t block = 0; block < outputs_ / kBlock && inGroups > 0; ++block) {
    const float* const rows = &weights[block * blockSize];
    const Block added = Block::load(rows + inputs_ * kBlock);
    for (std::size_t e = 0; e < inGroups; e += kTogether) {
      multiplyExamples<kTogether, false>(rows, in + e * inputs_, inputs_, out + e * outputs_ + block * kBlock,
                                         outputs_);
    }
    for (std::size_t e = 0; e < inGroups; ++e) {
      float* const to = out + e * outputs_ + block * kBlock;
      (Block::load(to) + added).store(to);
    }
  }
  for (std::size_t e = inGroups; e < examples; ++e)
    runOne(weights, in + e * inputs_, out + e * outputs_, {0, blocks()});
}

void DenseLayer::runOne(const AlignedVector<float>& weights, const float* in, float* out,
                        Range blocks) const {
  const std::size_t blockSize = kBlock * (inputs_ + 1);
  std::size_t block = blocks.begin;
  for (; block + kTogether <= blocks.end; block += kTogether)
    multiplyBlocks<kTogether>(&weights[block * blockSize], in, inputs_, out + block * kBlock);
  for (; block + 2 <= blocks.end; block += 2)
    multiplyBlocks<2>(&weights[block * blockSize], in, inputs_, out + block * kBlock);
  for (; block < blocks.end; ++block)
    multiplyBlocks<1>(&weights[block * blockSize], in, inputs_, out + block * kBlock);
}

void DenseLayer::addGradient(Range blocks, Range inputs, const float* in, const float* slopes,
                             std::size_t examples, float* gradient) const {
  const std::size_t width = inputs.end - inputs.begin;
  for (std::size_t block = blocks.begin; block < blocks.end; ++block) {
    const float* const slope = slopes + block * kBlock;
    float* const rows = gradient + (block * (inputs_ + 1) + inputs.begin) * kBlock;
    // The rows of this many inputs stay in the fastest cache for all examples.
    for (std::size_t first = 0; first < width; first += kInputsAtOnce) {
      const Range some = {first, std::min(first + kInputsAtOnce, width)};
      std::size_t e = 0;
      for (; e + kInGradient <= examples; e += kInGradient)
        addExamples<kInGradient>(in + e * width, width, slope + e * outputs_, outputs_, some, rows);
      for (; e < examples; ++e)
        addExamples<1>(in + e * width, width, slope + e * outputs_, outputs_, some, rows);
    }
    if (inputs.end < inputs_) continue;
    float* const constants = rows + width * kBlock;
    Block total = Block::load(constants);
    for (std::size_t e = 0; e < examples; ++e) total = total + Block::load(slope + e * outputs_);
    total.store(constants);
  }
}

void DenseLayer::addInputSlopes(Range inputs, const float* slopes, float* inputSlopes,
                                std::size_t examples) const {
  // With the weights turned around, this is the same as working out outputs.
  const std::size_t width = inputs.end - inputs.begin;
  const auto forExamples = [&]<std::size_t kCount>(std::integral_constant<std::size_t, kCount>,
                                                   std::size_t e) {
    const float* const slope = slopes + e * outputs_;
    float* const to = inputSlopes + e * width;
    const float* weights = &turned_[inputs.begin * outputs_];
    std::size_t i = 0;
    for (; i + kBlock <= width; i += kBlock, weights += kBlock * outputs_)
      multiplyExamples<kCount, true>(weights, slope, outputs_, to + i, width);
    if (i == width) return;
    std::array<float, kCount * kBlock> rest;
    multiplyExamples<kCount, false>(weights, slope, outputs_, rest.data(), kBlock);
    for (std::size_t k = 0; k < kCount; ++k) {
      for (std::size_t j = i; j < width; ++j) to[k * width + j] += rest[k * kBlock + j - i];
    }
  };
  std::size_t e = 0;
  for (; e + kTogether <= examples; e += kTogether)
    forExamples(std::integral_constant<std::size_t, kTogether>(), e);
  for (; e < examples; ++e) forExamples(std::integral_constant<std::size_t, 1>(), e);
}

void DenseLayer::turn(std::size_t block) {
  const std::size_t first = block * kBlock;
  const std::size_t count = std::min(kBlock, inputs_ - first);
  float* to = &turned_[first * outputs_];
  for (std::size_t o = 0; o < outputs_; o += kBlock) {
    const float* const from = &weights_[o * (inputs_ + 1) + first * kBlock];
    for (std::size_t k = 0; k < kBlock; ++k, to += kBlock) {
      for (std::size_t i = 0; i < count; ++i) to[i] = from[i * kBlock + k];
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

  constexpr std::size_t kBlocksAtOnce = 8;
  chunks.clear();
  for (std::size_t i = 0; i < layers.size(); ++i) {
    for (std::size_t at = 0; at < layers[i].inputBlocks_; at += kBlocksAtOnce) chunks.push_back({i, at});
  }
  workers.run(chunks.size(), [&](std::size_t c) {
    DenseLayer& layer = layers[chunks[c].layer];
    const std::size_t end = std::min(chunks[c].begin + kBlocksAtOnce, layer.inputBlocks_);
    for (std::size_t block = chunks[c].begin; block < end; ++block) layer.turn(block);
  });
}

}  // namespace silpack
