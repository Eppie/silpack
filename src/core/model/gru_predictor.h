#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/assistant.h"
#include "core/memory.h"
#include "core/team.h"

namespace silpack {

// A gated recurrent unit (GRU) with a hidden state shared by several softmax heads.
// Each step takes a list of token IDs. The heads learn from the current target
// immediately. The recurrent parameters use truncated backpropagation through
// time and delayed Adam updates.
class GruPredictor {
 public:
  struct Options {
    std::size_t tokenCount = 256;          // number of addressable input token rows
    std::size_t hiddenSize = 128;          // a multiple of 16
    std::size_t bpttWindow = 16;           // steps per truncated backward pass
    float recurrentLearningRate = 0.002f;  // for input tokens, recurrent weights and biases
    float outputLearningRate = 0.02f;      // for the output heads
    float tokenBeta1 = 0.9f;               // first-moment decay for token rows
  };

  explicit GruPredictor(const Options& options);
  GruPredictor(const GruPredictor&) = delete;

  /// Becomes a copy of a network with the same options.
  void continueFrom(GruPredictor& other) {
    other.assistant_.wait();
    *this = other;
  }

  /// Add a softmax head and return its index.
  std::size_t addOutputHead(std::size_t classCount);

  /// Advance the hidden state by one step using the current token IDs.
  void advance(std::span<const std::uint32_t> tokens);
  /// Predict the class probabilities for the selected head.
  std::span<const float> forecast(std::size_t output);
  /// What the last forecast() returned.
  std::span<const float> lastForecast() const {
    return std::span(probabilities_).first(outputHeads_[lastOutputHead_].classCount);
  }
  /// Learns from the real value of the symbol that was forecast last. At most once for each step.
  void learn(std::uint32_t value);

  /// Predict a distribution over candidate item IDs. Each ID has a weight row
  /// allocated on demand.
  std::span<const float> predictCandidates(std::span<const std::uint32_t> items);
  /// Train on the index of the chosen item in the last predictCandidates() list.
  void updateCandidates(std::size_t chosenIndex);

  /// Only tokens or items active in a section should contribute to that row.
  /// Call this after the common prefix, before any private updates.
  void prepareSharing(std::size_t commonItems = 0) {
    sharedTokens_.resize(tokenWeights_.values.size() / (3 * hiddenSize_));
    sharedItems_.resize(commonItems);
    // A peer may train a newly allocated item before this worker sees it.
    reserveItems(commonItems);
  }
  /// Average learned weights of networks with the same shape and token numbering.
  /// Pause all predictions and training until every worker finishes its slice.
  static void averageParameters(std::span<GruPredictor*> networks, std::size_t worker = 0,
                                std::size_t workers = 1, std::size_t commonItems = 0);
  // Temporarily borrow the network to train on another sequence. Switch
  // between sequences only at the end of a training window.
  void swapHiddenState(AlignedVector<float>& other) {
    if (other.empty()) other.resize(hiddenSize_);
    hiddenState_.swap(other);
  }
  std::size_t itemCount() const { return candidateHead_.classCount; }

 private:
  GruPredictor& operator=(const GruPredictor&) = default;

  // Parameters, accumulated gradients and the two Adam moment estimates.
  struct Parameters {
    explicit Parameters(std::size_t count)
        : values(count), gradients(count), firstMoments(count), secondMoments(count) {}
    AlignedVector<float> values;
    AlignedVector<float> gradients;
    AlignedVector<float> firstMoments;
    AlignedVector<float> secondMoments;
  };

  struct OutputHead {
    std::size_t classCount = 0;
    AlignedVector<float> weights;  // a row for each value
    AlignedVector<float> biases;
  };

  // Saved activations and output contributions for a single backward step.
  struct Step {
    std::vector<std::uint32_t> tokens;
    AlignedVector<float> previousState;       // hidden state at the start of the step
    AlignedVector<float> updateGate;          // fraction assigned to the candidate
    AlignedVector<float> resetGate;           // fraction of the previous state used to form the candidate
    AlignedVector<float> gatedPreviousState;  // previousState * resetGate
    AlignedVector<float> candidateState;      // nonlinear candidate activation
    AlignedVector<float> hiddenDelta;         // from target minus prediction, for additive updates
  };

  void reserveItems(std::size_t count) {
    if (count <= candidateHead_.classCount) return;
    candidateHead_.classCount = count;
    candidateHead_.weights.resize(count * hiddenSize_);
    candidateHead_.biases.resize(count);
  }

  void finishTrainingWindow();
  /// Accumulate recurrent, token and bias gradients for the completed window.
  void backpropagateWindow();
  void applyAdamUpdates();
  /// Propagate hiddenDelta from the end of this step to its start. Keep the
  /// preactivation gradient until the batch of recurrent rows is complete.
  void backpropagateStep(const Step& step, AlignedVector<float>& hiddenDelta, float* preactivationGradient);
  void updateAdamParameters(Parameters& parameters, std::size_t start, std::size_t count);

  std::vector<std::uint8_t> sharedTokens_;
  std::vector<std::uint8_t> sharedItems_;
  std::size_t hiddenSize_;
  float recurrentLearningRate_;
  float outputLearningRate_;
  float tokenBeta1_;
  std::vector<OutputHead> outputHeads_;
  OutputHead candidateHead_;  // a row for each item number
  std::vector<std::uint32_t> candidateIds_;
  AlignedVector<float> candidateProbabilities_;

  // Each row packs the update gate, reset gate and candidate in that order.
  Parameters tokenWeights_;
  Parameters recurrentWeights_;
  Parameters biases_;
  std::vector<std::uint32_t> activeTokenIds_;

  AlignedVector<float> hiddenState_;  // persists across training windows
  std::vector<Step> steps_;
  std::size_t stepsMade_ = 0;  // since it last learned from them
  std::vector<Step> finishedSteps_;
  bool gradientsPending_ = false;  // or will have them once the assistant is done
  AlignedVector<float> preactivations_;
  AlignedVector<float> probabilities_;
  AlignedVector<float> candidateHiddenDelta_;
  AlignedVector<float> groupLogits_;
  AlignedVector<float> groupHiddenDeltas_;
  // Scratch buffers for backpropagateWindow().
  AlignedVector<float> hiddenDelta_;
  AlignedVector<float> preactivationGradients_;
  std::size_t lastOutputHead_ = 0;
  float beta1Power_ = 1.0f;
  float beta2Power_ = 1.0f;

  Assistant assistant_;  // last, so that it is done before anything else goes away
};

}  // namespace silpack
