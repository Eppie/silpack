#pragma once

#include <cstddef>
#include <vector>

#include "files/xray/equations.h"

namespace silpack::xray {

// Predicts a number that comes with every pixel as a weighted sum of terms. The weights are
// those that would have worked best before. They change only between rows, which makes it
// cheap to find them.
class Regression {
 public:
  Regression(std::size_t width, std::size_t terms);
  virtual ~Regression() = default;

  std::size_t terms() const { return equations_.terms(); }

  /// Where to put the terms for the pixel in column x, before predict().
  float* termsAt(std::size_t x) { return &examples_[x * equations_.width()]; }
  virtual float predict(std::size_t x) const = 0;

  /// Tells what the number was. An example can be more or less important than others.
  void learn(std::size_t x, float target, float importance);

 protected:
  virtual void endRow() = 0;

  const float* example(std::size_t x) const { return &examples_[x * equations_.width()]; }

  std::size_t width_;
  Equations equations_;
  std::vector<float> importance_;

 private:
  std::vector<float> examples_;  // of the current row
};

// Learns from the pixels nearby.
class LocalRegression final : public Regression {
 public:
  struct Options {
    float keepColumn = 0.95f;  // how much less a pixel counts for each column of distance
    float keepRow = 0.93f;
    float ridge = 10.0f;
  };

  LocalRegression(std::size_t width, std::size_t terms, const Options& options);
  float predict(std::size_t x) const override;

 private:
  // Weights are found for groups of columns. In between, they change gradually.
  static constexpr std::size_t kGroup = Equations::kBatch;

  void endRow() override;

  Options options_;
  std::size_t groups_;
  std::vector<float> sums_;     // by group, from all earlier rows
  std::vector<float> rowSums_;  // by group, from this row
  std::vector<float> running_;
  std::vector<float> weights_;  // by group
};

// Learns from all pixels of the same class.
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
  float predict(std::size_t x) const override;

 private:
  static constexpr float kKept = 0.7f;  // of the examples when it is time to forget some
  static constexpr int kMinNew = 400;   // examples to wait for before the weights are updated

  struct Class {
    std::vector<float> sums;
    std::vector<float> weights;
    float examples = 0.0f;
    int newExamples = 0;
  };

  void endRow() override;

  Options options_;
  std::vector<std::size_t> classes_;  // by column
  std::vector<Class> all_;
  std::vector<std::vector<std::size_t>> members_;  // the columns of each class in this row
};

}  // namespace silpack::xray
