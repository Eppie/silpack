#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/memory.h"
#include "core/model/dense_layer.h"
#include "core/parallel.h"

namespace silpack {

// A small neural network: layers of numbers, each a weighted sum of all the numbers in the layer
// before it, with an activation in between.
//
// It learns from examples in batches. Shards of a batch can be handled by different threads.
class NeuralNet {
 public:
  /// The width of every layer but the first must be a multiple of this.
  static constexpr std::size_t kBlock = DenseLayer::kBlock;

  /// The layers from the inputs to the outputs. `seed` makes one network different from another.
  NeuralNet(const std::vector<std::size_t>& widths, std::uint64_t seed);

  std::size_t inputs() const { return layers_.front().inputs(); }
  std::size_t outputs() const { return layers_.back().outputs(); }

  /// Where a shard of examples is worked out.
  class Shard {
   public:
    /// To be filled in by the caller, one example after another.
    std::span<float> inputs() { return values_.front(); }
    std::span<const float> outputs() const { return values_.back(); }
    /// How the error changes with each output. Also to be filled in, before findGradients().
    std::span<float> slopes() { return slopes_; }

   private:
    friend class NeuralNet;
    std::size_t examples_ = 0;
    std::vector<AlignedVector<float>> values_;  // by layer
    std::vector<AlignedVector<float>> bends_;   // the slopes of the activations
    Trainer::Gradients gradients_;
    AlignedVector<float> slopes_;
    AlignedVector<float> nextSlopes_;
  };
  Shard makeShard(std::size_t examples) const;

  /// Works out the outputs.
  void run(Shard& shard) const;
  /// The same with weights that are better at predicting: the average of what they have been of
  /// late, as of the last publish(). Unlike everything else, this may be done while learning. The
  /// team of the calling thread helps with single examples.
  void predict(Shard& shard) const;
  void publish();
  /// Works out how the error changes with each weight.
  void findGradients(Shard& shard) const;
  /// Adjusts the weights to make the errors in all these shards smaller.
  void learn(std::span<const Shard> shards, float rate, WorkerPool& workers,
             float keepSteady = Trainer::kKeepSteady);

 private:
  std::vector<DenseLayer> layers_;
  Trainer trainer_;
};

}  // namespace silpack
