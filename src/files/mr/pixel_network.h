#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <future>
#include <span>
#include <vector>

#include "core/model/dense_network.h"
#include "core/parallel.h"
#include "files/mr/logistic_mixture.h"
#include "files/mr/scanner.h"
#include "files/mr/slice.h"

namespace silpack::mr {

// What a simpler predictor says about a pixel, and how wrong it has been nearby.
struct PixelForecast {
  float value = 0.0f;
  float error = 1.0f;
};

// Predicts the distribution of a pixel with a neural network, which learns along the way. It sees
// the pixels before it, how wrong the forecasts for those were, and the forecasts for this one. It
// also knows how the scanner interpolated.
//
// The noise in these images calls for it. An image is the length of a complex number at each
// pixel, and those numbers form a smooth field. Where there is nothing but noise, the lengths of
// the neighbors say a lot about the next one, but not as a weighted sum.
class PixelNetwork {
 public:
  /// `pixels` is how many there are in all slices.
  PixelNetwork(std::size_t width, std::size_t height, std::size_t pixels, std::size_t forecasts);

  void beginSlice();

  /// Practices on the pixels so far, in the background. What it learns from that counts from the
  /// next row on.
  void beginRow();
  /// Also wait at the end of a slice, where there might not be a next row.
  void finishPractice();

  /// The distribution of the pixel in column `x` of row `y`.
  LogisticMixture expect(std::size_t y, std::size_t x, std::span<const PixelForecast> forecasts,
                         const Origin& origin);
  /// The best single guess that could be made from the forecasts of the last expect().
  float forecast() const { return view_.center; }

  /// Learns the pixel that was expected last.
  void learn(float value);
  /// Sets a pixel that nothing was expected of.
  void skip(std::size_t y, std::size_t x, float value) { slices_.back().pixels.row(y)[x] = value; }

  const float* pixel(std::size_t y, std::size_t x) const { return slices_.back().pixels.row(y) + x; }

 private:
  struct SliceData {
    Slice pixels;
    Slice errors;  // of the combined forecasts
  };
  struct Example {
    const float* pixel;
    const float* error;
    std::array<float, kOriginInputs> origin;
  };
  // The combined forecasts and their expected error: everything the network sees is relative to
  // these, and so is what it says.
  struct View {
    float center = 0.0f;
    float unit = 1.0f;
  };

  void practice(std::span<const Example> examples, std::span<const PixelForecast> forecasts);
  View describe(const Example& example, const PixelForecast* forecasts, float* inputs) const;

  std::size_t width_;
  std::size_t height_;
  std::size_t forecastCount_;
  std::vector<std::ptrdiff_t> offsets_;
  std::vector<SliceData> slices_;
  std::vector<Example> examples_;
  std::vector<PixelForecast> forecasts_;  // of all examples

  DenseNetwork net_;
  WorkerPool workers_;
  DenseNetwork::BatchShard next_;
  View view_;
  float* target_ = nullptr;
  float* targetError_ = nullptr;
  std::vector<DenseNetwork::BatchShard> shards_;
  std::uint64_t random_ = 0;
  std::future<void> practice_;  // comes last, so that it ends before anything it uses is gone
};

}  // namespace silpack::mr
