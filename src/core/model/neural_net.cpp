#include "core/model/neural_net.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "core/model/activation.h"
#include "core/team.h"

namespace silpack {
namespace {

constexpr float kFirstOutputWeight = 0.02f;
constexpr std::size_t kWeightsPerNanosecond = 40;  // roughly what one thread can multiply

}  // namespace

NeuralNet::NeuralNet(const std::vector<std::size_t>& widths, std::uint64_t seed) {
  for (std::size_t i = 0; i + 1 < widths.size(); ++i) {
    const bool isLast = i + 2 == widths.size();
    const float size = isLast ? kFirstOutputWeight : std::sqrt(3.0f / static_cast<float>(widths[i]));
    layers_.emplace_back(widths[i], widths[i + 1], size, seed * widths.size() + i);
  }
}

NeuralNet::Shard NeuralNet::makeShard(std::size_t examples) const {
  Shard shard;
  shard.examples_ = examples;
  shard.values_.emplace_back(examples * inputs());
  std::size_t widest = inputs();
  for (const DenseLayer& layer : layers_) {
    shard.values_.emplace_back(examples * layer.outputs());
    shard.bends_.emplace_back(examples * layer.outputs());
    widest = std::max(widest, layer.outputs());
  }
  shard.gradients_ = Trainer::makeGradients(layers_);
  shard.slopes_.resize(examples * widest);
  shard.nextSlopes_.resize(examples * widest);
  return shard;
}

void NeuralNet::run(Shard& shard) const {
  for (std::size_t i = 0; i < layers_.size(); ++i) {
    layers_[i].run(shard.values_[i].data(), shard.values_[i + 1].data(), shard.examples_);
    if (i + 1 < layers_.size()) activate(shard.values_[i + 1], shard.bends_[i]);
  }
}

void NeuralNet::predict(Shard& shard) const {
  for (std::size_t i = 0; i < layers_.size(); ++i) {
    const DenseLayer& layer = layers_[i];
    const float* const in = shard.values_[i].data();
    float* const out = shard.values_[i + 1].data();
    if (shard.examples_ == 1) {
      myTeam().run(layer.weights() / kWeightsPerNanosecond, [&](std::size_t share, std::size_t shares) {
        layer.predict(in, out, shareOf(layer.blocks(), share, shares, 2));
      });
    } else {
      layer.predict(in, out, shard.examples_);
    }
    if (i + 1 < layers_.size()) activate(shard.values_[i + 1]);
  }
}

void NeuralNet::publish() {
  for (DenseLayer& layer : layers_) layer.publish();
}

void NeuralNet::findGradients(Shard& shard) const {
  for (std::size_t i = layers_.size(); i-- > 0;) {
    const AlignedVector<float>& in = shard.values_[i];
    const DenseLayer& layer = layers_[i];
    AlignedVector<float>& gradient = shard.gradients_[i];
    std::fill(gradient.begin(), gradient.end(), 0.0f);
    layer.addGradient({0, layer.blocks()}, {0, layer.inputs()}, in.data(), shard.slopes_.data(),
                      shard.examples_, gradient.data());
    if (i == 0) break;
    std::fill_n(shard.nextSlopes_.begin(), in.size(), 0.0f);
    layer.addInputSlopes({0, layer.inputs()}, shard.slopes_.data(), shard.nextSlopes_.data(),
                         shard.examples_);
    multiply(std::span(shard.nextSlopes_).first(in.size()), shard.bends_[i - 1]);
    std::swap(shard.slopes_, shard.nextSlopes_);
  }
}

void NeuralNet::learn(std::span<const Shard> shards, float rate, WorkerPool& workers, float keepSteady) {
  std::vector<const Trainer::Gradients*> parts;
  std::size_t examples = 0;
  for (const Shard& shard : shards) {
    parts.push_back(&shard.gradients_);
    examples += shard.examples_;
  }
  trainer_.learn(layers_, parts, examples, rate, workers, keepSteady);
}

}  // namespace silpack
