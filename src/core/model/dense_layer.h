#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/memory.h"
#include "core/parallel.h"
#include "core/team.h"

namespace silpack {

// One layer of a neural network: each of its outputs is a weighted sum of all inputs, plus a
// constant.
//
// It also keeps an average of what the weights have been of late, which is better at predicting.
// predict() uses that average as of the last publish(), so it may run while the layer learns.
class DenseLayer {
 public:
  /// The number of outputs must be a multiple of this.
  static constexpr std::size_t kBlock = 16;

  /// The weights begin as random numbers up to `size`.
  DenseLayer(std::size_t inputs, std::size_t outputs, float size, std::uint64_t seed);

  std::size_t inputs() const { return inputs_; }
  std::size_t outputs() const { return outputs_; }
  std::size_t blocks() const { return outputs_ / kBlock; }
  std::size_t weights() const { return weights_.size(); }

  /// Works out the outputs for a number of examples, which come one after another.
  void run(const float* in, float* out, std::size_t examples) const { run(weights_, in, out, examples); }
  void predict(const float* in, float* out, std::size_t examples) const {
    run(published_, in, out, examples);
  }
  /// Only some blocks of the outputs, for one example. `out` is for all of them.
  void predict(const float* in, float* out, Range blocks) const { runOne(published_, in, out, blocks); }
  void publish() { published_ = steady_; }

  /// `slopes` says how the error changes with each output. This adds how it changes with the weights
  /// between some of the inputs and some blocks of outputs, so that different threads can do
  /// different ones. `in` has nothing but these inputs. The last ones include the constants.
  void addGradient(Range blocks, Range inputs, const float* in, const float* slopes, std::size_t examples,
                   float* gradient) const;
  /// Adds how the error changes with some of the inputs. `inputSlopes` has nothing but these.
  void addInputSlopes(Range inputs, const float* slopes, float* inputSlopes, std::size_t examples) const;

 private:
  friend class Trainer;

  void run(const AlignedVector<float>& weights, const float* in, float* out, std::size_t examples) const;
  void runOne(const AlignedVector<float>& weights, const float* in, float* out, Range blocks) const;

  /// Brings turned_ up to date for a block of inputs.
  void turn(std::size_t block);

  std::size_t inputs_;
  std::size_t outputs_;
  // In blocks for kBlock outputs. A block has one row for each input, and another that is simply
  // added.
  AlignedVector<float> weights_;
  AlignedVector<float> averages_;  // of the gradients
  AlignedVector<float> squares_;   // the same for their squares
  AlignedVector<float> steady_;    // the average of the weights
  AlignedVector<float> published_;
  std::size_t inputBlocks_;
  // The weights in blocks for kBlock inputs, with one row for each output.
  AlignedVector<float> turned_;
};

// Adjusts the weights of some layers to make the errors smaller. The method is known as Adam: each
// weight moves by its average gradient, divided by how large its gradients usually are.
class Trainer {
 public:
  /// What a part of the examples says about each weight, by layer.
  using Gradients = std::vector<AlignedVector<float>>;
  static Gradients makeGradients(std::span<const DenseLayer> layers);

  static constexpr float kKeepSteady = 0.9995f;
  /// The gradients of all parts are added up. keepSteady limits the share
  /// of older weights retained for prediction after each update.
  void learn(std::span<DenseLayer> layers, std::span<const Gradients* const> parts, std::size_t examples,
             float rate, WorkerPool& workers, float keepSteady = kKeepSteady);

 private:
  float fadeAverages_ = 1.0f;  // how much the averages still remember of the zeros they began as
  float fadeSquares_ = 1.0f;
  float lessons_ = 0.0f;  // how often it has learned
};

}  // namespace silpack
