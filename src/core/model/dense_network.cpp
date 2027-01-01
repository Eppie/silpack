#include "core/model/dense_network.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "core/attributes.h"
#include "core/model/activation.h"
#include "core/team.h"

namespace silpack {
namespace {

constexpr float kOutputWeightScale = 0.02f;
constexpr std::size_t kWeightsPerNanosecond = 40;  // roughly what one thread can multiply

}  // namespace

SILPACK_MINSIZE DenseNetwork::DenseNetwork(const Array<std::size_t>& widths, std::uint64_t seed) {
  for (std::size_t i = 0; i + 1 < widths.size(); ++i) {
    const bool isLast = i + 2 == widths.size();
    const float initialScale = isLast ? kOutputWeightScale : std::sqrt(3.0f / static_cast<float>(widths[i]));
    layers_.emplace_back(widths[i], widths[i + 1], initialScale, seed * widths.size() + i);
  }
}

SILPACK_MINSIZE DenseNetwork::BatchShard DenseNetwork::makeBatchShard(std::size_t examples) const {
  BatchShard shard;
  shard.examples_ = examples;
  shard.activations_.emplace_back(examples * inputs());
  std::size_t widest = inputs();
  for (const DenseLayer& layer : layers_) {
    shard.activations_.emplace_back(examples * layer.outputs());
    shard.activationDerivatives_.emplace_back(examples * layer.outputs());
    widest = std::max(widest, layer.outputs());
  }
  shard.gradients_ = AdamWTrainer::makeGradients(layers_);
  shard.delta_.resize(examples * widest);
  shard.nextDelta_.resize(examples * widest);
  return shard;
}

void DenseNetwork::forward(BatchShard& shard) const {
  for (std::size_t i = 0; i < layers_.size(); ++i) {
    layers_[i].forward(shard.activations_[i].data(), shard.activations_[i + 1].data(), shard.examples_);
    if (i + 1 < layers_.size()) applySwish(shard.activations_[i + 1], shard.activationDerivatives_[i]);
  }
}

void DenseNetwork::predict(BatchShard& shard) const {
  for (std::size_t i = 0; i < layers_.size(); ++i) {
    const DenseLayer& layer = layers_[i];
    const float* const in = shard.activations_[i].data();
    float* const out = shard.activations_[i + 1].data();
    if (shard.examples_ == 1) {
      myTeam().run(layer.parameterCount() / kWeightsPerNanosecond,
                   [&](std::size_t share, std::size_t shares) {
                     layer.predict(in, out, shareOf(layer.blocks(), share, shares, 2));
                   });
    } else {
      layer.predict(in, out, shard.examples_);
    }
    if (i + 1 < layers_.size()) applySwish(shard.activations_[i + 1]);
  }
}

void DenseNetwork::publishWeights() {
  for (DenseLayer& layer : layers_) layer.publishWeights();
}

void DenseNetwork::backward(BatchShard& shard) const {
  for (std::size_t i = layers_.size(); i-- > 0;) {
    const AlignedVector<float>& in = shard.activations_[i];
    const DenseLayer& layer = layers_[i];
    AlignedVector<float>& gradient = shard.gradients_[i];
    std::fill(gradient.begin(), gradient.end(), 0.0f);
    layer.accumulateParameterGradients({0, layer.blocks()}, {0, layer.inputs()}, in.data(),
                                       shard.delta_.data(), shard.examples_, gradient.data());
    if (i == 0) break;
    std::fill_n(shard.nextDelta_.begin(), in.size(), 0.0f);
    layer.accumulateInputGradients({0, layer.inputs()}, shard.delta_.data(), shard.nextDelta_.data(),
                                   shard.examples_);
    multiply(std::span(shard.nextDelta_).first(in.size()), shard.activationDerivatives_[i - 1]);
    std::swap(shard.delta_, shard.nextDelta_);
  }
}

void DenseNetwork::step(std::span<const BatchShard> shards, float learningRate, WorkerPool& workers,
                        float maxEmaDecay) {
  Array<const AdamWTrainer::Gradients*> parts;
  std::size_t examples = 0;
  for (const BatchShard& shard : shards) {
    parts.push_back(&shard.gradients_);
    examples += shard.examples_;
  }
  optimizer_.step(layers_, parts, examples, learningRate, workers, maxEmaDecay);
}

}  // namespace silpack
