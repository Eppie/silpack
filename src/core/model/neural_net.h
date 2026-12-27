#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/model/worker_pool.h"

namespace silpack {

// A small neural network: layers of numbers, each a weighted sum of all the numbers in the layer
// before it. Between the layers, negative numbers are brought close to 0, which is what lets the
// network learn more than weighted sums.
//
// It learns from examples in batches. Shards of a batch can be handled by different threads.
class NeuralNet {
 public:
  /// The width of every layer but the first must be a multiple of this.
  static constexpr std::size_t kBlock = 16;

  /// The layers from the inputs to the outputs. `seed` makes one network different from another.
  NeuralNet(std::vector<std::size_t> widths, std::uint64_t seed);

  std::size_t inputs() const { return widths_.front(); }
  std::size_t outputs() const { return widths_.back(); }

  /// Where a shard of examples is worked out.
  class Shard {
   public:
    /// To be filled in by the caller, one example after another.
    std::span<float> inputs() { return values_.front(); }
    std::span<const float> outputs() const { return values_.back(); }
    /// How the error changes with each output. Also to be filled in, before learn().
    std::span<float> slopes() { return slopes_; }

   private:
    friend class NeuralNet;
    std::size_t examples_ = 0;
    std::vector<std::vector<float>> values_;     // by layer
    std::vector<std::vector<float>> bends_;      // how fast the values changed as negative ones shrank
    std::vector<std::vector<float>> gradients_;  // by layer, as the weights
    std::vector<float> slopes_;
    std::vector<float> nextSlopes_;
  };
  Shard makeShard(std::size_t examples) const;

  /// Works out the outputs.
  void run(Shard& shard) const;
  /// The same with weights that are better at predicting: the average of what they have been of
  /// late, as of the last publish(). Unlike everything else, this may be done while learning.
  void predict(Shard& shard) const;
  void publish();
  /// Works out how the error changes with each weight.
  void findGradients(Shard& shard) const;
  /// Adjusts the weights to make the errors in all these shards smaller.
  void learn(std::span<const Shard> shards, float rate, WorkerPool& workers);

 private:
  // The weights between two layers. They are in blocks for kBlock numbers of the later layer. A
  // block has one row for each number of the earlier layer, and another that is simply added.
  struct Layer {
    std::size_t from = 0;
    std::size_t to = 0;
    std::vector<float> weights;
    std::vector<float> averages;  // of the gradients
    std::vector<float> squares;   // the same for their squares
    std::vector<float> steady;    // the average of the weights
    std::vector<float> published;
  };

  void run(Shard& shard, std::vector<float> Layer::* weights) const;

  std::vector<std::size_t> widths_;
  std::vector<Layer> layers_;
  float fadeAverages_ = 1.0f;  // how much the averages still remember of the zeros they began as
  float fadeSquares_ = 1.0f;
  float lessons_ = 0.0f;  // how often it has learned
};

}  // namespace silpack
