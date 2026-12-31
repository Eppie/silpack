#include "core/model/sequence_network.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "core/model/activation.h"
#include "core/model/apple_sme.h"
#include "core/model/float16.h"
#include "core/model/logistic.h"

namespace silpack {
namespace {

constexpr float kMinError = 0.0005f;  // of an output: less is not worth the time
constexpr float kAveragesDecay = 0.9f;
constexpr float kSquaresDecay = 0.999f;
constexpr float kTiny = 1e-6f;

constexpr float kFirstTokenWeight = 0.3f;
constexpr float kFirstUpdateBias = -1.0f;  // at first, rather leave the cells alone
constexpr float kFirstKeepBias = 1.0f;
constexpr float kMaxInput = 20.0f;
constexpr float kLogitRange = 30.0f;

// Multiply several rows by the same vector. Every row has 16 partial sums, which are always
// added in the same order. Here and below, the vector length is a multiple of 16.
template <std::size_t Rows>
std::array<float, Rows> dotProducts(std::array<const float*, Rows> rows, const float* x, std::size_t count) {
  std::array<Float16, Rows> partial;
  partial.fill(Float16::zero());
  for (std::size_t i = 0; i < count; i += 16) {
    const auto v = Float16::load(x + i);
    for (std::size_t r = 0; r < Rows; ++r) partial[r] = partial[r].plusProduct(Float16::load(rows[r] + i), v);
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
  const Float16 f = Float16::all(factor);
  for (std::size_t i = 0; i < count; i += 16) {
    Float16::load(y + i).plusProduct(f, Float16::load(x + i)).store(y + i);
  }
}

// Read the original weight once for both the state error and the weight update.
void learnRow(float error, float rate, const float* state, float* weights, float* into, std::size_t count) {
  const auto e = Float16::all(error);
  const auto scaled = Float16::all(error * rate);
  for (std::size_t i = 0; i < count; i += 16) {
    const auto w = Float16::load(weights + i);
    Float16::load(into + i).plusProduct(e, w).store(into + i);
    w.plusProduct(scaled, Float16::load(state + i)).store(weights + i);
  }
}

constexpr std::size_t kRows = 8;

#if defined(SILPACK_APPLE_SME)
constexpr std::size_t kMatrixSteps = 128;
struct StateInputs {
  const float* before;
  const float* kept;
};

// Each output belongs to the previous state (first two gates) or its
// retained part (last gate). Update 32 rows and 32 columns of that
// gradient at once. Within a coefficient traverse steps in the same
// order as addRows, using a fused multiply-add every time.
__arm_new("za") __arm_locally_streaming
    __attribute__((target("sme"))) static void recurrentGradient(const StateInputs* states,
                                                                 const float* errors, float* gradient,
                                                                 std::size_t cells, std::size_t count,
                                                                 Range rows) {
  const auto all = svptrue_b32();
  const std::size_t stride = 3 * cells;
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
        const float* x = (col < 2 * cells ? states[step].before : states[step].kept) + row;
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
    std::array<Float16, kRows> f;
    for (std::size_t k = 0; k < kRows; ++k) f[k] = Float16::all(factors[j + k]);
    for (std::size_t i = 0; i < count; i += 16) {
      auto sum = Float16::load(y + i);
      for (std::size_t k = 0; k < kRows; ++k)
        sum = sum.plusProduct(f[k], Float16::load(row + k * stride + i));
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

float gate(float input) { return logistic(std::clamp(input, -kMaxInput, kMaxInput)); }

// Numbers that look random, but are always the same.
class Scatter {
 public:
  /// Between -1 and 1.
  float next() {
    state_ = state_ * 1664525 + 1013904223;
    return static_cast<float>(state_ >> 8) / 8388608.0f - 1.0f;
  }

 private:
  std::uint32_t state_ = 12345;
};

}  // namespace

SequenceNetwork::SequenceNetwork(const Options& options)
    : cells_(options.cells),
      rate_(options.rate),
      outputRate_(options.outputRate),
      tokenMomentum_(options.tokenMomentum),
      fromTokens_(options.tokens * 3 * cells_),
      fromCells_(cells_ * 3 * cells_),
      constant_(3 * cells_),
      state_(cells_),
      steps_(options.horizon),
      finishedSteps_(options.horizon),
      input_(3 * cells_),
      outputError_(cells_) {
  Scatter scatter;
  const float firstCellWeight = 1.0f / std::sqrt(static_cast<float>(cells_));
  for (float& weight : fromCells_.values) weight = scatter.next() * firstCellWeight;
  for (float& weight : fromTokens_.values) weight = scatter.next() * kFirstTokenWeight;
  std::fill_n(constant_.values.begin(), cells_, kFirstUpdateBias);
  std::fill_n(constant_.values.begin() + static_cast<std::ptrdiff_t>(cells_), cells_, kFirstKeepBias);
  for (auto* steps : {&steps_, &finishedSteps_}) {
    for (Step& step : *steps) {
      for (auto* part : {&step.before, &step.update, &step.keep, &step.kept, &step.content, &step.error}) {
        part->resize(cells_);
      }
    }
  }
}

std::size_t SequenceNetwork::addOutput(std::size_t values) {
  outputs_.push_back({values, AlignedVector<float>(values * cells_), AlignedVector<float>(values)});
  chances_.resize(std::max(chances_.size(), values));
  return outputs_.size() - 1;
}

void SequenceNetwork::synchronize(std::span<SequenceNetwork*> networks, std::size_t worker,
                                  std::size_t workers, std::size_t commonItems) {
  if (networks.size() < 2) return;
  for (SequenceNetwork* network : networks) network->assistant_.wait();
  const float scale = 1.0f / static_cast<float>(networks.size());
  // Each worker handles disjoint ranges of weights in all networks. Use the same addition
  // order regardless of scheduling, and take differences so unchanged weights stay exact.
  auto average = [&](auto weights) {
    const auto& first = weights(*networks.front());
    const std::size_t end = first.size() * (worker + 1) / workers;
    std::array<float, 512> delta;
    for (std::size_t start = first.size() * worker / workers; start < end; start += delta.size()) {
      const std::size_t count = std::min(end - start, delta.size());
      std::fill_n(delta.data(), count, 0.0f);
      const float* base = first.data() + start;
      for (SequenceNetwork* network : networks.subspan(1)) {
        const float* other = weights(*network).data() + start;
        for (std::size_t i = 0; i < count; ++i) delta[i] += other[i] - base[i];
      }
      for (std::size_t i = 0; i < count; ++i) delta[i] = base[i] + scale * delta[i];
      for (SequenceNetwork* network : networks)
        std::copy_n(delta.data(), count, weights(*network).data() + start);
    }
  };
  // Keep rare updates from being diluted by sections that never saw the
  // token. In particular a single observation should count in full, whatever
  // the number of sections. Rows are always identical just after a merge.
  const auto sparse = [&](auto member, std::size_t width, auto weights, auto biases) {
    std::vector<SequenceNetwork*> changed;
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
        const float rate = 1.0f / static_cast<float>(changed.size());
        for (std::size_t k = 0; k < width; ++k) averageRow[k] = base[k] + rate * averageRow[k];
        for (auto* n : networks) {
          std::copy_n(averageRow.data(), width, weights(*n).data() + start);
          if (!initial.empty()) biases(*n)[row] = bias + rate * deltaBias;
        }
      }
    }
  };
  if (!networks.front()->sharedTokens_.empty()) {
    sparse(
        &SequenceNetwork::sharedTokens_, 3 * networks.front()->cells_,
        [](auto& n) { return std::span(n.fromTokens_.values); }, [](auto&) { return std::span<float>(); });
    sparse(
        &SequenceNetwork::sharedItems_, networks.front()->cells_,
        [](auto& n) { return std::span(n.items_.weights); },
        [](auto& n) { return std::span(n.items_.biases); });
  } else {
    if (commonItems) {
      average([&](SequenceNetwork& n) { return std::span(n.items_.weights).first(commonItems * n.cells_); });
      average([&](SequenceNetwork& n) { return std::span(n.items_.biases).first(commonItems); });
    }
    average([](SequenceNetwork& n) -> auto& { return n.fromTokens_.values; });
  }
  average([](SequenceNetwork& n) -> auto& { return n.fromCells_.values; });
  average([](SequenceNetwork& n) -> auto& { return n.constant_.values; });
  for (std::size_t i = 0; i < networks.front()->outputs_.size(); ++i) {
    average([i](SequenceNetwork& n) -> auto& { return n.outputs_[i].weights; });
    average([i](SequenceNetwork& n) -> auto& { return n.outputs_[i].biases; });
  }
}

void SequenceNetwork::advance(std::span<const std::uint32_t> tokens) {
  if (stepsMade_ == steps_.size()) learnFromSteps();
  const std::size_t n = cells_;
  Step& step = steps_[stepsMade_++];
  step.tokens.assign(tokens.begin(), tokens.end());
  step.before = state_;
  std::fill(step.error.begin(), step.error.end(), 0.0f);

  input_ = constant_.values;
  for (const std::uint32_t token : tokens)
    addScaled(1.0f, &fromTokens_.values[token * 3 * n], input_.data(), 3 * n);
  myTeam().run(timeOf(2 * n * n), [&](std::size_t share, std::size_t shares) {
    const Range some = shareOf(2 * n, share, shares, 32);
    addRows(state_, fromCells_.values.data() + some.begin, 3 * n, input_.data() + some.begin,
            some.end - some.begin);
  });
  for (std::size_t i = 0; i < n; ++i) step.update[i] = gate(input_[i]);
  for (std::size_t i = 0; i < n; ++i) step.keep[i] = gate(input_[n + i]);
  for (std::size_t i = 0; i < n; ++i) step.kept[i] = step.keep[i] * state_[i];
  myTeam().run(timeOf(n * n), [&](std::size_t share, std::size_t shares) {
    const Range some = shareOf(n, share, shares, 32);
    const std::size_t from = 2 * n + some.begin;
    addRows(step.kept, fromCells_.values.data() + from, 3 * n, input_.data() + from, some.end - some.begin);
  });
  for (std::size_t i = 0; i < n; ++i) step.content[i] = 2.0f * gate(2.0f * input_[2 * n + i]) - 1.0f;
  for (std::size_t i = 0; i < n; ++i) state_[i] += step.update[i] * (step.content[i] - state_[i]);
}

std::span<const float> SequenceNetwork::forecast(std::size_t output) {
  lastOutput_ = output;
  const Output& o = outputs_[output];
  float* const p = chances_.data();
  // Each group first puts its results next to each other, so that threads do not write to the same
  // cache lines.
  const std::size_t room = (o.values / (kGroups * kRun) + 1) * kRun + kCacheLine / sizeof(float);
  groupScores_.resize(std::max(groupScores_.size(), kGroups * room));
  myTeam().run(timeOf(o.values * cells_), [&](std::size_t share, std::size_t shares) {
    const Range groups = shareOf(kGroups, share, shares);
    for (std::size_t group = groups.begin; group < groups.end; ++group) {
      float* scores = &groupScores_[group * room];
      forEachRun(group, o.values, [&](Range rows) {
        const float* row = &o.weights[rows.begin * cells_];
        if (rows.end - rows.begin == kRun) {
          // Reuse each load of the recurrent state across four output rows.
          const auto sums = dotProducts<kRun>({row, row + cells_, row + 2 * cells_, row + 3 * cells_},
                                              state_.data(), cells_);
          std::copy(sums.begin(), sums.end(), scores);
        } else {
          for (std::size_t i = rows.begin; i < rows.end; ++i, row += cells_)
            scores[i - rows.begin] = dotProducts<1>({row}, state_.data(), cells_)[0];
        }
        for (std::size_t i = rows.begin; i < rows.end; ++i) *scores++ += o.biases[i];
      });
    }
  });
  for (std::size_t group = 0; group < kGroups; ++group) {
    const float* scores = &groupScores_[group * room];
    forEachRun(group, o.values, [&](Range rows) {
      for (std::size_t i = rows.begin; i < rows.end; ++i) p[i] = *scores++;
    });
  }
  toChances({p, o.values}, kLogitRange);
  return {p, o.values};
}

void SequenceNetwork::learn(std::uint32_t value) {
  Output& o = outputs_[lastOutput_];
  const auto errorOf = [&](std::size_t i) { return (i == value ? 1.0f : 0.0f) - chances_[i]; };
  std::size_t rows = 0;
  for (std::size_t i = 0; i < o.values; ++i) rows += std::abs(errorOf(i)) >= kMinError;
  // Each group adds up the errors of the cells separately. The groups are always the same, so the
  // result does not depend on the number of threads.
  groupErrors_.resize(kGroups * cells_);
  myTeam().run(timeOf(rows * cells_ * 3), [&](std::size_t share, std::size_t shares) {
    const Range groups = shareOf(kGroups, share, shares);
    for (std::size_t group = groups.begin; group < groups.end; ++group) {
      float* const cellErrors = &groupErrors_[group * cells_];
      std::fill_n(cellErrors, cells_, 0.0f);
      forEachRun(group, o.values, [&](Range some) {
        for (std::size_t i = some.begin; i < some.end; ++i) {
          const float error = errorOf(i);
          if (std::abs(error) < kMinError) continue;
          learnRow(error, outputRate_, state_.data(), &o.weights[i * cells_], cellErrors, cells_);
          o.biases[i] += error * outputRate_;
        }
      });
    }
  });
  if (stepsMade_ == 0) return;
  for (std::size_t group = 0; group < kGroups; ++group)
    addScaled(1.0f, &groupErrors_[group * cells_], steps_[stepsMade_ - 1].error.data(), cells_);
}

std::span<const float> SequenceNetwork::forecastAmong(std::span<const std::uint32_t> items) {
  lastItems_.assign(items.begin(), items.end());
  const std::uint32_t highestItem = items.empty() ? 0 : *std::max_element(items.begin(), items.end());
  reserveItems(static_cast<std::size_t>(highestItem) + 1);
  itemChances_.resize(items.size());
  float* const p = itemChances_.data();
  for (std::size_t i = 0; i < items.size(); ++i)
    p[i] = dotProducts<1>({&items_.weights[items[i] * cells_]}, state_.data(), cells_)[0] +
           items_.biases[items[i]];
  toChances(itemChances_, kLogitRange);
  return itemChances_;
}

void SequenceNetwork::learnAmong(std::size_t chosen) {
  std::fill(outputError_.begin(), outputError_.end(), 0.0f);
  for (std::size_t i = 0; i < lastItems_.size(); ++i) {
    const float error = (i == chosen ? 1.0f : 0.0f) - itemChances_[i];
    if (std::abs(error) < kMinError) continue;
    if (lastItems_[i] < sharedItems_.size()) sharedItems_[lastItems_[i]] = 1;
    float* const weights = &items_.weights[lastItems_[i] * cells_];
    learnRow(error, outputRate_, state_.data(), weights, outputError_.data(), cells_);
    items_.biases[lastItems_[i]] += error * outputRate_;
  }
  if (stepsMade_ > 0) addScaled(1.0f, outputError_.data(), steps_[stepsMade_ - 1].error.data(), cells_);
}

void SequenceNetwork::learnFromSteps() {
  // Learning takes longer than everything else, so another thread does it during the next steps.
  // Its result is always used after as many steps, however long it takes.
  if (hasGradients_) {
    assistant_.wait();
    applyGradients();
  }
  steps_.swap(finishedSteps_);
  stepsMade_ = 0;
  hasGradients_ = true;
  if (timeOf(finishedSteps_.size() * 6 * cells_ * cells_) < kWorthAnAssistant)
    collectGradients();
  else
    assistant_.start([this] { collectGradients(); });
}

void SequenceNetwork::collectGradients() {
  backError_.assign(cells_, 0.0f);
  // Propagating errors uses the weights, not their accumulated gradients.
  // Keep a few steps of input gradients and update the large recurrent
  // matrix in batches, still adding in reverse chronological order.
  const std::size_t stride = 3 * cells_;
  std::size_t batch = kRows;
#if defined(SILPACK_APPLE_SME)
  if (sme::kUseMatrices && cells_ % 32 == 0 && finishedSteps_.size() >= 16)
    batch = std::min(kMatrixSteps, finishedSteps_.size());
#endif
  inputGradients_.resize(batch * stride);
  float* const inputs = inputGradients_.data();
  std::size_t stepsLeft = finishedSteps_.size();
  while (stepsLeft > 0) {
    const auto count = std::min(batch, stepsLeft);
    for (std::size_t s = 0; s < count; ++s)
      goBack(finishedSteps_[stepsLeft - 1 - s], backError_, inputs + s * stride);
#if defined(SILPACK_APPLE_SME)
    if (batch > kRows) {
      std::array<StateInputs, kMatrixSteps> states;
      for (std::size_t s = 0; s < count; ++s) {
        const auto& step = finishedSteps_[stepsLeft - 1 - s];
        states[s] = {step.before.data(), step.kept.data()};
      }
      myTeam().run(timeOf(count * cells_ * cells_) / 2, [&](std::size_t share, std::size_t shares) {
        recurrentGradient(states.data(), inputs, fromCells_.gradients.data(), cells_, count,
                          shareOf(cells_, share, shares, 32));
      });
      stepsLeft -= count;
      continue;
    }
#endif
    myTeam().run(timeOf(count * 3 * cells_ * cells_), [&](std::size_t share, std::size_t shares) {
      const Range some = shareOf(cells_, share, shares);
      for (std::size_t i = some.begin; i < some.end; ++i) {
        std::array<float, kRows> before, kept;
        for (std::size_t s = 0; s < count; ++s) {
          const Step& step = finishedSteps_[stepsLeft - 1 - s];
          before[s] = step.before[i];
          kept[s] = step.kept[i];
        }
        float* row = fromCells_.gradients.data() + i * stride;
        addRows(std::span(before).first(count), inputs, stride, row, 2 * cells_);
        addRows(std::span(kept).first(count), inputs + 2 * cells_, stride, row + 2 * cells_, cells_);
      }
    });
    stepsLeft -= count;
  }
  std::sort(tokensToTrain_.begin(), tokensToTrain_.end());
  const auto last = std::unique(tokensToTrain_.begin(), tokensToTrain_.end());
  tokensToTrain_.erase(last, tokensToTrain_.end());
}

void SequenceNetwork::applyGradients() {
  averagesFade_ *= kAveragesDecay;
  squaresFade_ *= kSquaresDecay;
  myTeam().run(timeToTrain(fromCells_.values.size()), [&](std::size_t share, std::size_t shares) {
    const Range some = shareOf(fromCells_.values.size(), share, shares, 1024);
    train(fromCells_, some.begin, some.end - some.begin);
  });
  train(constant_, 0, constant_.values.size());
  myTeam().run(timeToTrain(tokensToTrain_.size() * 3 * cells_), [&](std::size_t share, std::size_t shares) {
    const Range some = shareOf(tokensToTrain_.size(), share, shares);
    for (std::size_t i = some.begin; i < some.end; ++i) {
      const std::size_t token = tokensToTrain_[i];
      train(fromTokens_, token * 3 * cells_, 3 * cells_);
      if (!sharedTokens_.empty()) sharedTokens_[token] = 1;
    }
  });
  tokensToTrain_.clear();
}

void SequenceNetwork::goBack(const Step& step, AlignedVector<float>& error, float* d) {
  const std::size_t n = cells_;
  const float* const weights = fromCells_.values.data();
  float* const e = error.data();
  addScaled(1.0f, step.error.data(), e, n);
  for (std::size_t i = 0; i < n; ++i) {
    d[i] = e[i] * (step.content[i] - step.before[i]) * step.update[i] * (1.0f - step.update[i]);
    d[2 * n + i] = e[i] * step.update[i] * (1.0f - step.content[i] * step.content[i]);
    e[i] *= 1.0f - step.update[i];
  }
  // Each addition to a sum has to wait for the one before. Four rows give enough other work.
  const std::size_t stride = 3 * n;
  myTeam().run(timeOf(n * n), [&](std::size_t share, std::size_t shares) {
    const Range some = shareOf(n, share, shares, 4);
    for (std::size_t i = some.begin; i < some.end; i += 4) {
      const float* row = weights + i * stride + 2 * n;
      const auto kept = dotProducts<4>({row, row + stride, row + 2 * stride, row + 3 * stride}, d + 2 * n, n);
      for (std::size_t j = 0; j < 4; ++j) {
        const auto k = i + j;
        d[n + k] = kept[j] * step.before[k] * step.keep[k] * (1.0f - step.keep[k]);
        e[k] += kept[j] * step.keep[k];
      }
    }
  });
  myTeam().run(timeOf(2 * n * n), [&](std::size_t share, std::size_t shares) {
    const Range some = shareOf(n, share, shares, 4);
    for (std::size_t i = some.begin; i < some.end; i += 4) {
      const auto* row = weights + i * stride;
      const auto grad = dotProducts<4>({row, row + stride, row + 2 * stride, row + 3 * stride}, d, 2 * n);
      for (std::size_t j = 0; j < 4; ++j) e[i + j] += grad[j];
    }
  });
  addScaled(1.0f, d, constant_.gradients.data(), 3 * n);
  for (const std::uint32_t token : step.tokens)
    addScaled(1.0f, d, &fromTokens_.gradients[token * 3 * n], 3 * n);
  tokensToTrain_.insert(tokensToTrain_.end(), step.tokens.begin(), step.tokens.end());
}

void SequenceNetwork::train(Parameters& parameters, std::size_t start, std::size_t count) {
  // Tokens only receive gradients on windows in which they occur. For a
  // rare token the older gradients can describe a much earlier network.
  // Keep the common initial learning schedule for all parameter groups.
  const float momentum = &parameters == &fromTokens_ ? tokenMomentum_ : kAveragesDecay;
  const float averagesScale = 1.0f / (1.0f - averagesFade_), squaresScale = 1.0f / (1.0f - squaresFade_);
  float* const values = &parameters.values[start];
  float* const gradients = &parameters.gradients[start];
  float* const averages = &parameters.averages[start];
  float* const squares = &parameters.squares[start];
  const auto all = [](float x) { return Float16::all(x); };
  for (std::size_t i = 0; i < count; i += 16) {
    const Float16 gradient = Float16::load(gradients + i);
    const Float16 average = all(momentum) * Float16::load(averages + i) + all(1.0f - momentum) * gradient;
    const Float16 square =
        all(kSquaresDecay) * Float16::load(squares + i) + all(1.0f - kSquaresDecay) * gradient * gradient;
    const Float16 usual = (square * all(squaresScale)).squareRoot() + all(kTiny);
    average.store(averages + i);
    square.store(squares + i);
    (Float16::load(values + i) + all(rate_) * (average * all(averagesScale)) / usual).store(values + i);
    Float16::zero().store(gradients + i);
  }
}

}  // namespace silpack
