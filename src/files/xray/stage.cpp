#include "files/xray/stage.h"

#include <algorithm>
#include <cmath>
#include <iterator>

#include "core/model/float32x16.h"
#include "core/model/stretch_squash.h"

namespace silpack::xray {
namespace {

struct Offset {
  int up;
  int right;
};

// The nearest pixels first.
constexpr std::array<Offset, 30> kPixels = {{
    {0, -1}, {1, 0}, {1, -1}, {1, 1}, {0, -2}, {2, 0}, {1, -2}, {1, 2}, {2, -1}, {2, 1},
    {2, -2}, {2, 2}, {0, -3}, {3, 0}, {1, -3}, {1, 3}, {3, -1}, {3, 1}, {2, -3}, {2, 3},
    {3, -2}, {3, 2}, {0, -4}, {4, 0}, {1, -4}, {1, 4}, {4, -1}, {4, 1}, {3, -3}, {3, 3},
}};

struct Block {
  int nearest;  // rows
  int farthest;
  int first;  // columns
  int last;

  constexpr int size() const { return (farthest - nearest + 1) * (last - first + 1); }
};

constexpr std::array<Block, 21> kBlocks = {{
    {0, 0, -4, -3}, {0, 0, -7, -5}, {0, 0, -12, -8},  {0, 0, -24, -13}, {1, 1, 3, 5},  {1, 1, 6, 10},
    {1, 2, 11, 20}, {1, 2, -7, -4}, {1, 2, -16, -8},  {2, 2, -1, 1},    {2, 2, 2, 4},  {2, 2, -4, -2},
    {3, 4, -1, 1},  {3, 4, 2, 6},   {3, 4, -6, -2},   {5, 8, -3, 3},    {5, 8, 4, 12}, {5, 8, -12, -4},
    {9, 16, -5, 5}, {9, 16, 6, 20}, {9, 16, -20, -6},
}};

// An average has less noise than a pixel, so a deviation says more.
constexpr float kBlockScale = 0.35f;
constexpr float kExtraScale = 3.0f;
// The nearest pixels are the most telling.
constexpr std::size_t kNearestPixels = 6;
constexpr float kFartherScale = 0.5f;

constexpr float kMaxError = 3.0f;    // as a term
constexpr float kMaxTarget = 20.0f;  // when learning
constexpr std::size_t kActivityTerms = 12;
constexpr LocalRegression::Options kBlendOptions = {.keepColumn = 0.96f, .keepRow = 0.96f, .ridge = 2.0f};

constexpr float kDarkest = 600.0f;  // where the levels of brightness begin
constexpr float kBrightest = 3800.0f;

}  // namespace

Stage::Stage(std::size_t width, std::span<const ExpertOptions> experts, std::size_t extraTerms,
             float maxCorrection)
    : maxCorrection_(maxCorrection),
      blend_(width, experts.size(), kBlendOptions),
      spread_(width),
      pixelTerms_(kPixels.size()),
      blockTerms_(kBlocks.size()),
      extraTerms_(extraTerms),
      predictions_(experts.size()),
      errors_(kMaxErrors + width) {
  for (const ExpertOptions& options : experts) {
    const std::size_t terms = options.pixels + options.blocks + options.errors + extraTerms + 1;
    Expert expert{.options = options, .regression = nullptr, .squares = LocalAverage(width, 0.95f, 0.95f)};
    switch (options.kind) {
      case ExpertOptions::Kind::kLocal:
        expert.regression = std::make_unique<LocalRegression>(width, terms, options.local);
        break;
      case ExpertOptions::Kind::kByClass: {
        const std::size_t classes = options.levels * (options.byMirror ? kMirrors : 1);
        auto regression = std::make_unique<ClassRegression>(
            width, terms,
            ClassRegression::Options{.classes = classes, .memory = options.memory, .ridge = options.ridge});
        expert.byClass = regression.get();
        expert.regression = std::move(regression);
        break;
      }
      case ExpertOptions::Kind::kNetwork:
        expert.regression = std::make_unique<NetworkRegression>(width, terms + situation_.size());
        break;
    }
    experts_.push_back(std::move(expert));
  }
}

Estimate Stage::improve(const PixelHistory& image, Estimate estimate, std::span<const float> extraTerms) {
  x_ = image.x();
  before_ = estimate;
  findTerms(image, extraTerms);

  average_ = 0.0f;
  for (Expert& expert : experts_) {
    consult(expert, image);
    average_ += expert.correction;
  }
  average_ /= static_cast<float>(experts_.size());

  float* const terms = blend_.termsAt(x_);
  float disagreement = 0.0f;
  for (std::size_t i = 0; i < experts_.size(); ++i) {
    terms[i] = experts_[i].correction - average_;
    disagreement += terms[i] * terms[i];
    predictions_[i] = before_.center + experts_[i].correction * before_.spread;
  }
  disagreement *= before_.spread * before_.spread / static_cast<float>(experts_.size());

  after_.center =
      std::clamp(before_.center + (average_ + blend_.predict(x_)) * before_.spread, 1.0f, 4094.0f);
  after_.spread = spread_.spread(x_, image.y(), after_.center, disagreement);
  return after_;
}

void Stage::findTerms(const PixelHistory& image, std::span<const float> extraTerms) {
  const float scale = 1.0f / before_.spread;
  for (std::size_t i = 0; i < kPixels.size(); ++i) {
    pixelTerms_[i] = (image.at(kPixels[i].up, kPixels[i].right) - before_.center) * scale *
                     (i < kNearestPixels ? 1.0f : kFartherScale);
  }
  for (std::size_t i = 0; i < kBlocks.size(); ++i) {
    const Block& block = kBlocks[i];
    float sum = 0.0f;
    for (int up = block.nearest; up <= block.farthest; ++up) sum += image.sum(up, block.first, block.last);
    const auto size = static_cast<float>(block.size());
    blockTerms_[i] = (sum / size - before_.center) * scale * std::sqrt(size) * kBlockScale;
  }
  for (std::size_t i = 0; i < extraTerms.size(); ++i) {
    extraTerms_[i] = (extraTerms[i] - before_.center) * scale * kExtraScale;
  }
  const float brightness = (before_.center - kDarkest) / (kBrightest - kDarkest) * 2.0f - 1.0f;
  situation_ = {brightness, brightness * brightness, naturalLog(before_.spread) - 3.0f};
}

void Stage::consult(Expert& expert, const PixelHistory& image) {
  const ExpertOptions& options = expert.options;
  float* const terms = expert.regression->termsAt(x_);
  float* end = std::copy_n(pixelTerms_.data(), options.pixels, terms);
  end = std::copy_n(blockTerms_.data(), options.blocks, end);
  end = std::copy_n(&errors_[kMaxErrors + x_ - options.errors], options.errors, end);
  end = std::copy(extraTerms_.begin(), extraTerms_.end(), end);
  const auto count = static_cast<std::size_t>(end - terms);
  const std::size_t inFours = count / 4 * 4;
  inVectors(0, inFours, [=, limit = options.limit]<typename Floats>(std::size_t i) {
    Floats::load(terms + i).atLeast(Floats::all(-limit)).atMost(Floats::all(limit)).store(terms + i);
  });
  for (std::size_t i = inFours; i < count; ++i)
    terms[i] = std::clamp(terms[i], -options.limit, options.limit);
  *end++ = 1.0f;
  if (options.kind == ExpertOptions::Kind::kNetwork) std::copy(situation_.begin(), situation_.end(), end);

  if (expert.byClass) {
    expert.activity = 0.0f;
    for (std::size_t i = 0; i < kActivityTerms; ++i) expert.activity += terms[i] * terms[i];
    expert.activity /= static_cast<float>(kActivityTerms);

    const float brightness = (before_.center - kDarkest) / (kBrightest - kDarkest);
    const auto levels = static_cast<float>(options.levels);
    auto number = static_cast<std::size_t>(std::clamp(brightness * levels, 0.0f, levels - 1.0f));
    if (options.byMirror) number = number * kMirrors + image.y() % kMirrors;
    expert.byClass->setClass(x_, number);
  }
  expert.correction = std::clamp(expert.regression->predict(x_), -maxCorrection_, maxCorrection_);
}

void Stage::listRegressions(std::vector<Regression*>& all) {
  for (Expert& expert : experts_) all.push_back(expert.regression.get());
  all.push_back(&blend_);
}

void Stage::learn(float pixel) {
  const float error = std::clamp((pixel - before_.center) / before_.spread, -kMaxTarget, kMaxTarget);
  for (Expert& expert : experts_) {
    const float left = error - expert.correction;
    // Examples with a lot of noise are less important.
    const float usual = expert.squares.at(x_, 1.0f, 1.0f);
    float noise = std::sqrt(usual) + 0.15f * left * left;
    if (expert.byClass) noise += 0.5f * expert.activity;
    expert.regression->learn(x_, error, 1.0f / noise);
    expert.squares.add(x_, left * left);
  }
  const float left = pixel - after_.center;
  const float noise =
      0.5f * (after_.spread * after_.spread + left * left) / (before_.spread * before_.spread);
  blend_.learn(x_, error - average_, 1.0f / noise);
  spread_.learn(left);

  errors_[kMaxErrors + x_] = std::clamp(error, -kMaxError, kMaxError);
  if (kMaxErrors + x_ + 1 == errors_.size()) std::fill(errors_.begin(), errors_.end(), 0.0f);
}

}  // namespace silpack::xray
