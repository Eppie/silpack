#include "files/xray/image_coder.h"

#include <algorithm>
#include <array>
#include <functional>
#include <span>

#include "core/attributes.h"
#include "core/sort.h"

namespace silpack::xray {
namespace {

using enum ExpertOptions::Kind;

constexpr std::size_t kThreads = 8;  // any number gives the same result

// These start from a rough estimate, so there is much to correct.
constexpr std::array<ExpertOptions, 18> kFirstStage = {{
    {.local = {.keepColumn = 0.95f, .keepRow = 0.93f}},
    {.limit = 8.0f, .local = {.keepColumn = 0.93f, .keepRow = 0.9f}},
    {.pixels = 6, .blocks = 9, .errors = 0, .local = {.keepColumn = 0.9f, .keepRow = 0.87f}},
    {.pixels = 30, .errors = 16, .local = {.keepColumn = 0.97f, .keepRow = 0.96f}},
    {.kind = kByClass, .pixels = 30, .errors = 93, .limit = 3.0f, .ridge = 100.0f},
    {.kind = kByClass, .pixels = 30, .errors = 93, .limit = 3.0f, .byMirror = true, .memory = 200000.0f},
    {.kind = kByClass,
     .pixels = 30,
     .errors = 16,
     .limit = 3.0f,
     .levels = 24,
     .memory = 30000.0f,
     .ridge = 100.0f},
    {.local = {.keepColumn = 0.98f, .keepRow = 0.85f}},
    {.local = {.keepColumn = 0.87f, .keepRow = 0.975f}},
    {.pixels = 4, .blocks = 13, .errors = 2, .local = {.keepColumn = 0.85f, .keepRow = 0.8f}},
    {.limit = 3.0f, .local = {.keepColumn = 0.985f, .keepRow = 0.98f, .ridge = 30.0f}},
    {.pixels = 30, .blocks = 0, .errors = 0, .limit = 20.0f, .local = {.keepColumn = 0.94f, .keepRow = 0.9f}},
    {.blocks = 0, .errors = 0, .limit = 20.0f, .local = {.keepColumn = 0.9f, .keepRow = 0.85f}},
    {.errors = 0, .limit = 20.0f, .local = {.keepColumn = 0.95f, .keepRow = 0.93f}},
    {.kind = kNetwork, .pixels = 30, .errors = 0, .limit = 3.0f},
    {.kind = kNetwork, .pixels = 30, .errors = 16},
    {.kind = kByClass, .pixels = 30, .errors = 93, .limit = 3.0f, .levels = 40, .memory = 50000.0f},
    {.kind = kByClass,
     .errors = 16,
     .limit = 3.0f,
     .levels = 6,
     .byMirror = true,
     .memory = 300000.0f,
     .ridge = 100.0f},
}};

// These look for what the earlier ones missed, and at how to combine them.
constexpr std::array<ExpertOptions, 8> kSecondStage = {{
    {.kind = kByClass, .pixels = 20, .errors = 93, .limit = 3.0f, .ridge = 600.0f},
    {.kind = kByClass, .limit = 3.0f, .levels = 10, .byMirror = true, .ridge = 600.0f},
    {.kind = kByClass, .limit = 3.0f, .levels = 24, .memory = 30000.0f},
    {.limit = 3.0f, .local = {.keepColumn = 0.98f, .keepRow = 0.98f, .ridge = 200.0f}},
    {.pixels = 0,
     .blocks = 0,
     .errors = 0,
     .limit = 3.0f,
     .local = {.keepColumn = 0.96f, .keepRow = 0.96f, .ridge = 200.0f}},
    {.pixels = 6,
     .blocks = 9,
     .errors = 4,
     .limit = 3.0f,
     .local = {.keepColumn = 0.93f, .keepRow = 0.9f, .ridge = 200.0f}},
    {.blocks = 0, .errors = 0, .local = {.keepColumn = 0.95f, .keepRow = 0.93f, .ridge = 200.0f}},
    {.kind = kNetwork, .errors = 0, .limit = 3.0f},
}};

constexpr std::array<ExpertOptions, 6> kThirdStage = {{
    {.kind = kNetwork, .pixels = 30, .errors = 0, .limit = 3.0f},
    {.kind = kByClass, .limit = 3.0f, .levels = 10, .byMirror = true, .ridge = 1000.0f},
    {.kind = kByClass, .limit = 3.0f, .levels = 24, .memory = 30000.0f, .ridge = 1000.0f},
    {.limit = 3.0f, .local = {.keepColumn = 0.98f, .keepRow = 0.98f, .ridge = 1000.0f}},
    {.pixels = 0,
     .blocks = 0,
     .errors = 0,
     .limit = 3.0f,
     .local = {.keepColumn = 0.96f, .keepRow = 0.96f, .ridge = 200.0f}},
    {.kind = kByClass, .pixels = 0, .blocks = 0, .errors = 0, .limit = 3.0f, .ridge = 100.0f},
}};

constexpr std::array<ExpertOptions, 5> kLastStage = {{
    {.kind = kNetwork, .errors = 0, .limit = 3.0f},
    {.kind = kByClass, .limit = 3.0f, .levels = 10, .byMirror = true, .ridge = 1000.0f},
    {.limit = 3.0f, .local = {.keepColumn = 0.98f, .keepRow = 0.98f, .ridge = 1000.0f}},
    {.pixels = 0,
     .blocks = 0,
     .errors = 0,
     .limit = 3.0f,
     .local = {.keepColumn = 0.96f, .keepRow = 0.96f, .ridge = 200.0f}},
    {.kind = kByClass, .pixels = 0, .blocks = 0, .errors = 0, .limit = 3.0f, .ridge = 100.0f},
}};

constexpr std::array<std::span<const ExpertOptions>, 4> kStages = {kFirstStage, kSecondStage, kThirdStage,
                                                                   kLastStage};

}  // namespace

ImageCoder::ImageCoder(SymbolCoder& coder, std::size_t width)

    : interference_(width),
      image_(width),
      firstSpread_(width),
      workers_(kThreads),
      calibration_(width),
      pixels_(coder) {
  stages_.reserve(kStages.size());
  std::size_t predictions = 0;
  for (const std::span<const ExpertOptions> experts : kStages) {
    const float maxCorrection = stages_.empty() ? 20.0f : 1.0f;
    stages_.emplace_back(width, experts, predictions, maxCorrection);
    predictions += experts.size();
  }
  for (Stage& stage : stages_) stage.listRegressions(regressions_);
  stableSort(regressions_, std::greater{}, &Regression::terms);
}

SILPACK_HOT_PATH int ImageCoder::code(int pixel) {
  // Begin with an average of the nearest pixels.
  const float start =
      (2.0f * (image_.at(0, -1) + image_.at(1, 0)) + image_.at(1, -1) + image_.at(1, 1)) / 6.0f;
  Estimate estimate{.center = start, .spread = firstSpread_.spread(image_.x(), image_.y(), start, 0.0f)};
  predictions_.clear();
  for (Stage& stage : stages_) {
    estimate = stage.improve(image_, estimate, predictions_);
    predictions_.insert(predictions_.end(), stage.predictions().begin(), stage.predictions().end());
  }

  const float added = interference_.predict(image_.x(), image_.y(), start);
  estimate.center += added;
  for (float& prediction : predictions_) prediction += added;
  const Estimate corrected = calibration_.predict(image_.x(), image_.y(), estimate, start, added);
  pixel = pixels_.code(pixel, corrected, estimate, calibration_.mixture(),
                       std::span<const float>(predictions_).last<PixelCoder::kExperts>(),
                       image_.y() % Stage::kMirrors);

  const auto value = static_cast<float>(pixel);
  calibration_.learn(value);
  interference_.learn(value - estimate.center, estimate.spread);
  firstSpread_.learn(value - added - start);
  for (Stage& stage : stages_) stage.learn(value - added);
  if (image_.add(value - added)) {
    workers_.run(regressions_.size(), [this](std::size_t i) { regressions_[i]->endRow(); });
    image_.subtractAbove(interference_.finishRow());
  }
  return pixel;
}

}  // namespace silpack::xray
