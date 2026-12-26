#pragma once

#include <array>
#include <cstdint>

#include "core/symbols/guided_model.h"
#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"
#include "core/symbols/symbol_model.h"
#include "files/sao/motion_model.h"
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
  /// All but the last digits.
  void codePosition(Star& star);
  void codeSpectrum(Star& star);
  void codeMagnitude(Star& star);
  void codeMotion(Star& star);
  void codeLastDigits(Star& star, std::array<int, 2> digits);

  SymbolCoder& coder_;
  Star last_;
  std::uint64_t degree_ = 0;  // of declination, from 0 at the south pole
  std::uint64_t zone_ = 0;    // 5 degrees of declination

  NumberModel step_;
  SymbolModel degreeModel_{{.bits = 8, .contexts = 2}};
  SymbolModel withinDegree_{{.bits = 7, .contexts = 1}};
  SymbolModel letter_{{.bits = 8, .contexts = 3}};
  SymbolModel digit_{{.bits = 8, .contexts = 3}};
  SymbolModel magnitude_{{.bits = 8, .contexts = 4}};
  NumberModel otherMagnitude_;
  MotionModel motions_;
  GuidedModel motionRa_;
  GuidedModel motionDec_;
  SourceGrid grid_;
  GuidedModel lastDigit_;
};

}  // namespace silpack::sao
