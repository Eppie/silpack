#include "core/model/neural_net.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include "core/model/float4.h"

namespace silpack {
namespace {

constexpr std::size_t kBlock = NeuralNet::kBlock;
constexpr std::size_t kTogether = 4;  // examples that are handled at once

constexpr float kSteepness = 1.7f;  // of the step from negative to positive numbers
constexpr float kKeepAverage = 0.9f;
constexpr float kKeepSquare = 0.995f;
constexpr float kKeepSteady = 0.9995f;
constexpr float kShrink = 0.1f;  // how fast weights that are not needed go to zero, times the rate
constexpr float kFirstOutputWeight = 0.02f;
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

// One block of the later layer, for `kCount` examples whose numbers are `stride` apart.
template <std::size_t kCount>
void multiplyBlock(const float* weights, const float* in, std::size_t from, float* out, std::size_t to) {
  std::array<Block, kCount> totals;
  for (Block& total : totals) total.fill(Float4::zero());
  for (std::size_t i = 0; i < from; ++i, weights += kBlock) {
    const Block row = loadBlock(weights);
    for (std::size_t e = 0; e < kCount; ++e) addProduct(totals[e], row, Float4::all(in[e * from + i]));
  }
  const Block added = loadBlock(weights);
  for (std::size_t e = 0; e < kCount; ++e) {
    addProduct(totals[e], added, Float4::all(1.0f));
    storeBlock(totals[e], out + e * to);
  }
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

NeuralNet::NeuralNet(std::vector<std::size_t> widths, std::uint64_t seed) : widths_(std::move(widths)) {
  Noise noise(seed);
  for (std::size_t i = 0; i + 1 < widths_.size(); ++i) {
    Layer& layer = layers_.emplace_back();
    layer.from = widths_[i];
    layer.to = widths_[i + 1];
    const std::size_t count = (layer.from + 1) * layer.to;
    layer.weights.resize(count);
    layer.averages.resize(count);
    layer.squares.resize(count);
    const bool isLast = i + 2 == widths_.size();
    const float size = isLast ? kFirstOutputWeight : std::sqrt(3.0f / static_cast<float>(layer.from));
    for (std::size_t w = 0; w < count; ++w) {
      const bool isAdded = w / kBlock % (layer.from + 1) == layer.from;
      layer.weights[w] = isAdded ? 0.0f : noise.next() * size;
    }
    layer.steady = layer.weights;
    layer.published = layer.weights;
  }
}

NeuralNet::Shard NeuralNet::makeShard(std::size_t examples) const {
  Shard shard;
  shard.examples_ = examples;
  for (const std::size_t width : widths_) shard.values_.emplace_back(examples * width);
  shard.bends_ = shard.values_;
  for (const Layer& layer : layers_) shard.gradients_.emplace_back(layer.weights.size());
  const std::size_t widest = *std::max_element(widths_.begin(), widths_.end());
  shard.slopes_.resize(examples * widest);
  shard.nextSlopes_.resize(examples * widest);
  return shard;
}

void NeuralNet::run(Shard& shard) const { run(shard, &Layer::weights); }
void NeuralNet::predict(Shard& shard) const { run(shard, &Layer::published); }

void NeuralNet::publish() {
  for (Layer& layer : layers_) layer.published = layer.steady;
}

void NeuralNet::run(Shard& shard, std::vector<float> Layer::* kind) const {
  for (std::size_t i = 0; i < layers_.size(); ++i) {
    const std::size_t from = layers_[i].from;
    const std::size_t to = layers_[i].to;
    const std::vector<float>& weights = layers_[i].*kind;
    const float* const in = shard.values_[i].data();
    float* const out = shard.values_[i + 1].data();
    for (std::size_t block = 0; block < to; block += kBlock) {
      const float* const w = &weights[block * (from + 1)];
      std::size_t e = 0;
      for (; e + kTogether <= shard.examples_; e += kTogether) {
        multiplyBlock<kTogether>(w, in + e * from, from, out + e * to + block, to);
      }
      for (; e < shard.examples_; ++e) multiplyBlock<1>(w, in + e * from, from, out + e * to + block, to);
    }
    if (i + 1 == layers_.size()) break;
    // Each number x becomes x * logistic(1.7x), which has no sudden bend at 0.
    const Float4 one = Float4::all(1.0f);
    for (std::size_t k = 0; k < shard.examples_ * to; k += 4) {
      const Float4 x = Float4::load(out + k);
      const Float4 steep = x * Float4::all(kSteepness);
      const Float4 share = logistic(steep);
      (x * share).store(out + k);
      (share + steep * share * (one - share)).store(&shard.bends_[i + 1][k]);
    }
  }
}

void NeuralNet::findGradients(Shard& shard) const {
  for (std::size_t i = layers_.size(); i-- > 0;) {
    const std::size_t from = layers_[i].from;
    const std::size_t to = layers_[i].to;
    const std::vector<float>& weights = layers_[i].weights;
    const float* const in = shard.values_[i].data();
    const float* const slopes = shard.slopes_.data();
    std::vector<float>& gradient = shard.gradients_[i];
    std::fill(gradient.begin(), gradient.end(), 0.0f);
    for (std::size_t block = 0; block < to; block += kBlock) {
      for (std::size_t first = 0; first < shard.examples_; first += kTogether) {
        const std::size_t count = std::min(kTogether, shard.examples_ - first);
        std::array<Block, kTogether> slope;
        for (std::size_t e = 0; e < count; ++e) slope[e] = loadBlock(slopes + (first + e) * to + block);
        float* g = &gradient[block * (from + 1)];
        for (std::size_t k = 0; k <= from; ++k, g += kBlock) {
          Block total = loadBlock(g);
          for (std::size_t e = 0; e < count; ++e) {
            addProduct(total, slope[e], Float4::all(k < from ? in[(first + e) * from + k] : 1.0f));
          }
          storeBlock(total, g);
        }
      }
    }
    if (i == 0) break;

    // The slopes for the earlier layer.
    std::vector<float>& next = shard.nextSlopes_;
    std::fill_n(next.begin(), shard.examples_ * from, 0.0f);
    for (std::size_t block = 0; block < to; block += kBlock) {
      for (std::size_t e = 0; e < shard.examples_; ++e) {
        const Block slope = loadBlock(slopes + e * to + block);
        const float* w = &weights[block * (from + 1)];
        for (std::size_t k = 0; k < from; ++k, w += kBlock) next[e * from + k] += dot(slope, w);
      }
    }
    for (std::size_t k = 0; k < shard.examples_ * from; ++k) next[k] *= shard.bends_[i][k];
    std::swap(shard.slopes_, shard.nextSlopes_);
  }
}

// This is the method known as Adam: each weight moves by its average gradient, divided by how
// large its gradients usually are.
void NeuralNet::learn(std::span<const Shard> shards, float rate, WorkerPool& workers) {
  std::size_t examples = 0;
  for (const Shard& shard : shards) examples += shard.examples_;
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
  for (std::size_t i = 0; i < layers_.size(); ++i) {
    for (std::size_t at = 0; at < layers_[i].weights.size(); at += kChunk) chunks.push_back({i, at});
  }
  workers.run(chunks.size(), [&](std::size_t c) {
    Layer& layer = layers_[chunks[c].layer];
    const std::size_t end = std::min(chunks[c].begin + kChunk, layer.weights.size());
    for (std::size_t w = chunks[c].begin; w < end; w += 4) {
      Float4 gradient = Float4::zero();
      for (const Shard& shard : shards) {
        gradient = gradient + Float4::load(&shard.gradients_[chunks[c].layer][w]);
      }
      gradient = gradient * share;
      const Float4 average = (Float4::load(&layer.averages[w]) * Float4::all(kKeepAverage))
                                 .plusProduct(gradient, Float4::all(1.0f - kKeepAverage));
      const Float4 square = (Float4::load(&layer.squares[w]) * Float4::all(kKeepSquare))
                                .plusProduct(gradient * gradient, Float4::all(1.0f - kKeepSquare));
      average.store(&layer.averages[w]);
      square.store(&layer.squares[w]);
      const Float4 usual = (square * squareScale).squareRoot() + Float4::all(1e-8f);
      const Float4 weight = Float4::load(&layer.weights[w]) * keep - step * average / usual;
      weight.store(&layer.weights[w]);
      const Float4 steady = Float4::load(&layer.steady[w]);
      steady.plusProduct(weight - steady, catchUp).store(&layer.steady[w]);
    }
  });
}

}  // namespace silpack
