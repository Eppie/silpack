#include "files/sao/digit_model.h"

#include <algorithm>
#include <cmath>

#include "core/model/stretch_squash.h"

namespace silpack::sao {

int DigitModel::code(SymbolCoder& coder, const DiscreteDistribution& grid, Coordinate coordinate,
                     const Star& star, int digit) {
  std::array<Inputs, 10> inputs;
  std::array<float, 10> probabilities;
  float peak = 0.0f;
  for (int i = 0; i < 10; ++i) {
    const float p = std::clamp(grid.probabilityBelow(i + 1) - grid.probabilityBelow(i), 1e-6f, 1.0f);
    peak = std::max(peak, p);
    probabilities[static_cast<std::size_t>(i)] = p;
    inputs[static_cast<std::size_t>(i)] = {naturalLog(10 * p), 6 * p, std::sqrt(p) * 3, 1 / (0.2f + 10 * p)};
  }

  const bool second = coordinate == Coordinate::kDeclination;
  const int motion = second ? star.motionDec.value : star.motionRa.value;
  const auto speed =
      static_cast<std::size_t>(std::min(std::sqrt(static_cast<float>(std::abs(motion))) * 1.2f, 15.0f));
  const auto mag = static_cast<std::size_t>(std::clamp((star.magnitude - 600) / 50, 0, 7));
  const auto zone = static_cast<std::size_t>((star.declination + kRightAngle) / 3600000);
  const auto certainty = static_cast<std::size_t>(std::min(peak * 10, 9.0f));
  const auto first = second ? static_cast<std::size_t>(std::clamp(
                                  (naturalLog(firstDigitProbability_ * 10) + 2.4f) * 2, 0.0f, 10.0f))
                            : 11;
  // Spectrum and brightness also help tell which stars came from
  // the coarser catalogs. Learn separate calibration for those groups.
  const auto type = static_cast<std::size_t>(star.spectrum[0]);
  const auto tenths = static_cast<std::size_t>(std::clamp(star.magnitude / 10, 0, 150));
  const auto band = static_cast<std::size_t>((star.declination + kRightAngle) / 1800000);
  const std::array<Fit*, 16> fits = {&common_,
                                     &byMagnitude_[mag],
                                     &byZone_[zone],
                                     &byPeak_[certainty],
                                     &byFirst_[first],
                                     &bySpeed_[speed],
                                     &byZoneMagnitude_[zone][mag],
                                     &byZoneFirst_[zone][first],
                                     &byPeakFirst_[certainty][first],
                                     &byType_[type],
                                     &byTenths_[tenths],
                                     &byBand_[band],
                                     &byBandMagnitude_[band][mag],
                                     &byZoneSpeed_[zone][speed],
                                     &byMagnitudeFirst_[mag][first],
                                     &byMagnitudeType_[mag][type]};

  // The angular coordinates show the same rounding as the motions, on a coarser
  // grid of 2^-26 radians. One last digit can cover three or four grid points in
  // declination, four or five in right ascension.
  constexpr double kPerHundredth = 67108864.0 / (57.2957795 * 360000.0);
  const double scale = kPerHundredth * (second ? 1.0 : 1.5);
  const double origin = static_cast<double>(second ? star.declination : star.rightAscension) * scale;
  const auto gridIndex = [&](double edge) {
    const double units = origin + edge * scale;
    return std::floor(units);
  };
  Inputs weights{1, 0, 0, 0};
  for (const Fit* fit : fits) {
    for (std::size_t j = 0; j < weights.size(); ++j) weights[j] += fit->weights[j];
  }
  std::array<double, 11> sums{};
  for (std::size_t i = 0; i < inputs.size(); ++i) {
    float logWeight = 0;
    for (std::size_t j = 0; j < weights.size(); ++j) logWeight += inputs[i][j] * weights[j];
    const double middle = static_cast<double>(i);
    const double count = gridIndex(middle + 0.5) - gridIndex(middle - 0.5);
    sums[i + 1] = sums[i] + count * exponential(std::clamp(logWeight, -15.0f, 15.0f));
  }
  const std::size_t actual = coder.codeWeighted(sums, static_cast<std::size_t>(digit));
  firstDigitProbability_ = probabilities[actual];

  // One diagonal Newton step. For a log-linear model, the variance of each input is
  // the curvature of the cost with respect to its weight.
  for (std::size_t j = 0; j < weights.size(); ++j) {
    float mean = 0;
    float square = 0;
    for (std::size_t i = 0; i < inputs.size(); ++i) {
      const float p = static_cast<float>((sums[i + 1] - sums[i]) / sums.back());
      mean += p * inputs[i][j];
      square += p * inputs[i][j] * inputs[i][j];
    }
    const float step = std::clamp(inputs[actual][j] - mean, -3.0f, 3.0f);
    for (Fit* fit : fits) {
      fit->curvature[j] += std::max(0.0f, square - mean * mean);
      fit->weights[j] += step / (80 + fit->curvature[j]);
    }
  }
  return static_cast<int>(actual);
}

}  // namespace silpack::sao
