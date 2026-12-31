#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/progress.h"
#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"
#include "core/symbols/symbol_model.h"
#include "files/mr/dicom.h"
#include "files/mr/residual_histogram.h"
#include "files/mr/local_least_squares.h"
#include "files/mr/noise_network.h"
#include "files/mr/pixel_network.h"
#include "files/mr/scanner.h"
#include "files/mr/split_model.h"
#include "files/mr/wave_forecaster.h"

namespace silpack::mr {

// Codes the slices of a scan pixel by pixel, in either direction.
class SliceCoder {
 public:
  /// There are `pixels` of them in all slices, all less than 2^bits.
  SliceCoder(SymbolCoder& coder, const ImageLayout& layout, std::size_t pixels, int bits,
             progress::Stream& progress);

  /// The last slice may have fewer pixels than the others.
  void code(std::span<std::uint16_t> slice);

 private:
  static constexpr std::size_t kErrorLevels = SplitModel::kErrorLevels;

  // Keeps track of one kind of forecast, and learns how far off it is.
  class Record {
   public:
    explicit Record(std::size_t width);
    void beginSlice();

    /// Takes the forecast for a pixel, and works out how far off it may be.
    const PixelForecast& note(float value, std::size_t y, std::size_t x);
    /// The chance of a pixel less than `value`, according to the forecast.
    float below(std::uint32_t value) const;
    void learn(float pixel, std::size_t y, std::size_t x);
    void skip(std::size_t y, std::size_t x);

   private:
    float* errorRow(std::size_t y);

    std::size_t stride_;
    std::vector<float> errors_;       // of the last rows
    std::vector<ResidualHistogram> shapes_;  // by error level
    PixelForecast forecast_;
    std::size_t level_ = 0;
  };

  // How likely an opinion holds the pixel to be in the current range.
  struct Range {
    float belowLow = 0.0f;
    float belowSplit = 0.0f;
    float belowHigh = 1.0f;

    float splitLogOdds() const;
    void narrow(int bit) { (bit ? belowLow : belowHigh) = belowSplit; }
  };

  bool isBlank(const float* at) const;
  std::uint32_t codeBlank(std::uint32_t value, std::size_t x);
  std::uint32_t codePixel(std::uint32_t value, std::size_t y, std::size_t x, const Origin& origin);
  std::uint32_t codeInRange(std::uint32_t value, const LogisticMixture& expected);
  std::uint32_t findSplit(const LogisticMixture& expected, const Range& range, std::uint32_t low,
                          std::uint32_t high) const;

  SymbolCoder& coder_;
  std::size_t width_;
  std::uint32_t limit_;
  std::vector<std::ptrdiff_t> nearest_;

  Scanner scanner_;
  std::size_t slice_ = 0;

  WaveForecaster waves_;
  std::vector<LocalLeastSquares> fits_;
  std::vector<Record> records_;      // of the wave forecasts, then of the fits
  std::vector<PixelForecast> forecasts_;  // the same
  NoiseNetwork noise_;
  PixelNetwork network_;
  std::vector<Range> ranges_;  // by forecast, then that of the network
  SplitModel split_;
  progress::Stream& progress_;
  SplitModel::Situation situation_;

  SymbolModel staysBlank_{{.bits = 1, .contexts = 2}};
  NumberModel afterBlank_;
  std::uint64_t blankRun_ = 0;
};

}  // namespace silpack::mr
