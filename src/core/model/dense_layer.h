#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "core/array.h"
#include "core/memory.h"
#include "core/parallel.h"
#include "core/team.h"

namespace silpack {

// A dense layer computes a weighted sum of all inputs plus a bias for each output.
// forward() uses the live parameters. predict() reads the snapshot of the exponential
// moving average saved by publishWeights(), so it can run concurrently with training.
class DenseLayer {
 public:
  /// The number of outputs must be a multiple of this.
  static constexpr std::size_t kBlock = 16;

  /// The initial weights lie between −initialScale and initialScale.
  DenseLayer(std::size_t inputs, std::size_t outputs, float initialScale, std::uint64_t seed);

  std::size_t inputs() const { return inputs_; }
  std::size_t outputs() const { return outputs_; }
  std::size_t blocks() const { return outputs_ / kBlock; }
  std::size_t parameterCount() const { return weights_.size(); }

  /// Works out the outputs for a number of examples, which come one after another.
  void forward(const float* in, float* out, std::size_t examples) const {
    forward(weights_, in, out, examples);
  }
  void predict(const float* in, float* out, std::size_t examples) const {
    forward(publishedWeights_, in, out, examples);
  }
  /// Only some blocks of the outputs, for one example. `out` is for all of them.
  void predict(const float* in, float* out, Range blocks) const {
    forwardOne(publishedWeights_, in, out, blocks);
  }
  void publishWeights() { publishedWeights_ = emaWeights_; }

  /// Accumulate gradients for a range of input rows and output blocks. Each thread
  /// handles a separate range. The range ending at the last input includes the bias row.
  void accumulateParameterGradients(Range blocks, Range inputs, const float* in, const float* outputGradients,
                                    std::size_t examples, float* gradient) const;
  /// Accumulate the input gradients for just the selected range of inputs.
  void accumulateInputGradients(Range inputs, const float* outputGradients, float* inputGradients,
                                std::size_t examples) const;

 private:
  friend class AdamWTrainer;

  void forward(const AlignedVector<float>& weights, const float* in, float* out, std::size_t examples) const;
  void forwardOne(const AlignedVector<float>& weights, const float* in, float* out, Range blocks) const;

  /// Refresh one input block of the transposed weight matrix.
  void transposeBlock(std::size_t block);

  std::size_t inputs_;
  std::size_t outputs_;
  // Each block of kBlock outputs has one row per input followed by the bias row.
  AlignedVector<float> weights_;
  AlignedVector<float> firstMoments_;   // exponential average of the gradients
  AlignedVector<float> secondMoments_;  // exponential average of the squared gradients
  AlignedVector<float> emaWeights_;     // the average of the weights
  AlignedVector<float> publishedWeights_;
  std::size_t inputBlocks_;
  // The weights in blocks for kBlock inputs, with one row for each output.
  AlignedVector<float> transposedWeights_;
};

// AdamW averages the batch gradients, corrects the bias of both moments and
// applies weight decay independently of the adaptive gradient update.
class AdamWTrainer {
 public:
  /// Parameter gradients for a batch shard, indexed by layer.
  using Gradients = Array<AlignedVector<float>>;
  static Gradients makeGradients(std::span<const DenseLayer> layers);

  static constexpr float kMaxEmaDecay = 0.9995f;
  /// Sum the gradients from all shards and divide by the total number of examples.
  /// maxEmaDecay caps the fraction of the previous moving average to retain.
  void step(std::span<DenseLayer> layers, std::span<const Gradients* const> parts, std::size_t examples,
            float learningRate, WorkerPool& workers, float maxEmaDecay = kMaxEmaDecay);

 private:
  float beta1Power_ = 1.0f;  // for bias correction from zero initialization
  float beta2Power_ = 1.0f;
  float updateCount_ = 0.0f;  // for the moving average warm-up
};

}  // namespace silpack
