#include "files/xray/regression.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "core/model/float4.h"

namespace silpack::xray {
namespace {

constexpr float kRate = 3e-6f;
constexpr float kStartRate = 5e-5f;  // extra
constexpr float kStartPixels = 333333.0f;

/// to = (to + from) * factor
void addAndScale(float* to, const float* from, std::size_t size, float factor) {
  const Float4 factors = Float4::all(factor);
  for (std::size_t i = 0; i < size; i += 4) {
    Float4::zero().plusProduct(Float4::load(to + i) + Float4::load(from + i), factors).store(to + i);
  }
}

/// to = to * factor + from
void scaleAndAdd(float* to, const float* from, std::size_t size, float factor) {
  const Float4 factors = Float4::all(factor);
  for (std::size_t i = 0; i < size; i += 4) {
    Float4::load(from + i).plusProduct(Float4::load(to + i), factors).store(to + i);
  }
}

}  // namespace

Regression::Regression(std::size_t width, std::size_t terms)
    : width_(width), equations_(terms), importance_(width), examples_(width * equations_.width()) {}

void Regression::learn(std::size_t x, float target, float importance) {
  termsAt(x)[terms()] = target;
  importance_[x] = importance;
  if (x + 1 == width_) endRow();
}

LocalRegression::LocalRegression(std::size_t width, std::size_t terms, const Options& options)
    : Regression(width, terms),
      options_(options),
      groups_((width + kGroup - 1) / kGroup),
      sums_(groups_ * equations_.size()),
      rowSums_(groups_ * equations_.size()),
      running_(equations_.size()),
      weights_(groups_ * equations_.width()) {}

float LocalRegression::predict(std::size_t x) {
  const std::size_t size = equations_.width();
  const float* const terms = example(x);
  // The weights of a group are right for its center.
  const float position = std::clamp((static_cast<float>(x) - 0.5f * (kGroup - 1)) / kGroup, 0.0f,
                                    static_cast<float>(groups_ - 1));
  const std::size_t group = std::min(static_cast<std::size_t>(position), groups_ - 1);
  const float share = position - static_cast<float>(group);
  const float here = dotProduct(&weights_[group * size], terms, size);
  if (share == 0.0f) return here;
  return here + share * (dotProduct(&weights_[(group + 1) * size], terms, size) - here);
}

void LocalRegression::endRow() {
  const std::size_t size = equations_.size();
  std::fill(rowSums_.begin(), rowSums_.end(), 0.0f);
  for (std::size_t group = 0; group < groups_; ++group) {
    std::array<const float*, kGroup> examples;
    std::array<float, kGroup> importance;
    for (std::size_t i = 0; i < kGroup; ++i) {
      const std::size_t x = group * kGroup + i;
      examples[i] = example(std::min(x, width_ - 1));
      importance[i] = x < width_ ? importance_[x] : 0.0f;
    }
    equations_.add(examples, importance, &rowSums_[group * size]);
  }

  float keepGroup = 1.0f;
  for (std::size_t i = 0; i < kGroup; ++i) keepGroup *= options_.keepColumn;
  std::fill(running_.begin(), running_.end(), 0.0f);
  for (std::size_t group = 0; group < groups_; ++group) {  // from the left
    scaleAndAdd(running_.data(), &rowSums_[group * size], size, keepGroup);
    addAndScale(&sums_[group * size], running_.data(), size, 1.0f);
  }
  std::fill(running_.begin(), running_.end(), 0.0f);
  for (std::size_t group = groups_; group-- > 0;) {  // from the right
    addAndScale(&sums_[group * size], running_.data(), size, options_.keepRow);
    addAndScale(running_.data(), &rowSums_[group * size], size, keepGroup);
  }

  for (std::size_t group = 0; group < groups_; ++group) {
    equations_.solve(&sums_[group * size], options_.ridge, &weights_[group * equations_.width()]);
  }
}

ClassRegression::ClassRegression(std::size_t width, std::size_t terms, const Options& options)
    : Regression(width, terms),
      options_(options),
      classes_(width),
      all_(options.classes),
      members_(options.classes) {
  for (Class& c : all_) {
    c.sums.resize(equations_.size());
    c.weights.resize(equations_.width());
  }
}

float ClassRegression::predict(std::size_t x) {
  return dotProduct(all_[classes_[x]].weights.data(), example(x), equations_.width());
}

void ClassRegression::endRow() {
  for (std::size_t x = 0; x < width_; ++x) members_[classes_[x]].push_back(x);
  for (std::size_t number = 0; number < all_.size(); ++number) {
    Class& c = all_[number];
    std::vector<std::size_t>& members = members_[number];
    for (std::size_t first = 0; first < members.size(); first += Equations::kBatch) {
      std::array<const float*, Equations::kBatch> examples;
      std::array<float, Equations::kBatch> importance;
      for (std::size_t i = 0; i < Equations::kBatch; ++i) {
        const bool exists = first + i < members.size();
        examples[i] = example(members[exists ? first + i : first]);
        importance[i] = exists ? importance_[members[first + i]] : 0.0f;
      }
      equations_.add(examples, importance, c.sums.data());
    }
    c.examples += static_cast<float>(members.size());
    c.newExamples += static_cast<int>(members.size());
    members.clear();
    if (c.examples > options_.memory) {
      for (float& sum : c.sums) sum *= kKept;
      c.examples *= kKept;
    }
    if (c.newExamples >= kMinNew) {
      equations_.solve(c.sums.data(), options_.ridge, c.weights.data());
      c.newExamples = 0;
    }
  }
}

NetworkRegression::NetworkRegression(std::size_t width, std::size_t terms)
    : Regression(width, terms), network_(equations_.width(), kHiddenUnits), memory_(kRemembered) {}

float NetworkRegression::predict(std::size_t x) {
  prediction_ = network_.predict(example(x));
  return prediction_;
}

void NetworkRegression::learn(std::size_t x, float target, float importance) {
  const float rate = kRate + kStartRate / (1.0f + static_cast<float>(examples_) / kStartPixels);
  network_.learn(example(x), (target - prediction_) * importance, rate);

  Example& oldest = memory_[examples_ % kRemembered];
  oldest.terms.assign(example(x), example(x) + equations_.width());
  oldest.target = target;
  oldest.importance = importance;
  ++examples_;

  random_ = random_ * 1664525u + 1013904223u;
  const std::uint64_t choices = std::min(examples_, kRemembered);
  const Example& old = memory_[static_cast<std::size_t>(random_ * choices >> 32)];
  const float error = old.target - network_.predict(old.terms.data());
  network_.learn(old.terms.data(), error * old.importance, rate);
}

}  // namespace silpack::xray
