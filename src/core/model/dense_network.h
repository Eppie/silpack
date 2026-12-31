#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/memory.h"
#include "core/model/dense_layer.h"
#include "core/parallel.h"

namespace silpack {

// A feedforward network with Swish activations between dense layers.
// The last layer is linear. Each thread can process a separate batch shard.
class DenseNetwork {
 public:
  /// The width of every layer but the first must be a multiple of this.
  static constexpr std::size_t kBlock = DenseLayer::kBlock;

  /// The layers from the inputs to the outputs. `seed` makes one network different from another.
  DenseNetwork(const std::vector<std::size_t>& widths, std::uint64_t seed);

  std::size_t inputs() const { return layers_.front().inputs(); }
  std::size_t outputs() const { return layers_.back().outputs(); }

  /// Per-shard buffers for the forward and backward passes.
  class BatchShard {
   public:
    /// To be filled in by the caller, one example after another.
    std::span<float> inputs() { return activations_.front(); }
    std::span<const float> outputs() const { return activations_.back(); }
    /// Fill the output-sized prefix with loss gradients before calling backward().
    std::span<float> outputGradientBuffer() { return delta_; }

   private:
    friend class DenseNetwork;
    std::size_t examples_ = 0;
    std::vector<AlignedVector<float>> activations_;            // by layer
    std::vector<AlignedVector<float>> activationDerivatives_;  // for the backward pass
    AdamWTrainer::Gradients gradients_;
    AlignedVector<float> delta_;
    AlignedVector<float> nextDelta_;
  };
  BatchShard makeBatchShard(std::size_t examples) const;

  /// Compute outputs and activation derivatives with the current weights.
  void forward(BatchShard& shard) const;
  /// Use the moving average saved by publishWeights(). This can run during training.
  /// The calling thread's team shares the work for a single example.
  void predict(BatchShard& shard) const;
  void publishWeights();
  /// Backpropagate the output gradients into this shard's parameter gradients.
  void backward(BatchShard& shard) const;
  /// Apply one AdamW update using all the batch shards.
  void step(std::span<const BatchShard> shards, float learningRate, WorkerPool& workers,
            float maxEmaDecay = AdamWTrainer::kMaxEmaDecay);

 private:
  std::vector<DenseLayer> layers_;
  AdamWTrainer optimizer_;
};

}  // namespace silpack
