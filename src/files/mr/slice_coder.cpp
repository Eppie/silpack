#include "files/mr/slice_coder.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>

#include "core/model/stretch_squash.h"
#include "core/team.h"

namespace silpack::mr {
namespace {

// From few neighbors and a small area to many of both.
constexpr std::array<LocalLeastSquares::Options, 5> kFits = {{
    {.neighbors = 12, .fade = 0.70f, .shareOfPast = 0.0f},
    {.neighbors = 20, .fade = 0.80f, .shareOfPast = 0.3f},
    {.neighbors = 30, .fade = 0.87f, .shareOfPast = 0.3f},
    {.neighbors = 50, .fade = 0.90f, .shareOfPast = 0.3f},
    {.neighbors = 80, .fade = 0.90f, .shareOfPast = 0.3f},
}};

constexpr std::size_t kFitTime = 12000;  // roughly how many nanoseconds all of them need for a pixel

/// Which fits a thread does. The last ones take by far the longest, so each gets a thread first.
Range fitsOf(std::size_t share, std::size_t shares) {
  const std::size_t end = kFits.size() - share;
  return {share + 1 == shares ? 0 : end - 1, end};
}

constexpr float kDark = 40.0f;  // the noise model has an opinion about pixels up to about this
// Additional examples help more than larger training tiles at the same cost.
// Both directions practice on identically generated slices.
constexpr std::size_t kLessons = 52'000;
constexpr std::size_t kBlankNeighbors = 24;  // a pixel is blank if this many before it are 0

constexpr std::size_t kErrorRows = 3;
constexpr std::size_t kErrorBorder = 4;
constexpr float kFirstError = 3.0f;
constexpr float kBlankError = 0.5f;
constexpr float kMinError = 0.06f;
constexpr float kIgnoredError = 0.1f;

// How much the errors around a pixel say about the next one.
struct ErrorWeight {
  std::size_t up;
  int right;
  float weight;
};
constexpr std::array<ErrorWeight, 13> kErrorWeights = {{{0, -1, 2.0f},
                                                        {0, -2, 1.0f},
                                                        {0, -3, 0.5f},
                                                        {1, 0, 2.0f},
                                                        {1, 1, 1.5f},
                                                        {1, -1, 1.5f},
                                                        {1, 2, 0.7f},
                                                        {1, -2, 0.7f},
                                                        {1, 3, 0.4f},
                                                        {1, -3, 0.4f},
                                                        {2, 0, 0.8f},
                                                        {2, 1, 0.6f},
                                                        {2, -1, 0.6f}}};
constexpr float kErrorScale = 1.0f / 12.7f;

constexpr float kMinShare = 2e-6f;  // of an opinion. Less than this says nothing
constexpr float kMaxOpinion = 12.0f;

float log2Of(float x) { return naturalLog(x) * 1.44269504f; }

std::size_t errorLevel(float error) {
  return static_cast<std::size_t>(std::clamp(log2Of(error) * 3.0f + 7.0f, 0.0f, 23.0f));
}

}  // namespace

SliceCoder::Record::Record(std::size_t width)
    : stride_(width + 2 * kErrorBorder), errors_(stride_ * kErrorRows), shapes_(kErrorLevels) {}

void SliceCoder::Record::beginSlice() { std::fill(errors_.begin(), errors_.end(), kFirstError); }

float* SliceCoder::Record::errorRow(std::size_t y) {
  return &errors_[(y + kErrorRows) % kErrorRows * stride_ + kErrorBorder];
}

const PixelForecast& SliceCoder::Record::note(float value, std::size_t y, std::size_t x) {
  float total = 0.0f;
  for (const auto& [up, right, weight] : kErrorWeights) {
    total += errorRow(y + kErrorRows - up)[static_cast<std::ptrdiff_t>(x) + right] * weight;
  }
  forecast_ = {value, kMinError + total * kErrorScale};
  level_ = errorLevel(forecast_.error);
  return forecast_;
}

float SliceCoder::Record::below(std::uint32_t value) const {
  return shapes_[level_].cdf((static_cast<float>(value) - 0.5f - forecast_.value) / forecast_.error);
}

void SliceCoder::Record::learn(float pixel, std::size_t y, std::size_t x) {
  const auto [forecast, error] = forecast_;
  shapes_[level_].learn((pixel - 0.5f - forecast) / error, (pixel + 0.5f - forecast) / error);
  errorRow(y)[x] = std::max(std::abs(pixel - forecast) - kIgnoredError, 0.0f);
}

void SliceCoder::Record::skip(std::size_t y, std::size_t x) { errorRow(y)[x] = kBlankError; }

float SliceCoder::Range::splitLogOdds() const {
  const float lower = belowSplit - belowLow + kMinShare;
  const float upper = belowHigh - belowSplit + kMinShare;
  return std::clamp(naturalLog(upper / lower), -kMaxOpinion, kMaxOpinion);
}

SliceCoder::SliceCoder(SymbolCoder& coder, const ImageLayout& layout, std::size_t pixels, int bits,
                       progress::Stream& progress)
    : coder_(coder),
      width_(layout.width),
      limit_(std::uint32_t{1} << bits),
      nearest_(nearestBefore(kBlankNeighbors, layout.width)),
      scanner_(layout.placement, layout.width, layout.height, pixels / (layout.width * layout.height)),
      waves_(layout.width),
      records_(WaveForecaster::kForecasts + kFits.size(), Record(layout.width)),
      forecasts_(records_.size()),
      noise_(layout.placement, layout.width,
             std::max<std::size_t>(pixels / (layout.width * layout.height), 1),
             pixels < layout.width * layout.height ? 0 : kLessons),
      network_(layout.width, layout.height, pixels, records_.size()),
      ranges_(records_.size() + 1),
      split_(ranges_.size() + 1),
      progress_(progress) {
  for (const auto& options : kFits) fits_.emplace_back(options, layout.width, layout.height);
}

void SliceCoder::code(std::span<std::uint16_t> slice) {
  network_.beginSlice();
  for (LocalLeastSquares& fit : fits_) fit.beginSlice();
  for (Record& record : records_) record.beginSlice();
  for (std::size_t y = 0; y * width_ < slice.size(); ++y) {
    network_.beginRow();
    for (LocalLeastSquares& fit : fits_) fit.beginRow(y);
    for (std::size_t x = 0; x < width_ && y * width_ + x < slice.size(); ++x) {
      std::uint16_t& pixel = slice[y * width_ + x];
      const Origin origin = scanner_.findOrigin(slice_, y, x);
      noise_.visit(network_.pixel(y, x), y, x, origin);
      if (isBlank(network_.pixel(y, x))) {
        pixel = static_cast<std::uint16_t>(codeBlank(pixel, x));
        network_.skip(y, x, pixel);
        for (LocalLeastSquares& fit : fits_) fit.skip(x);
        for (Record& record : records_) record.skip(y, x);
      } else {
        blankRun_ = 0;
        pixel = static_cast<std::uint16_t>(codePixel(pixel, y, x, origin));
      }
    }
    progress_.advance(2 * std::min(width_, slice.size() - y * width_));
  }
  network_.finishPractice();
  ++slice_;
}

bool SliceCoder::isBlank(const float* at) const {
  return std::all_of(nearest_.begin(), nearest_.end(),
                     [at](std::ptrdiff_t offset) { return at[offset] == 0.0f; });
}

std::uint32_t SliceCoder::codeBlank(std::uint32_t value, std::size_t x) {
  blankRun_ = std::min<std::uint64_t>(blankRun_ + 1, width_);
  const auto runLength = static_cast<std::uint64_t>(std::bit_width(blankRun_));
  if (coder_.code(staysBlank_, value == 0, {runLength, x})) return 0;
  return static_cast<std::uint32_t>(afterBlank_.code(coder_, value)) % limit_;
}

std::uint32_t SliceCoder::codePixel(std::uint32_t value, std::size_t y, std::size_t x, const Origin& origin) {
  const float* const at = network_.pixel(y, x);
  const WaveForecaster::Forecasts waves = waves_.predict(at, origin);
  std::array<float, kFits.size()> fitted;
  const bool isDark = waves[0] < kDark;
  myTeam().run(kFitTime, [&](std::size_t share, std::size_t shares) {
    // Meanwhile, one of the threads can ask the noise model, which is probably going to be needed.
    const std::size_t asks = isDark && shares > 1 ? 1 : 0;
    if (asks > 0 && share == 1) {
      noise_.expect();
      return;
    }
    const auto [begin, end] = fitsOf(share > 1 ? share - asks : share, shares - asks);
    for (std::size_t i = begin; i < end; ++i) fitted[i] = fits_[i].predict(at, x, waves);
  });
  float averageError = 0.0f;
  for (std::size_t i = 0; i < records_.size(); ++i) {
    const float forecast = i < waves.size() ? waves[i] : fitted[i - waves.size()];
    forecasts_[i] = records_[i].note(std::clamp(forecast, -0.4f, static_cast<float>(limit_ - 1)), y, x);
    averageError += forecasts_[i].error;
  }
  averageError /= static_cast<float>(records_.size());

  const LogisticMixture expected = network_.expect(y, x, forecasts_, origin);
  situation_.errorLevel = errorLevel(averageError);
  situation_.brightness = static_cast<std::size_t>(
      std::clamp(log2Of(std::max(network_.forecast(), 0.0f) + 1.0f) * 3.2f, 0.0f, 31.0f));

  value = codeInRange(value, expected);

  const auto pixel = static_cast<float>(value);
  network_.learn(pixel);
  for (Record& record : records_) record.learn(pixel, y, x);
  myTeam().run(kFitTime / 2, [&](std::size_t share, std::size_t shares) {
    const auto [begin, end] = fitsOf(share, shares);
    for (std::size_t i = begin; i < end; ++i) {
      const float error = forecasts_[waves.size() + i].error;
      fits_[i].learn(x, pixel, 1.0f / (error * error + 0.4f));
    }
  });
  return value;
}

// Splits the range of possible values again and again, until one is left. The network decides
// where: both sides of a split are about as likely.
std::uint32_t SliceCoder::codeInRange(std::uint32_t value, const LogisticMixture& expected) {
  std::fill(ranges_.begin(), ranges_.end(), Range{});
  // The simulated scan predicts only the dark parts of a slice. In bright areas, or after a split
  // that rules out all the values the model knows, it has no opinion.
  const float trust = std::clamp((kDark - network_.forecast()) * 0.1f, 0.0f, 1.0f);
  NoiseNetwork::Probabilities cumulative{};
  if (trust > 0.0f) {
    const NoiseNetwork::Probabilities& probabilities = noise_.expect();
    for (std::size_t i = 1; i < cumulative.size(); ++i)
      cumulative[i] = cumulative[i - 1] + probabilities[i - 1];
  }
  Range dark;
  std::uint32_t low = 0;
  std::uint32_t high = limit_;
  situation_.node = 1;
  while (high - low > 1) {
    const std::uint32_t split = findSplit(expected, ranges_.back(), low, high);
    for (std::size_t i = 0; i < records_.size(); ++i) ranges_[i].belowSplit = records_[i].below(split);
    ranges_.back().belowSplit = expected.cdf(static_cast<float>(split) - 0.5f);
    for (std::size_t i = 0; i < ranges_.size(); ++i) split_.opinions()[i] = ranges_[i].splitLogOdds();
    dark.belowSplit = split < cumulative.size() ? cumulative[split] : dark.belowHigh;
    split_.opinions().back() = split < cumulative.size() ? dark.splitLogOdds() * trust : 0.0f;
    split_.begin(situation_);
    const auto bit = static_cast<int>(coder_.codeWith(split_, value >= split));
    for (Range& range : ranges_) range.narrow(bit);
    dark.narrow(bit);
    (bit ? low : high) = split;
    situation_.node = situation_.node * 2 + static_cast<std::size_t>(bit);
    if (situation_.node >= SplitModel::kNodes) {
      situation_.node = SplitModel::kNodes / 2 + situation_.node % (SplitModel::kNodes / 2);
    }
  }
  return low;
}

std::uint32_t SliceCoder::findSplit(const LogisticMixture& expected, const Range& range, std::uint32_t low,
                                    std::uint32_t high) const {
  const float middle = (range.belowLow + range.belowHigh) * 0.5f;
  const auto below = [&](std::uint32_t value) { return expected.cdf(static_cast<float>(value) - 0.5f); };
  // Every split from `first` to `last` leaves something on both sides.
  std::uint32_t first = low + 1;
  std::uint32_t last = high - 1;
  // The forecast is a good place to start. From there, take ever larger steps.
  const auto guess = static_cast<std::uint32_t>(std::max(network_.forecast(), 0.0f) + 0.5f);
  const std::uint32_t start = std::clamp(guess, first, last);
  if (below(start) < middle) {
    first = start;
    for (std::uint32_t step = 1; last - first > step; step *= 2) {
      if (below(first + step) >= middle) {
        last = first + step;
        break;
      }
      first += step;
    }
  } else {
    last = start;
    for (std::uint32_t step = 1; last - first > step; step *= 2) {
      if (below(last - step) < middle) {
        first = last - step;
        break;
      }
      last -= step;
    }
  }
  while (last - first > 1) {
    const std::uint32_t center = (first + last) / 2;
    (below(center) < middle ? first : last) = center;
  }
  return middle - below(first) < below(last) - middle ? first : last;
}

}  // namespace silpack::mr
