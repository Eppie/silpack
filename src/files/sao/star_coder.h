#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "core/symbols/cdf_symbol_model.h"
#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"
#include "core/symbols/symbol_model.h"
#include "files/sao/digit_model.h"
#include "files/sao/proper_motion_model.h"
#include "files/sao/source_grid.h"
#include "files/sao/star.h"

namespace silpack::sao {

// Codes stars one after another, in either direction. They are expected in order of right
// ascension, but need not be.
class StarCoder {
 public:
  explicit StarCoder(SymbolCoder& coder);

  void code(Star& star);

 private:
  std::int64_t codeStep(std::int64_t step);
  /// All but the last digits.
  void codePosition(Star& star);
  std::uint32_t codeDegree(const Star& star);
  bool codeCompanion(Star& star);
  void codeSpectrum(Star& star);
  void codeMagnitude(Star& star);
  void codeMotion(Star& star);
  void codeLastDigits(Star& star, std::array<int, 2> digits);

  // Local errors in the predicted motion distribution. Both coordinates
  // track a signed shift in location and a change in the mass of the tails.
  struct Error {
    double shift = 0;
    double tails = 0;
  };
  struct Neighbor {
    double ra = 0;
    double dec = 0;
    std::int32_t magnitude = 0;
    std::array<Error, 2> errors{};
  };
  std::array<Neighbor, 256> neighbors_{};
  std::size_t nextNeighbor_ = 0;
  std::size_t knownNeighbors_ = 0;
  std::array<Error, 2> localErrors(const Neighbor& here) const;
  Error codeComponent(CdfSymbolModel& model, SignedNumber& motion, Error correction);

  SymbolCoder& coder_;
  std::array<Star, 4> recent_{};
  std::size_t known_ = 0;
  const Star* companion_ = nullptr;
  std::uint64_t distance_ = 0;
  SymbolModel sameType_{{.bits = 1, .contexts = 4}};
  std::uint64_t degree_ = 0;  // of declination, from 0 at the south pole
  std::uint64_t zone_ = 0;    // 5 degrees of declination

  float meanStep_ = 3200.0f;
  SymbolModel backwards_{{.bits = 1, .contexts = 1}};
  NumberModel reverseStep_;
  SymbolModel otherStrip_{{.bits = 1, .contexts = 1}};
  SymbolModel otherDegree_{{.bits = 8, .contexts = 1}};
  std::uint32_t strip_ = 18;
  std::array<double, 10> wholeStrip_{};
  std::array<double, 10> nearby_{};
  SymbolModel letter_{{.bits = 8, .contexts = 9}};
  SymbolModel digit_{{.bits = 8, .contexts = 7}};
  SymbolModel magnitude_{{.bits = 8, .contexts = 3}};
  NumberModel otherMagnitude_;
  // Learn at two scales. The slower model retains broader trends in the sky.
  ProperMotionModel motions_{1, 0.0015f};
  ProperMotionModel gradual_{2, 0.0006f};
  CdfSymbolModel motionRa_;
  CdfSymbolModel motionDec_;
  SourceGrid grid_;
  DigitModel lastDigit_;
};

}  // namespace silpack::sao
