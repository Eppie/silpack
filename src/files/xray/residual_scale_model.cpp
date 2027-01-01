#include "files/xray/residual_scale_model.h"

#include <algorithm>
#include <cmath>

#include "core/attributes.h"
#include "core/model/stretch_squash.h"

namespace silpack::xray {
namespace {

constexpr float kUsualLog = 6.0f;  // of a squared error
constexpr double kPriorExamples = 2000.0;
constexpr double kKept = 0.999998;
constexpr int kPixelsPerUpdate = 32;
constexpr float kMaxSurprise = 6.0f;
constexpr float kLevelMemory = 4000.0f;

}  // namespace

ResidualScaleModel::ResidualScaleModel(std::size_t width)
    : squares_{LocalAverage(width, 0.6f, 0.6f), LocalAverage(width, 0.8f, 0.8f),
               LocalAverage(width, 0.92f, 0.92f), LocalAverage(width, 0.98f, 0.98f)},
      surprises_{LocalAverage(width, 0.7f, 0.3f), LocalAverage(width, 0.97f, 0.8f),
                 LocalAverage(width, 0.8f, 0.99f), LocalAverage(width, 0.998f, 0.0f)},
      levels_(kLevels),
      weights_{0.1, 0.2, 0.2, 0.1, 0.4} {
  for (std::size_t i = 0; i < kFeatures; ++i) products_[i][i] = kPriorExamples;
}

float ResidualScaleModel::spread(std::size_t x, std::size_t y, float predicted, float disagreement) {
  x_ = x;
  level_ = std::clamp<std::size_t>(static_cast<std::size_t>(predicted / 8.0f), 1, kLevels - 2);
  const Level &below = levels_[level_ - 1], &here = levels_[level_], &above = levels_[level_ + 1];
  const float brightness = (predicted - 2000.0f) / 1000.0f;

  auto feature = features_.begin();
  for (const LocalAverage& square : squares_) *feature++ = naturalLog(square.at(x, 333.0f, 0.3f)) - kUsualLog;
  *feature++ =
      naturalLog((below.total + here.total + above.total) / (below.weight + here.weight + above.weight)) -
      kUsualLog;
  *feature++ = naturalLog(disagreement + 4.0f) - 2.0f;
  *feature++ = 1.0;
  *feature++ = naturalLog(surprises_[0].at(x, 1.0f, 2.0f));
  *feature++ = naturalLog(surprises_[1].at(x, 1.0f, 20.0f));
  *feature++ = naturalLog(surprises_[2].at(x, 1.0f, 20.0f));
  *feature++ = naturalLog(surprises_[3].at(x, 1.0f, 100.0f));
  *feature++ = y % 4 == 1 ? 0.5 : 0.0;  // see kMirrors
  *feature++ = brightness;
  *feature++ = brightness * brightness - 1.0f;

  double sum = kUsualLog;
  for (std::size_t i = 0; i < kFeatures; ++i) sum += weights_[i] * features_[i];
  expectedSquare_ = exponential(static_cast<float>(std::clamp(sum, 1.0, 14.0)));
  return std::sqrt(expectedSquare_);
}

SILPACK_HOT_PATH void ResidualScaleModel::learn(float error) {
  if (untilFactorized_-- == 0) {
    factorizeCholesky();
    untilFactorized_ = kPixelsPerUpdate - 1;
  }
  const float square = error * error;
  const float surprise = square / expectedSquare_;

  // One step of Newton's method toward the most likely weights.
  Features step = features_;
  for (double& s : step) s *= 0.5 * static_cast<double>(std::min(surprise - 1.0f, kMaxSurprise));
  step = solve(step);
  for (std::size_t i = 0; i < kFeatures; ++i) {
    weights_[i] += step[i];
    for (std::size_t j = 0; j <= i; ++j)
      products_[i][j] = products_[i][j] * kKept + features_[i] * features_[j] * 0.5;
  }

  const float limited = std::min(square, expectedSquare_ * 16.0f);
  for (LocalAverage& average : squares_) average.add(x_, limited);
  for (LocalAverage& average : surprises_) average.add(x_, std::min(surprise, 9.0f));
  Level& level = levels_[level_];
  level.total += limited;
  level.weight += 1.0f;
  if (level.weight > kLevelMemory) {
    level.total *= 0.5f;
    level.weight *= 0.5f;
  }
}

void ResidualScaleModel::factorizeCholesky() {
  for (std::size_t i = 0; i < kFeatures; ++i) {
    for (std::size_t j = 0; j <= i; ++j) {
      double left = products_[i][j];
      for (std::size_t k = 0; k < j; ++k) left -= factors_[i][k] * factors_[j][k];
      factors_[i][j] = i == j ? std::sqrt(std::max(left, 1e-9)) : left / factors_[j][j];
    }
  }
}

ResidualScaleModel::Features ResidualScaleModel::solve(Features target) const {
  for (std::size_t i = 0; i < kFeatures; ++i) {
    for (std::size_t k = 0; k < i; ++k) target[i] -= factors_[i][k] * target[k];
    target[i] /= factors_[i][i];
  }
  for (std::size_t i = kFeatures; i-- > 0;) {
    for (std::size_t k = i + 1; k < kFeatures; ++k) target[i] -= factors_[k][i] * target[k];
    target[i] /= factors_[i][i];
  }
  return target;
}

}  // namespace silpack::xray
