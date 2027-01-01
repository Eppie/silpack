#include "files/mr/pixel_network.h"

#include <algorithm>
#include <cmath>

#include "core/hash.h"
#include "core/model/stretch_squash.h"

namespace silpack::mr {
namespace {

constexpr std::size_t kNeighbors = 80;
constexpr std::size_t kNeighborErrors = 48;
constexpr std::size_t kWidth = 192;

constexpr std::size_t kBatchesPerRow = 10;
constexpr std::size_t kShards = 8;
constexpr std::size_t kThreads = kShards;  // besides the one that codes. Any number gives the same result
constexpr std::size_t kShardSize = 64;
constexpr std::size_t kMinExamples = 200;
constexpr std::size_t kRecent = 20000;  // half the examples are picked from this many recent ones

constexpr float kRate = 0.0015f;
constexpr float kMinRate = 0.0002f;
constexpr float kRateFade = 300000.0f;  // examples

/// Close to x near 0, but grows more slowly far from it.
float scaledSoftsign(float x, float strength) { return x / (1.0f + std::abs(x) * strength); }

}  // namespace

PixelNetwork::PixelNetwork(std::size_t width, std::size_t height, std::size_t pixels, std::size_t forecasts)
    : width_(width),
      height_(height),
      forecastCount_(forecasts),
      offsets_(nearestBefore(kNeighbors, width)),
      net_({kNeighbors + kNeighborErrors + kOriginInputs + 3 + 2 * forecasts, kWidth, kWidth,
            LogisticMixture::kParameters},
           1),
      workers_(kThreads),
      next_(net_.makeBatchShard(1)),
      shards_(kShards, net_.makeBatchShard(kShardSize)) {
  // The background thread reads these while more are added, so they must not move.
  examples_.reserve(pixels);
  forecasts_.reserve(pixels * forecasts);
}

void PixelNetwork::beginSlice() { slices_.push_back({Slice(width_, height_), Slice(width_, height_)}); }

PixelNetwork::View PixelNetwork::describe(const Example& example, const PixelForecast* forecasts,
                                          float* inputs) const {
  // Forecasts that have been much better than others nearby count much more.
  View view{};
  float total = 0.0f;
  float logError = 0.0f;
  for (std::size_t i = 0; i < forecastCount_; ++i) {
    const float precision = 1.0f / (forecasts[i].error * forecasts[i].error);
    total += precision * precision;
    view.center += precision * precision * forecasts[i].value;
    logError += naturalLog(forecasts[i].error);
  }
  view.center /= total;
  logError /= static_cast<float>(forecastCount_);
  view.unit = exponential(logError);

  const float pixelScale = 1.0f / (3.0f * view.unit + 3.0f);
  for (std::size_t i = 0; i < kNeighbors; ++i) {
    *inputs++ = scaledSoftsign((example.pixel[offsets_[i]] - view.center) * pixelScale, 0.2f);
  }
  const float errorScale = 1.0f / (view.unit + 0.3f);
  for (std::size_t i = 0; i < kNeighborErrors; ++i) {
    *inputs++ = scaledSoftsign(example.error[offsets_[i]] * errorScale, 0.25f);
  }
  inputs = std::copy(example.origin.begin(), example.origin.end(), inputs);
  *inputs++ = logError;
  *inputs++ = (naturalLog(std::max(view.center + 6.0f, 1.0f)) - 3.0f) * 0.7f;
  *inputs++ = 1.0f / (1.0f + std::max(view.center / 8.0f, 0.0f));
  for (std::size_t i = 0; i < forecastCount_; ++i) {
    *inputs++ = std::clamp((forecasts[i].value - view.center) / view.unit * 2.0f, -5.0f, 5.0f);
    *inputs++ = (naturalLog(forecasts[i].error) - logError) * 2.0f;
  }
  return view;
}

LogisticMixture PixelNetwork::expect(std::size_t y, std::size_t x, std::span<const PixelForecast> forecasts,
                                     const Origin& origin) {
  target_ = slices_.back().pixels.row(y) + x;
  targetError_ = slices_.back().errors.row(y) + x;
  examples_.push_back({target_, targetError_, silpack::mr::describe(origin)});
  forecasts_.insert(forecasts_.end(), forecasts.begin(), forecasts.end());
  view_ = describe(examples_.back(), forecasts.data(), next_.inputs().data());
  net_.predict(next_);
  return LogisticMixture(next_.outputs().data(), view_.center, view_.unit);
}

void PixelNetwork::learn(float value) {
  *target_ = value;
  *targetError_ = value - view_.center;
}

void PixelNetwork::finishPractice() {
  if (practice_.isStarted()) practice_.get();
}

void PixelNetwork::beginRow() {
  finishPractice();
  net_.publishWeights();
  if (examples_.size() < kMinExamples) return;
  // Only read the completed rows. The coding thread keeps appending to
  // the reserved storage, so leave the vectors themselves to that thread.
  const std::span<const Example> examples = examples_;
  const std::span<const PixelForecast> forecasts = forecasts_;
  practice_ = startTask([this, examples, forecasts] { practice(examples, forecasts); });
}

void PixelNetwork::practice(std::span<const Example> examples, std::span<const PixelForecast> forecasts) {
  const std::size_t count = examples.size();
  const float rate = std::max(kRate / std::sqrt(1.0f + static_cast<float>(count) / kRateFade), kMinRate);
  for (std::size_t batch = 0; batch < kBatchesPerRow; ++batch) {
    workers_.run(kShards, [&](std::size_t s) {
      DenseNetwork::BatchShard& shard = shards_[s];
      std::array<View, kShardSize> views;
      std::array<float, kShardSize> values;
      for (std::size_t i = 0; i < kShardSize; ++i) {
        const std::uint64_t pick = hashOf({random_ + batch, s, i});
        const std::size_t range = i % 2 == 0 ? count : std::min(count, kRecent);
        const std::size_t e = count - 1 - (pick >> 32) * range / (std::uint64_t{1} << 32);
        views[i] = describe(examples[e], &forecasts[e * forecastCount_], &shard.inputs()[i * net_.inputs()]);
        values[i] = *examples[e].pixel;
      }
      net_.forward(shard);
      for (std::size_t i = 0; i < kShardSize; ++i) {
        const std::size_t at = i * net_.outputs();
        LogisticMixture::findSlopes(&shard.outputs()[at], views[i].center, views[i].unit, values[i],
                                    &shard.outputGradientBuffer()[at]);
      }
      net_.backward(shard);
    });
    net_.step(shards_, rate, workers_);
  }
  random_ += kBatchesPerRow;
}

}  // namespace silpack::mr
