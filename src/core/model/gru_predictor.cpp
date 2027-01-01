#include "core/model/gru_predictor.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "core/attributes.h"
#include "core/callback.h"
#include "core/lcg32.h"
#include "core/model/activation.h"
#include "core/model/apple_sme.h"
#include "core/model/float32x16.h"
#include "core/model/stretch_squash.h"

namespace silpack {
namespace {

constexpr float kMinOutputDelta = 0.0005f;  // skip smaller output updates
constexpr float kBeta1 = 0.9f;
constexpr float kBeta2 = 0.999f;
constexpr float kAdamEpsilon = 1e-6f;

constexpr float kInitialTokenWeightScale = 0.3f;
constexpr float kUpdateGateBias = -1.0f;  // initially favor the previous state
constexpr float kResetGateBias = 1.0f;
constexpr float kMaxGateInput = 20.0f;
constexpr float kMaxLogitGap = 30.0f;

// Multiply several rows by the same vector. Every row has 16 partial sums, which are always
// added in the same order. Here and below, the vector length is a multiple of 16.
template <std::size_t Rows>
std::array<float, Rows> dotProducts(std::array<const float*, Rows> rows, const float* x, std::size_t count) {
  std::array<Float32x16, Rows> partial;
  partial.fill(Float32x16::zero());
  for (std::size_t i = 0; i < count; i += 16) {
    const auto v = Float32x16::load(x + i);
    for (std::size_t r = 0; r < Rows; ++r)
      partial[r] = partial[r].plusProduct(Float32x16::load(rows[r] + i), v);
  }
  std::array<float, Rows> products;
  if constexpr (Rows == 4) {
    sums(sumOfQuarters(partial[0]), sumOfQuarters(partial[1]), sumOfQuarters(partial[2]),
         sumOfQuarters(partial[3]))
        .store(products.data());
  } else {
    for (std::size_t r = 0; r < Rows; ++r) products[r] = sum(sumOfQuarters(partial[r]));
  }
  return products;
}

/// Adds factor * x to y.
void addScaled(float factor, const float* x, float* y, std::size_t count) {
  const Float32x16 f = Float32x16::all(factor);
  for (std::size_t i = 0; i < count; i += 16) {
    Float32x16::load(y + i).plusProduct(f, Float32x16::load(x + i)).store(y + i);
  }
}

// Read the original weight once for both the state error and the weight update.
void updateOutputRow(float error, float outputLearningRate, const float* state, float* weights, float* into,
                     std::size_t count) {
  const auto e = Float32x16::all(error);
  const auto scaled = Float32x16::all(error * outputLearningRate);
  for (std::size_t i = 0; i < count; i += 16) {
    const auto w = Float32x16::load(weights + i);
    Float32x16::load(into + i).plusProduct(e, w).store(into + i);
    w.plusProduct(scaled, Float32x16::load(state + i)).store(weights + i);
  }
}

constexpr std::size_t kRows = 8;

#if defined(SILPACK_APPLE_SME)
constexpr std::size_t kMatrixSteps = 128;
struct StateInputs {
  const float* previousState;
  const float* gatedPreviousState;
};

// The update and reset gates use the previous state. The candidate uses
// the reset-gated state. Update 32 rows and 32 columns of the recurrent
// gradient at once. Within a coefficient traverse steps in the same
// order as addRows, using a fused multiply-add every time.
__arm_new("za") __arm_locally_streaming
    __attribute__((target("sme"))) static void recurrentGradient(const StateInputs* states,
                                                                 const float* errors, float* gradient,
                                                                 std::size_t hiddenSize, std::size_t count,
                                                                 Range rows) {
  const auto all = svptrue_b32();
  const std::size_t stride = 3 * hiddenSize;
  for (std::size_t row = rows.begin; row < rows.end; row += 32) {
    for (std::size_t col = 0; col < stride; col += 32) {
      float* to = gradient + row * stride + col;
      for (unsigned i = 0; i < 16; ++i) {
        svld1_hor_za32(0, i, all, to + i * stride);
        svld1_hor_za32(1, i, all, to + i * stride + 16);
        svld1_hor_za32(2, i, all, to + (i + 16) * stride);
        svld1_hor_za32(3, i, all, to + (i + 16) * stride + 16);
      }
      for (std::size_t step = 0; step < count; ++step) {
        const float* x =
            (col < 2 * hiddenSize ? states[step].previousState : states[step].gatedPreviousState) + row;
        const float* dy = errors + step * stride + col;
        const auto a = svld1_f32(all, x), b = svld1_f32(all, x + 16);
        const auto c = svld1_f32(all, dy), d = svld1_f32(all, dy + 16);
        svmopa_za32_f32_m(0, all, all, a, c);
        svmopa_za32_f32_m(1, all, all, a, d);
        svmopa_za32_f32_m(2, all, all, b, c);
        svmopa_za32_f32_m(3, all, all, b, d);
      }
      for (unsigned i = 0; i < 16; ++i) {
        svst1_hor_za32(0, i, all, to + i * stride);
        svst1_hor_za32(1, i, all, to + i * stride + 16);
        svst1_hor_za32(2, i, all, to + (i + 16) * stride);
        svst1_hor_za32(3, i, all, to + (i + 16) * stride + 16);
      }
    }
  }
}
#endif

/// Roughly how many nanoseconds so many multiplications and additions take, or training weights.
constexpr std::size_t timeOf(std::size_t products) { return products / 40; }
constexpr std::size_t kWorthAnAssistant = 5000;
constexpr std::size_t timeToTrain(std::size_t weights) { return weights / 3; }

/// Add weighted rows of a matrix to y, loading and storing y only once per batch.
void addRows(std::span<const float> factors, const float* matrix, std::size_t stride, float* y,
             std::size_t count) {
  std::size_t j = 0;
  for (; j + kRows <= factors.size(); j += kRows) {
    const float* const row = matrix + j * stride;
    std::array<Float32x16, kRows> f;
    for (std::size_t k = 0; k < kRows; ++k) f[k] = Float32x16::all(factors[j + k]);
    for (std::size_t i = 0; i < count; i += 16) {
      auto sum = Float32x16::load(y + i);
      for (std::size_t k = 0; k < kRows; ++k)
        sum = sum.plusProduct(f[k], Float32x16::load(row + k * stride + i));
      sum.store(y + i);
    }
  }
  for (; j < factors.size(); ++j) addScaled(factors[j], matrix + j * stride, y, count);
}

// After every step, the outputs learn and then make a forecast. Both times, each thread takes the same
// groups of rows, so that it finds most of the weights in its own cache. Values next to each other are
// often likely at the same time, so the groups take turns, a few rows at a time.
constexpr std::size_t kGroups = 4;
constexpr std::size_t kRun = 4;

/// Calls use(rows) for each run of rows that the group has.
template <typename Use>
void forEachRun(std::size_t group, std::size_t rows, const Use& use) {
  for (std::size_t begin = group * kRun; begin < rows; begin += kGroups * kRun)
    use(Range{begin, std::min(begin + kRun, rows)});
}

float sigmoidGate(float input) { return squash(std::clamp(input, -kMaxGateInput, kMaxGateInput)); }

// The hidden size is a multiple of 16. Process full groups so each gate can
// use the same scalar formula without a separate loop for leftovers.
[[gnu::noinline]] void sigmoidGates(const float* input, float* output, std::size_t size) {
  for (std::size_t i = 0; i < size; i += 4) {
    std::array<float, 4> result;
    for (std::size_t j = 0; j < result.size(); ++j) result[j] = sigmoidGate(input[i + j]);
    std::copy(result.begin(), result.end(), output + i);
  }
}

// Numbers that look random, but are always the same.
class Scatter {
 public:
  /// Between -1 and 1.
  float next() {
    rngState_ = nextLcg32(rngState_);
    return static_cast<float>(rngState_ >> 8) / 8388608.0f - 1.0f;
  }

 private:
  std::uint32_t rngState_ = 12345;
};

}  // namespace

SILPACK_MINSIZE GruPredictor::GruPredictor(const Options& options)
    : hiddenSize_(options.hiddenSize),
      recurrentLearningRate_(options.recurrentLearningRate),
      outputLearningRate_(options.outputLearningRate),
      tokenBeta1_(options.tokenBeta1),
      tokenWeights_(options.tokenCount * 3 * hiddenSize_),
      recurrentWeights_(hiddenSize_ * 3 * hiddenSize_),
      biases_(3 * hiddenSize_),
      hiddenState_(hiddenSize_),
      steps_(options.bpttWindow),
      finishedSteps_(options.bpttWindow),
      preactivations_(3 * hiddenSize_),
      candidateHiddenDelta_(hiddenSize_) {
  Scatter scatter;
  const float initialRecurrentScale = 1.0f / std::sqrt(static_cast<float>(hiddenSize_));
  for (float& weight : recurrentWeights_.values) weight = scatter.next() * initialRecurrentScale;
  for (float& weight : tokenWeights_.values) weight = scatter.next() * kInitialTokenWeightScale;
  std::fill_n(biases_.values.begin(), hiddenSize_, kUpdateGateBias);
  std::fill_n(biases_.values.begin() + static_cast<std::ptrdiff_t>(hiddenSize_), hiddenSize_, kResetGateBias);
  for (auto* steps : {&steps_, &finishedSteps_}) {
    for (Step& step : *steps) {
      for (auto* part : {&step.previousState, &step.updateGate, &step.resetGate, &step.gatedPreviousState,
                         &step.candidateState, &step.hiddenDelta}) {
        part->resize(hiddenSize_);
      }
    }
  }
}

SILPACK_MINSIZE std::size_t GruPredictor::addOutputHead(std::size_t classCount) {
  outputHeads_.push_back(
      {classCount, AlignedVector<float>(classCount * hiddenSize_), AlignedVector<float>(classCount)});
  probabilities_.resize(std::max(probabilities_.size(), classCount));
  return outputHeads_.size() - 1;
}

void GruPredictor::averageParameters(std::span<GruPredictor*> networks, std::size_t worker,
                                     std::size_t workers, std::size_t commonItems) {
  if (networks.size() < 2) return;
  for (GruPredictor* network : networks) network->assistant_.wait();
  const float scale = 1.0f / static_cast<float>(networks.size());
  // Each worker handles disjoint ranges of weights in all networks. Use the same addition
  // order regardless of scheduling, and take differences so unchanged weights stay exact.
  auto average = [&](FunctionRef<std::span<float>(GruPredictor&)> weights) {
    const auto& first = weights(*networks.front());
    const std::size_t end = first.size() * (worker + 1) / workers;
    std::array<float, 512> delta;
    for (std::size_t start = first.size() * worker / workers; start < end; start += delta.size()) {
      const std::size_t count = std::min(end - start, delta.size());
      std::fill_n(delta.data(), count, 0.0f);
      const float* base = first.data() + start;
      for (GruPredictor* network : networks.subspan(1)) {
        const float* other = weights(*network).data() + start;
        for (std::size_t i = 0; i < count; ++i) delta[i] += other[i] - base[i];
      }
      for (std::size_t i = 0; i < count; ++i) delta[i] = base[i] + scale * delta[i];
      for (GruPredictor* network : networks)
        std::copy_n(delta.data(), count, weights(*network).data() + start);
    }
  };
  // Keep rare updates from being diluted by sections that never saw the
  // token. In particular a single observation should count in full, whatever
  // the number of sections. Rows are always identical just after a merge.
  const auto sparse = [&](auto member, std::size_t width, auto weights, auto biases) {
    Array<GruPredictor*> changed;
    changed.reserve(networks.size());
    AlignedVector<float> averageRow(width);
    const auto rows = (networks.front()->*member).size();
    constexpr std::size_t group = 128;
    for (std::size_t begin = worker * group; begin < rows; begin += workers * group) {
      for (std::size_t row = begin; row < std::min(rows, begin + group); ++row) {
        changed.clear();
        for (auto* n : networks) {
          auto& active = (n->*member)[row];
          if (active) {
            changed.push_back(n);
            active = 0;
          }
        }
        if (changed.empty()) continue;
        const std::size_t start = row * width;
        const auto* first = changed.front();
        const float* base = weights(*first).data() + start;
        const auto initial = biases(*first);
        const float bias = initial.empty() ? 0.0f : initial[row];
        float deltaBias = 0.0f;
        std::fill(averageRow.begin(), averageRow.end(), 0.0f);
        for (std::size_t j = 1; j < changed.size(); ++j) {
          const float* other = weights(*changed[j]).data() + start;
          for (std::size_t k = 0; k < width; ++k) averageRow[k] += other[k] - base[k];
          if (!initial.empty()) deltaBias += biases(*changed[j])[row] - bias;
        }
        const float recurrentLearningRate = 1.0f / static_cast<float>(changed.size());
        for (std::size_t k = 0; k < width; ++k)
          averageRow[k] = base[k] + recurrentLearningRate * averageRow[k];
        for (auto* n : networks) {
          std::copy_n(averageRow.data(), width, weights(*n).data() + start);
          if (!initial.empty()) biases(*n)[row] = bias + recurrentLearningRate * deltaBias;
        }
      }
    }
  };
  if (!networks.front()->sharedTokens_.empty()) {
    sparse(
        &GruPredictor::sharedTokens_, 3 * networks.front()->hiddenSize_,
        [](auto& n) { return std::span(n.tokenWeights_.values); }, [](auto&) { return std::span<float>(); });
    sparse(
        &GruPredictor::sharedItems_, networks.front()->hiddenSize_,
        [](auto& n) { return std::span(n.candidateHead_.weights); },
        [](auto& n) { return std::span(n.candidateHead_.biases); });
  } else {
    if (commonItems) {
      average([&](GruPredictor& n) {
        return std::span(n.candidateHead_.weights).first(commonItems * n.hiddenSize_);
      });
      average([&](GruPredictor& n) { return std::span(n.candidateHead_.biases).first(commonItems); });
    }
    average([](GruPredictor& n) -> auto& { return n.tokenWeights_.values; });
  }
  average([](GruPredictor& n) -> auto& { return n.recurrentWeights_.values; });
  average([](GruPredictor& n) -> auto& { return n.biases_.values; });
  for (std::size_t i = 0; i < networks.front()->outputHeads_.size(); ++i) {
    average([i](GruPredictor& n) -> auto& { return n.outputHeads_[i].weights; });
    average([i](GruPredictor& n) -> auto& { return n.outputHeads_[i].biases; });
  }
}

void GruPredictor::advance(std::span<const std::uint32_t> tokens) {
  if (stepsMade_ == steps_.size()) finishTrainingWindow();
  const std::size_t n = hiddenSize_;
  Step& step = steps_[stepsMade_++];
  step.tokens.assign(tokens.begin(), tokens.end());
  step.previousState = hiddenState_;
  std::fill(step.hiddenDelta.begin(), step.hiddenDelta.end(), 0.0f);

  preactivations_ = biases_.values;
  for (const std::uint32_t token : tokens)
    addScaled(1.0f, &tokenWeights_.values[token * 3 * n], preactivations_.data(), 3 * n);
  myTeam().run(timeOf(2 * n * n), [&](std::size_t share, std::size_t shares) {
    const Range some = shareOf(2 * n, share, shares, 32);
    addRows(hiddenState_, recurrentWeights_.values.data() + some.begin, 3 * n,
            preactivations_.data() + some.begin, some.end - some.begin);
  });
  sigmoidGates(preactivations_.data(), step.updateGate.data(), n);
  sigmoidGates(preactivations_.data() + n, step.resetGate.data(), n);
  for (std::size_t i = 0; i < n; ++i) step.gatedPreviousState[i] = step.resetGate[i] * hiddenState_[i];
  myTeam().run(timeOf(n * n), [&](std::size_t share, std::size_t shares) {
    const Range some = shareOf(n, share, shares, 32);
    const std::size_t from = 2 * n + some.begin;
    addRows(step.gatedPreviousState, recurrentWeights_.values.data() + from, 3 * n,
            preactivations_.data() + from, some.end - some.begin);
  });
  for (std::size_t i = 0; i < n; ++i) preactivations_[2 * n + i] *= 2.0f;
  sigmoidGates(preactivations_.data() + 2 * n, step.candidateState.data(), n);
  for (float& candidate : step.candidateState) candidate = 2.0f * candidate - 1.0f;
  for (std::size_t i = 0; i < n; ++i)
    hiddenState_[i] += step.updateGate[i] * (step.candidateState[i] - hiddenState_[i]);
}

std::span<const float> GruPredictor::forecast(std::size_t output) {
  lastOutputHead_ = output;
  const OutputHead& o = outputHeads_[output];
  float* const p = probabilities_.data();
  // Each group first puts its results next to each other, so that threads do not write to the same
  // cache lines.
  const std::size_t room = (o.classCount / (kGroups * kRun) + 1) * kRun + kCacheLine / sizeof(float);
  groupLogits_.resize(std::max(groupLogits_.size(), kGroups * room));
  myTeam().run(timeOf(o.classCount * hiddenSize_), [&](std::size_t share, std::size_t shares) {
    const Range groups = shareOf(kGroups, share, shares);
    for (std::size_t group = groups.begin; group < groups.end; ++group) {
      float* scores = &groupLogits_[group * room];
      forEachRun(group, o.classCount, [&](Range rows) {
        const float* row = &o.weights[rows.begin * hiddenSize_];
        if (rows.end - rows.begin == kRun) {
          // Reuse each load of the recurrent state across four output rows.
          const auto sums =
              dotProducts<kRun>({row, row + hiddenSize_, row + 2 * hiddenSize_, row + 3 * hiddenSize_},
                                hiddenState_.data(), hiddenSize_);
          std::copy(sums.begin(), sums.end(), scores);
        } else {
          for (std::size_t i = rows.begin; i < rows.end; ++i, row += hiddenSize_)
            scores[i - rows.begin] = dotProducts<1>({row}, hiddenState_.data(), hiddenSize_)[0];
        }
        for (std::size_t i = rows.begin; i < rows.end; ++i) *scores++ += o.biases[i];
      });
    }
  });
  for (std::size_t group = 0; group < kGroups; ++group) {
    const float* scores = &groupLogits_[group * room];
    forEachRun(group, o.classCount, [&](Range rows) {
      for (std::size_t i = rows.begin; i < rows.end; ++i) p[i] = *scores++;
    });
  }
  softmaxInPlace({p, o.classCount}, kMaxLogitGap);
  return {p, o.classCount};
}

void GruPredictor::learn(std::uint32_t value) {
  OutputHead& o = outputHeads_[lastOutputHead_];
  const auto errorOf = [&](std::size_t i) { return (i == value ? 1.0f : 0.0f) - probabilities_[i]; };
  std::size_t rows = 0;
  for (std::size_t i = 0; i < o.classCount; ++i) rows += std::abs(errorOf(i)) >= kMinOutputDelta;
  // Each group accumulates hidden-state deltas independently. Fixed groups ensure that the
  // result does not depend on the number of threads.
  groupHiddenDeltas_.resize(kGroups * hiddenSize_);
  myTeam().run(timeOf(rows * hiddenSize_ * 3), [&](std::size_t share, std::size_t shares) {
    const Range groups = shareOf(kGroups, share, shares);
    for (std::size_t group = groups.begin; group < groups.end; ++group) {
      float* const hiddenDeltas = &groupHiddenDeltas_[group * hiddenSize_];
      std::fill_n(hiddenDeltas, hiddenSize_, 0.0f);
      forEachRun(group, o.classCount, [&](Range some) {
        for (std::size_t i = some.begin; i < some.end; ++i) {
          const float error = errorOf(i);
          if (std::abs(error) < kMinOutputDelta) continue;
          updateOutputRow(error, outputLearningRate_, hiddenState_.data(), &o.weights[i * hiddenSize_],
                          hiddenDeltas, hiddenSize_);
          o.biases[i] += error * outputLearningRate_;
        }
      });
    }
  });
  if (stepsMade_ == 0) return;
  for (std::size_t group = 0; group < kGroups; ++group)
    addScaled(1.0f, &groupHiddenDeltas_[group * hiddenSize_], steps_[stepsMade_ - 1].hiddenDelta.data(),
              hiddenSize_);
}

std::span<const float> GruPredictor::predictCandidates(std::span<const std::uint32_t> items) {
  candidateIds_.assign(items.begin(), items.end());
  const std::uint32_t highestItem = items.empty() ? 0 : *std::max_element(items.begin(), items.end());
  reserveItems(static_cast<std::size_t>(highestItem) + 1);
  candidateProbabilities_.resize(items.size());
  float* const p = candidateProbabilities_.data();
  for (std::size_t i = 0; i < items.size(); ++i)
    p[i] = dotProducts<1>({&candidateHead_.weights[items[i] * hiddenSize_]}, hiddenState_.data(),
                          hiddenSize_)[0] +
           candidateHead_.biases[items[i]];
  softmaxInPlace(candidateProbabilities_, kMaxLogitGap);
  return candidateProbabilities_;
}

void GruPredictor::updateCandidates(std::size_t chosenIndex) {
  std::fill(candidateHiddenDelta_.begin(), candidateHiddenDelta_.end(), 0.0f);
  for (std::size_t i = 0; i < candidateIds_.size(); ++i) {
    const float error = (i == chosenIndex ? 1.0f : 0.0f) - candidateProbabilities_[i];
    if (std::abs(error) < kMinOutputDelta) continue;
    if (candidateIds_[i] < sharedItems_.size()) sharedItems_[candidateIds_[i]] = 1;
    float* const weights = &candidateHead_.weights[candidateIds_[i] * hiddenSize_];
    updateOutputRow(error, outputLearningRate_, hiddenState_.data(), weights, candidateHiddenDelta_.data(),
                    hiddenSize_);
    candidateHead_.biases[candidateIds_[i]] += error * outputLearningRate_;
  }
  if (stepsMade_ > 0)
    addScaled(1.0f, candidateHiddenDelta_.data(), steps_[stepsMade_ - 1].hiddenDelta.data(), hiddenSize_);
}

void GruPredictor::finishTrainingWindow() {
  // Learning takes longer than everything else, so another thread does it during the next steps.
  // Its result is always used after as many steps, however long it takes.
  if (gradientsPending_) {
    assistant_.wait();
    applyAdamUpdates();
  }
  steps_.swap(finishedSteps_);
  stepsMade_ = 0;
  gradientsPending_ = true;
  if (timeOf(finishedSteps_.size() * 6 * hiddenSize_ * hiddenSize_) < kWorthAnAssistant)
    backpropagateWindow();
  else
    assistant_.start([this] { backpropagateWindow(); });
}

void GruPredictor::backpropagateWindow() {
  hiddenDelta_.assign(hiddenSize_, 0.0f);
  // Propagating errors uses the weights, not their accumulated gradients.
  // Keep a few steps of input gradients and update the large recurrent
  // matrix in batches, still adding in reverse chronological order.
  const std::size_t stride = 3 * hiddenSize_;
  std::size_t batch = kRows;
#if defined(SILPACK_APPLE_SME)
  if (sme::kUseMatrices && hiddenSize_ % 32 == 0 && finishedSteps_.size() >= 16)
    batch = std::min(kMatrixSteps, finishedSteps_.size());
#endif
  preactivationGradients_.resize(batch * stride);
  float* const inputs = preactivationGradients_.data();
  std::size_t stepsLeft = finishedSteps_.size();
  while (stepsLeft > 0) {
    const auto count = std::min(batch, stepsLeft);
    for (std::size_t s = 0; s < count; ++s)
      backpropagateStep(finishedSteps_[stepsLeft - 1 - s], hiddenDelta_, inputs + s * stride);
#if defined(SILPACK_APPLE_SME)
    if (batch > kRows) {
      std::array<StateInputs, kMatrixSteps> states;
      for (std::size_t s = 0; s < count; ++s) {
        const auto& step = finishedSteps_[stepsLeft - 1 - s];
        states[s] = {step.previousState.data(), step.gatedPreviousState.data()};
      }
      myTeam().run(timeOf(count * hiddenSize_ * hiddenSize_) / 2, [&](std::size_t share, std::size_t shares) {
        recurrentGradient(states.data(), inputs, recurrentWeights_.gradients.data(), hiddenSize_, count,
                          shareOf(hiddenSize_, share, shares, 32));
      });
      stepsLeft -= count;
      continue;
    }
#endif
    myTeam().run(timeOf(count * 3 * hiddenSize_ * hiddenSize_), [&](std::size_t share, std::size_t shares) {
      const Range some = shareOf(hiddenSize_, share, shares);
      for (std::size_t i = some.begin; i < some.end; ++i) {
        std::array<float, kRows> previousState, gatedPreviousState;
        for (std::size_t s = 0; s < count; ++s) {
          const Step& step = finishedSteps_[stepsLeft - 1 - s];
          previousState[s] = step.previousState[i];
          gatedPreviousState[s] = step.gatedPreviousState[i];
        }
        float* row = recurrentWeights_.gradients.data() + i * stride;
        addRows(std::span(previousState).first(count), inputs, stride, row, 2 * hiddenSize_);
        addRows(std::span(gatedPreviousState).first(count), inputs + 2 * hiddenSize_, stride,
                row + 2 * hiddenSize_, hiddenSize_);
      }
    });
    stepsLeft -= count;
  }
  std::sort(activeTokenIds_.begin(), activeTokenIds_.end());
  const auto last = std::unique(activeTokenIds_.begin(), activeTokenIds_.end());
  activeTokenIds_.erase(last, activeTokenIds_.end());
}

void GruPredictor::applyAdamUpdates() {
  beta1Power_ *= kBeta1;
  beta2Power_ *= kBeta2;
  myTeam().run(timeToTrain(recurrentWeights_.values.size()), [&](std::size_t share, std::size_t shares) {
    const Range some = shareOf(recurrentWeights_.values.size(), share, shares, 1024);
    updateAdamParameters(recurrentWeights_, some.begin, some.end - some.begin);
  });
  updateAdamParameters(biases_, 0, biases_.values.size());
  myTeam().run(timeToTrain(activeTokenIds_.size() * 3 * hiddenSize_),
               [&](std::size_t share, std::size_t shares) {
                 const Range some = shareOf(activeTokenIds_.size(), share, shares);
                 for (std::size_t i = some.begin; i < some.end; ++i) {
                   const std::size_t token = activeTokenIds_[i];
                   updateAdamParameters(tokenWeights_, token * 3 * hiddenSize_, 3 * hiddenSize_);
                   if (!sharedTokens_.empty()) sharedTokens_[token] = 1;
                 }
               });
  activeTokenIds_.clear();
}

void GruPredictor::backpropagateStep(const Step& step, AlignedVector<float>& hiddenDelta,
                                     float* preactivationGradient) {
  const std::size_t n = hiddenSize_;
  const float* const weights = recurrentWeights_.values.data();
  float* const delta = hiddenDelta.data();
  addScaled(1.0f, step.hiddenDelta.data(), delta, n);
  for (std::size_t i = 0; i < n; ++i) {
    preactivationGradient[i] = delta[i] * (step.candidateState[i] - step.previousState[i]) *
                               step.updateGate[i] * (1.0f - step.updateGate[i]);
    preactivationGradient[2 * n + i] =
        delta[i] * step.updateGate[i] * (1.0f - step.candidateState[i] * step.candidateState[i]);
    delta[i] *= 1.0f - step.updateGate[i];
  }
  // Each addition to a sum has to wait for the one before. Four rows give enough other work.
  const std::size_t stride = 3 * n;
  myTeam().run(timeOf(n * n), [&](std::size_t share, std::size_t shares) {
    const Range some = shareOf(n, share, shares, 4);
    for (std::size_t i = some.begin; i < some.end; i += 4) {
      const float* row = weights + i * stride + 2 * n;
      const auto gatedStateDelta = dotProducts<4>({row, row + stride, row + 2 * stride, row + 3 * stride},
                                                  preactivationGradient + 2 * n, n);
      for (std::size_t j = 0; j < 4; ++j) {
        const auto k = i + j;
        preactivationGradient[n + k] =
            gatedStateDelta[j] * step.previousState[k] * step.resetGate[k] * (1.0f - step.resetGate[k]);
        delta[k] += gatedStateDelta[j] * step.resetGate[k];
      }
    }
  });
  myTeam().run(timeOf(2 * n * n), [&](std::size_t share, std::size_t shares) {
    const Range some = shareOf(n, share, shares, 4);
    for (std::size_t i = some.begin; i < some.end; i += 4) {
      const auto* row = weights + i * stride;
      const auto grad = dotProducts<4>({row, row + stride, row + 2 * stride, row + 3 * stride},
                                       preactivationGradient, 2 * n);
      for (std::size_t j = 0; j < 4; ++j) delta[i + j] += grad[j];
    }
  });
  addScaled(1.0f, preactivationGradient, biases_.gradients.data(), 3 * n);
  for (const std::uint32_t token : step.tokens)
    addScaled(1.0f, preactivationGradient, &tokenWeights_.gradients[token * 3 * n], 3 * n);
  activeTokenIds_.insert(activeTokenIds_.end(), step.tokens.begin(), step.tokens.end());
}

[[gnu::noinline]] void GruPredictor::updateAdamParameters(Parameters& parameters, std::size_t start,
                                                          std::size_t count) {
  // Tokens only receive gradients on windows in which they occur. For a
  // rare token the older gradients can describe a much earlier network.
  // Keep the common initial learning schedule for all parameter groups.
  const float beta1 = &parameters == &tokenWeights_ ? tokenBeta1_ : kBeta1;
  const float firstMomentScale = 1.0f / (1.0f - beta1Power_), secondMomentScale = 1.0f / (1.0f - beta2Power_);
  float* const values = &parameters.values[start];
  float* const gradients = &parameters.gradients[start];
  float* const firstMoments = &parameters.firstMoments[start];
  float* const secondMoments = &parameters.secondMoments[start];
  const auto all = [](float x) { return Float32x16::all(x); };
  for (std::size_t i = 0; i < count; i += 16) {
    const Float32x16 gradient = Float32x16::load(gradients + i);
    const Float32x16 firstMoment =
        all(beta1) * Float32x16::load(firstMoments + i) + all(1.0f - beta1) * gradient;
    const Float32x16 secondMoment =
        all(kBeta2) * Float32x16::load(secondMoments + i) + all(1.0f - kBeta2) * gradient * gradient;
    const Float32x16 denominator = (secondMoment * all(secondMomentScale)).squareRoot() + all(kAdamEpsilon);
    firstMoment.store(firstMoments + i);
    secondMoment.store(secondMoments + i);
    (Float32x16::load(values + i) +
     all(recurrentLearningRate_) * (firstMoment * all(firstMomentScale)) / denominator)
        .store(values + i);
    Float32x16::zero().store(gradients + i);
  }
}

}  // namespace silpack
