#include "core/model/sequence_network.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "core/model/float4.h"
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
constexpr float kMinLogit = -30.0f;

/// The sum of a[i] * b[i]. `count` must be a multiple of 16.
float dotProduct(const float* a, const float* b, std::size_t count) {
  Float4 s0 = Float4::zero(), s1 = s0, s2 = s0, s3 = s0;
  for (std::size_t i = 0; i < count; i += 16) {
    s0 = s0.plusProduct(Float4::load(a + i), Float4::load(b + i));
    s1 = s1.plusProduct(Float4::load(a + i + 4), Float4::load(b + i + 4));
    s2 = s2.plusProduct(Float4::load(a + i + 8), Float4::load(b + i + 8));
    s3 = s3.plusProduct(Float4::load(a + i + 12), Float4::load(b + i + 12));
  }
  std::array<float, 4> sums;
  ((s0 + s1) + (s2 + s3)).store(sums.data());
  return (sums[0] + sums[1]) + (sums[2] + sums[3]);
}

/// Adds factor * x to y.
void addScaled(float factor, const float* x, float* y, std::size_t count) {
  const Float4 f = Float4::all(factor);
  for (std::size_t i = 0; i < count; i += 4) {
    Float4::load(y + i).plusProduct(f, Float4::load(x + i)).store(y + i);
  }
}

/// Adds the rows of a matrix to y, each times its factor. The rows are `stride` apart.
void addRows(std::span<const float> factors, const float* matrix, std::size_t stride, float* y,
             std::size_t count) {
  // Four at a time, to load and store y less often.
  for (std::size_t j = 0; j < factors.size(); j += 4) {
    const float* const row = matrix + j * stride;
    const Float4 f0 = Float4::all(factors[j]), f1 = Float4::all(factors[j + 1]);
    const Float4 f2 = Float4::all(factors[j + 2]), f3 = Float4::all(factors[j + 3]);
    for (std::size_t i = 0; i < count; i += 4) {
      Float4::load(y + i)
          .plusProduct(f0, Float4::load(row + i))
          .plusProduct(f1, Float4::load(row + stride + i))
          .plusProduct(f2, Float4::load(row + 2 * stride + i))
          .plusProduct(f3, Float4::load(row + 3 * stride + i))
          .store(y + i);
    }
  }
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
      fromTokens_(options.tokens * 3 * cells_),
      fromCells_(cells_ * 3 * cells_),
      constant_(3 * cells_),
      state_(cells_),
      steps_(options.horizon),
      input_(3 * cells_),
      outputError_(cells_) {
  Scatter scatter;
  const float firstCellWeight = 1.0f / std::sqrt(static_cast<float>(cells_));
  for (float& weight : fromCells_.values) weight = scatter.next() * firstCellWeight;
  for (float& weight : fromTokens_.values) weight = scatter.next() * kFirstTokenWeight;
  std::fill_n(constant_.values.begin(), cells_, kFirstUpdateBias);
  std::fill_n(constant_.values.begin() + static_cast<std::ptrdiff_t>(cells_), cells_, kFirstKeepBias);
  for (Step& step : steps_) {
    for (auto* part : {&step.before, &step.update, &step.keep, &step.kept, &step.content, &step.error}) {
      part->resize(cells_);
    }
  }
}

std::size_t SequenceNetwork::addOutput(std::size_t values) {
  outputs_.push_back({values, std::vector<float>(values * cells_), std::vector<float>(values)});
  chances_.resize(std::max(chances_.size(), values));
  return outputs_.size() - 1;
}

void SequenceNetwork::synchronize(std::span<SequenceNetwork*> networks, std::size_t worker,
                                  std::size_t workers, std::size_t commonItems) {
  if (networks.size() < 2) return;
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
    std::vector<float> averageRow(width);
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
  addRows(state_, fromCells_.values.data(), 3 * n, input_.data(), 2 * n);
  for (std::size_t i = 0; i < n; ++i) step.update[i] = gate(input_[i]);
  for (std::size_t i = 0; i < n; ++i) step.keep[i] = gate(input_[n + i]);
  for (std::size_t i = 0; i < n; ++i) step.kept[i] = step.keep[i] * state_[i];
  addRows(step.kept, fromCells_.values.data() + 2 * n, 3 * n, input_.data() + 2 * n, n);
  for (std::size_t i = 0; i < n; ++i) step.content[i] = 2.0f * gate(2.0f * input_[2 * n + i]) - 1.0f;
  for (std::size_t i = 0; i < n; ++i) state_[i] += step.update[i] * (step.content[i] - state_[i]);
}

std::span<const float> SequenceNetwork::forecast(std::size_t output) {
  lastOutput_ = output;
  const Output& o = outputs_[output];
  float* const p = chances_.data();
  for (std::size_t i = 0; i < o.values; ++i)
    p[i] = dotProduct(&o.weights[i * cells_], state_.data(), cells_) + o.biases[i];
  const float highest = *std::max_element(p, p + o.values);
  for (std::size_t i = 0; i < o.values; ++i) p[i] = exponential(std::max(p[i] - highest, kMinLogit));
  float sum = 0.0f;
  for (std::size_t i = 0; i < o.values; ++i) sum += p[i];
  const float scale = 1.0f / sum;
  for (std::size_t i = 0; i < o.values; ++i) p[i] *= scale;
  return {p, o.values};
}

void SequenceNetwork::learn(std::uint32_t value) {
  Output& o = outputs_[lastOutput_];
  std::fill(outputError_.begin(), outputError_.end(), 0.0f);
  for (std::size_t i = 0; i < o.values; ++i) {
    const float error = (i == value ? 1.0f : 0.0f) - chances_[i];
    if (std::abs(error) < kMinError) continue;
    float* const weights = &o.weights[i * cells_];
    addScaled(error, weights, outputError_.data(), cells_);
    addScaled(error * outputRate_, state_.data(), weights, cells_);
    o.biases[i] += error * outputRate_;
  }
  if (stepsMade_ > 0) addScaled(1.0f, outputError_.data(), steps_[stepsMade_ - 1].error.data(), cells_);
}

std::span<const float> SequenceNetwork::forecastAmong(std::span<const std::uint32_t> items) {
  lastItems_.assign(items.begin(), items.end());
  const std::uint32_t highestItem = items.empty() ? 0 : *std::max_element(items.begin(), items.end());
  if (highestItem >= items_.values) {
    items_.values = highestItem + 1;
    items_.weights.resize(items_.values * cells_);
    items_.biases.resize(items_.values);
  }
  itemChances_.resize(items.size());
  float* const p = itemChances_.data();
  for (std::size_t i = 0; i < items.size(); ++i)
    p[i] = dotProduct(&items_.weights[items[i] * cells_], state_.data(), cells_) + items_.biases[items[i]];
  const float highest = items.empty() ? 0.0f : *std::max_element(p, p + items.size());
  float sum = 0.0f;
  for (std::size_t i = 0; i < items.size(); ++i) {
    p[i] = exponential(std::max(p[i] - highest, kMinLogit));
    sum += p[i];
  }
  for (std::size_t i = 0; i < items.size(); ++i) p[i] /= sum;
  return itemChances_;
}

void SequenceNetwork::learnAmong(std::size_t chosen) {
  std::fill(outputError_.begin(), outputError_.end(), 0.0f);
  for (std::size_t i = 0; i < lastItems_.size(); ++i) {
    const float error = (i == chosen ? 1.0f : 0.0f) - itemChances_[i];
    if (std::abs(error) < kMinError) continue;
    if (lastItems_[i] < sharedItems_.size()) sharedItems_[lastItems_[i]] = 1;
    float* const weights = &items_.weights[lastItems_[i] * cells_];
    addScaled(error, weights, outputError_.data(), cells_);
    addScaled(error * outputRate_, state_.data(), weights, cells_);
    items_.biases[lastItems_[i]] += error * outputRate_;
  }
  if (stepsMade_ > 0) addScaled(1.0f, outputError_.data(), steps_[stepsMade_ - 1].error.data(), cells_);
}

void SequenceNetwork::learnFromSteps() {
  std::vector<float> error(cells_);
  for (; stepsMade_ > 0; --stepsMade_) goBack(steps_[stepsMade_ - 1], error);

  averagesFade_ *= kAveragesDecay;
  squaresFade_ *= kSquaresDecay;
  train(fromCells_, 0, fromCells_.values.size());
  train(constant_, 0, constant_.values.size());
  std::sort(tokensToTrain_.begin(), tokensToTrain_.end());
  const auto last = std::unique(tokensToTrain_.begin(), tokensToTrain_.end());
  for (auto token = tokensToTrain_.begin(); token != last; ++token) {
    train(fromTokens_, *token * 3 * cells_, 3 * cells_);
    if (!sharedTokens_.empty()) sharedTokens_[*token] = 1;
  }
  tokensToTrain_.clear();
}

void SequenceNetwork::goBack(const Step& step, std::vector<float>& error) {
  const std::size_t n = cells_;
  const float* const weights = fromCells_.values.data();
  float* const gradients = fromCells_.gradients.data();
  float* const e = error.data();
  float* const d = input_.data();  // how the input should have been different
  addScaled(1.0f, step.error.data(), e, n);
  for (std::size_t i = 0; i < n; ++i) {
    d[i] = e[i] * (step.content[i] - step.before[i]) * step.update[i] * (1.0f - step.update[i]);
    d[2 * n + i] = e[i] * step.update[i] * (1.0f - step.content[i] * step.content[i]);
    e[i] *= 1.0f - step.update[i];
  }
  for (std::size_t i = 0; i < n; ++i) {
    const float kept = dotProduct(&weights[i * 3 * n + 2 * n], d + 2 * n, n);
    d[n + i] = kept * step.before[i] * step.keep[i] * (1.0f - step.keep[i]);
    e[i] += kept * step.keep[i];
  }
  for (std::size_t i = 0; i < n; ++i) {
    e[i] += dotProduct(&weights[i * 3 * n], d, 2 * n);
    addScaled(step.before[i], d, &gradients[i * 3 * n], 2 * n);
    addScaled(step.kept[i], d + 2 * n, &gradients[i * 3 * n + 2 * n], n);
  }
  addScaled(1.0f, d, constant_.gradients.data(), 3 * n);
  for (const std::uint32_t token : step.tokens)
    addScaled(1.0f, d, &fromTokens_.gradients[token * 3 * n], 3 * n);
  tokensToTrain_.insert(tokensToTrain_.end(), step.tokens.begin(), step.tokens.end());
}

void SequenceNetwork::train(Parameters& parameters, std::size_t start, std::size_t count) {
  const float averagesScale = 1.0f / (1.0f - averagesFade_), squaresScale = 1.0f / (1.0f - squaresFade_);
  float* const values = &parameters.values[start];
  float* const gradients = &parameters.gradients[start];
  float* const averages = &parameters.averages[start];
  float* const squares = &parameters.squares[start];
  for (std::size_t i = 0; i < count; ++i) {
    averages[i] = kAveragesDecay * averages[i] + (1.0f - kAveragesDecay) * gradients[i];
    squares[i] = kSquaresDecay * squares[i] + (1.0f - kSquaresDecay) * gradients[i] * gradients[i];
    values[i] += rate_ * (averages[i] * averagesScale) / (std::sqrt(squares[i] * squaresScale) + kTiny);
    gradients[i] = 0.0f;
  }
}

}  // namespace silpack
