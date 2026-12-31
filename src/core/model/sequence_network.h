#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/assistant.h"
#include "core/memory.h"
#include "core/team.h"

namespace silpack {

// A small neural network that reads a sequence and forecasts what comes next. It keeps notes
// about the past in a number of cells, and learns by itself what is worth noting. What it
// finds differs enough from what contexts find to improve on them, though it is worse on its own.
//
// Its input is a few tokens at a time: numbers that stand for anything, such as "the last
// symbol was a 7" or "we are in a loop". It can have several outputs, for different kinds of
// symbols. In technical terms, this is a layer of gated recurrent units (GRU) with a softmax for
// each output, trained by truncated backpropagation through time and Adam.
class SequenceNetwork {
 public:
  struct Options {
    std::size_t tokens = 256;    // how many different ones there are
    std::size_t cells = 128;     // a multiple of 16
    std::size_t horizon = 16;    // how many steps back it looks for causes when it learns
    float rate = 0.002f;         // how fast the cells learn
    float outputRate = 0.02f;    // how fast the outputs learn
    float tokenMomentum = 0.9f;  // how much of the previous gradient average a token keeps
  };

  explicit SequenceNetwork(const Options& options);
  SequenceNetwork(const SequenceNetwork&) = delete;

  /// Becomes a copy of a network with the same options.
  void continueFrom(SequenceNetwork& other) {
    other.assistant_.wait();
    *this = other;
  }

  /// Adds an output for symbols with so many possible values, and returns its number.
  std::size_t addOutput(std::size_t values);

  /// Makes a step: takes in what is new since the last one.
  void advance(std::span<const std::uint32_t> tokens);
  /// The probability of each value of the next symbol, if it is of this kind.
  std::span<const float> forecast(std::size_t output);
  /// What the last forecast() returned.
  std::span<const float> lastForecast() const {
    return std::span(chances_).first(outputs_[lastOutput_].values);
  }
  /// Learns from the real value of the symbol that was forecast last. At most once for each step.
  void learn(std::uint32_t value);

  /// The same for symbols whose values come and go, such as words: forecasts which of `items`
  /// comes next. Each item number has weights of its own, made when it is first asked for.
  std::span<const float> forecastAmong(std::span<const std::uint32_t> items);
  /// Learns that the item at `chosen` among those of the last forecastAmong() came.
  void learnAmong(std::size_t chosen);

  /// Only tokens or items active in a section should contribute to that row.
  /// Call this after the common prefix, before any private updates.
  void prepareSharing(std::size_t commonItems = 0) {
    sharedTokens_.resize(fromTokens_.values.size() / (3 * cells_));
    sharedItems_.resize(commonItems);
    // A peer may train a newly allocated item before this worker sees it.
    reserveItems(commonItems);
  }
  /// Average learned weights of networks with the same shape and token numbering.
  /// Pause all predictions and training until every worker finishes its slice.
  static void synchronize(std::span<SequenceNetwork*> networks, std::size_t worker = 0,
                          std::size_t workers = 1, std::size_t commonItems = 0);
  // Temporarily borrow the network to train on another sequence. Switch
  // between sequences only at the end of a training window.
  void exchangeState(AlignedVector<float>& other) {
    if (other.empty()) other.resize(cells_);
    state_.swap(other);
  }
  std::size_t itemCount() const { return items_.values; }

 private:
  SequenceNetwork& operator=(const SequenceNetwork&) = default;

  // Parameters that are trained together, and what Adam remembers about each: the average of
  // its recent gradients, and of their squares.
  struct Parameters {
    explicit Parameters(std::size_t count)
        : values(count), gradients(count), averages(count), squares(count) {}
    AlignedVector<float> values;
    AlignedVector<float> gradients;
    AlignedVector<float> averages;
    AlignedVector<float> squares;
  };

  struct Output {
    std::size_t values = 0;
    AlignedVector<float> weights;  // a row for each value
    AlignedVector<float> biases;
  };

  // What is needed to go back through a step later.
  struct Step {
    std::vector<std::uint32_t> tokens;
    AlignedVector<float> before;   // the cells before the step
    AlignedVector<float> update;   // how much of each cell gets replaced
    AlignedVector<float> keep;     // how much of each cell the new content is based on
    AlignedVector<float> kept;     // before * keep
    AlignedVector<float> content;  // the new content
    AlignedVector<float> error;    // how the cells should have been different
  };

  void reserveItems(std::size_t count) {
    if (count <= items_.values) return;
    items_.values = count;
    items_.weights.resize(count * cells_);
    items_.biases.resize(count);
  }

  void learnFromSteps();
  /// Finds out from the finished steps how the weights should change.
  void collectGradients();
  void applyGradients();
  /// Adds up the gradients of one step. `error` is that of the cells after the step, and
  /// becomes that of the cells before it.
  /// The input gradient is kept until the batch of rows is complete.
  void goBack(const Step& step, AlignedVector<float>& error, float* inputGradient);
  void train(Parameters& parameters, std::size_t start, std::size_t count);

  std::vector<std::uint8_t> sharedTokens_;
  std::vector<std::uint8_t> sharedItems_;
  std::size_t cells_;
  float rate_;
  float outputRate_;
  float tokenMomentum_;
  std::vector<Output> outputs_;
  Output items_;  // a row for each item number
  std::vector<std::uint32_t> lastItems_;
  AlignedVector<float> itemChances_;

  // The input of a step is a sum over the tokens, the cells and a constant. For each cell, it has
  // three parts: for `update`, `keep` and `content`. They are stored one after the other.
  Parameters fromTokens_;
  Parameters fromCells_;
  Parameters constant_;
  std::vector<std::uint32_t> tokensToTrain_;

  AlignedVector<float> state_;  // the cells
  std::vector<Step> steps_;
  std::size_t stepsMade_ = 0;  // since it last learned from them
  std::vector<Step> finishedSteps_;
  bool hasGradients_ = false;  // or will have them once the assistant is done
  AlignedVector<float> input_;
  AlignedVector<float> chances_;
  AlignedVector<float> outputError_;
  AlignedVector<float> groupScores_;
  AlignedVector<float> groupErrors_;
  // For collectGradients().
  AlignedVector<float> backError_;
  AlignedVector<float> inputGradients_;
  std::size_t lastOutput_ = 0;
  float averagesFade_ = 1.0f;
  float squaresFade_ = 1.0f;

  Assistant assistant_;  // last, so that it is done before anything else goes away
};

}  // namespace silpack
