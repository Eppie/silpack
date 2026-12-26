#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"
#include "core/symbols/symbol_model.h"
#include "files/mr/error_shape.h"
#include "files/mr/local_least_squares.h"
#include "files/mr/pixel_network.h"
#include "files/mr/split_model.h"

namespace silpack::mr {

// Codes the slices of a scan pixel by pixel, in either direction.
class SliceCoder {
 public:
  /// There are `pixels` of them in all slices, all less than 2^bits.
  SliceCoder(SymbolCoder& coder, std::size_t width, std::size_t height, std::size_t pixels, int bits);

  /// The last slice may have fewer pixels than the others.
  void code(std::span<std::uint16_t> slice);

 private:
  static constexpr std::size_t kErrorLevels = SplitModel::kErrorLevels;

  // Makes a forecast from one least-squares fit, and learns how far off such forecasts are.
  struct Forecaster {
    Forecaster(const LocalLeastSquares::Options& options, std::size_t width, std::size_t height);

    /// The expected error in column `x`, from the errors around it.
    float expectError(std::size_t y, std::size_t x) const;
    float* errorRow(std::size_t y);
    const float* errorRow(std::size_t y) const;
    /// The chance of a pixel less than `value`, according to the forecast.
    float below(std::uint32_t value) const;

    LocalLeastSquares fit;
    std::size_t stride;
    std::vector<float> errors;       // of the last rows
    std::vector<ErrorShape> shapes;  // by error level
    Forecast forecast;
    std::size_t level = 0;
  };

  // How likely an opinion holds the pixel to be in the current range.
  struct Range {
    float belowLow = 0.0f;
    float belowSplit = 0.0f;
    float belowHigh = 1.0f;

    float logit() const;
    void narrow(int bit) { (bit ? belowLow : belowHigh) = belowSplit; }
  };

  bool isBlank(const float* at) const;
  std::uint32_t codeBlank(std::uint32_t value, std::size_t x);
  std::uint32_t codePixel(std::uint32_t value, std::size_t y, std::size_t x);
  std::uint32_t codeInRange(std::uint32_t value, const LogisticMixture& expected);
  std::uint32_t findSplit(const LogisticMixture& expected, const Range& range, std::uint32_t low,
                          std::uint32_t high) const;

  SymbolCoder& coder_;
  std::size_t width_;
  std::uint32_t limit_;
  std::vector<std::ptrdiff_t> nearest_;

  std::vector<std::unique_ptr<Forecaster>> forecasters_;
  std::vector<Forecast> forecasts_;
  PixelNetwork network_;
  std::vector<Range> ranges_;  // by forecaster, then that of the network
  SplitModel split_;
  SplitModel::Situation situation_;

  SymbolModel staysBlank_{{.bits = 1, .contexts = 2}};
  NumberModel afterBlank_;
  std::uint64_t blankRun_ = 0;
};

}  // namespace silpack::mr
