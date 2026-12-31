#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/memory.h"
#include "files/xray/normal_equations.h"
#include "files/xray/network.h"

namespace silpack::xray {

// Predicts a number that comes with every pixel from some terms. How the number depends on them is
// learned from the pixels so far.
class Regression {
 public:
  Regression(std::size_t width, std::size_t terms);
  Regression(Regression&&) = default;
  virtual ~Regression() = default;

  std::size_t terms() const { return equations_.terms(); }

  /// Where to put the terms for the pixel in column x, before predict().
  float* termsAt(std::size_t x) { return &examples_[x * equations_.width()]; }
  virtual float predict(std::size_t x) = 0;

  /// Tells what the number was. An example can be more or less important than others.
  virtual void learn(std::size_t x, float target, float importance);

  /// Call after the last pixel of each row. This is where most of the work is, and each
  /// regression can do its own on another thread.
  virtual void endRow() {}

 protected:
  const float* example(std::size_t x) const { return &examples_[x * equations_.width()]; }

  std::size_t width_;
  NormalEquations equations_;
  AlignedVector<float> importance_;

 private:
  AlignedVector<float> examples_;  // of the current row
};

// Predicts a weighted sum of the terms, with the weights that would have worked best for the
// pixels nearby. They change only between rows, which makes it cheap to find them.
class LocalRegression final : public Regression {
 public:
  struct Options {
    float keepColumn = 0.95f;  // how much less a pixel counts for each column of distance
    float keepRow = 0.93f;
    float ridge = 10.0f;
  };

  LocalRegression(std::size_t width, std::size_t terms, const Options& options);
  float predict(std::size_t x) override;
  void endRow() override;

 private:
  // Weights are found for groups of columns. In between, they change gradually.
  static constexpr std::size_t kGroup = NormalEquations::kBatch;

  Options options_;
  std::size_t groups_;
  AlignedVector<float> sums_;     // by group, from all earlier rows
  AlignedVector<float> rowSums_;  // by group, from this row
  AlignedVector<float> running_;
  AlignedVector<float> weights_;  // by group
};

// The same, with the weights that would have worked best for all pixels of the same class.
class ClassRegression final : public Regression {
 public:
  struct Options {
    std::size_t classes = 1;
    float memory = 100000.0f;  // forgets the oldest examples when there are more than this
    float ridge = 300.0f;
  };

  ClassRegression(std::size_t width, std::size_t terms, const Options& options);

  /// Call before predict().
  void setClass(std::size_t x, std::size_t number) { classes_[x] = number; }
  float predict(std::size_t x) override;
  void endRow() override;

 private:
  static constexpr float kKept = 0.7f;  // of the examples when it is time to forget some
  static constexpr int kMinNew = 400;   // examples to wait for before the weights are updated

  struct Class {
    AlignedVector<float> sums;
    AlignedVector<float> weights;
    float examples = 0.0f;
    int newExamples = 0;
  };

  Options options_;
  std::vector<std::size_t> classes_;  // by column
  std::vector<Class> all_;
  std::vector<std::vector<std::size_t>> members_;  // the columns of each class in this row
};

// Leaves it to a neural network to find out how the number depends on the terms. This finds
// connections that are more complicated than a weighted sum.
class NetworkRegression final : public Regression {
 public:
  NetworkRegression(std::size_t width, std::size_t terms);
  float predict(std::size_t x) override;
  void learn(std::size_t x, float target, float importance) override;

 private:
  static constexpr std::size_t kHiddenUnits = 32;
  static constexpr std::size_t kRemembered = 100000;  // examples

  struct Example {
    AlignedVector<float> terms;
    float target = 0.0f;
    float importance = 0.0f;
  };

  Network network_;
  float prediction_ = 0.0f;
  // The network needs to see examples more than once. After each new one, it gets an old one.
  std::vector<Example> memory_;
  std::size_t examples_ = 0;
  std::uint32_t random_ = 1;
};

}  // namespace silpack::xray
