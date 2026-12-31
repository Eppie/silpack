#pragma once

#include <array>
#include <cstddef>
#include <vector>

#include "core/symbols/cdf_symbol_model.h"
#include "files/sao/star.h"

namespace silpack::sao {

// Predicts the last digit of a star's position from its motion.
//
// The catalog was put together from older ones. Several of these gave positions with one digit
// less, for the year in which the star was observed. The new position is then
//
//   round number + motion * years until 1950 + correction
//
// and its last digit follows from the motion, the year and the correction. The year is about the
// same for neighboring stars. The correction comes from a table with one entry for every 10
// degrees of declination and hour of right ascension, plus a smooth function of the declination.
// For right ascension, the entry is divided by the cosine of the declination. None of these
// numbers are in the file. The model starts with approximate dates and refines them along
// with the corrections from the last digits of earlier stars.
//
// What is known about each is a list of probabilities, one for each value that it could have. A
// new digit makes some of them more likely and others less.
class SourceGrid {
 public:
  SourceGrid();

  /// Starts the next star. The last digits of its position must be 0, and the rest must be known.
  void begin(const Star& star);

  /// The chances of the digits 0 to 9.
  const DiscreteDistribution& distribution(Coordinate coordinate);
  /// Call once the digit is known. The other coordinate can already profit from it.
  void learn(Coordinate coordinate, int digit);

  /// A number that says what kind of star it is, below kKinds. This decides how likely it is to
  /// follow the rule at all.
  std::size_t kind() const { return kind_; }
  static constexpr std::size_t kKinds = 8;

 private:
  static constexpr std::size_t kStepsPerDigit = 10;
  static constexpr std::size_t kOffsets = 10 * kStepsPerDigit;  // offsets matter only modulo 10
  static constexpr std::size_t kYears = 480;                    // in steps of 0.05 years
  static constexpr std::size_t kEntries = 1001;                 // for right ascension, in steps of 0.1

  using Offsets = std::array<float, kOffsets>;
  using Years = std::vector<float>;

  class DigitDistribution final : public DiscreteDistribution {
   public:
    float probabilityBelow(std::int32_t value) const override {
      return value > 9 ? 1.0f : below_[static_cast<std::size_t>(value)];
    }
    void set(const std::array<float, 10>& probabilities);

   private:
    std::array<float, 10> below_{};
  };

  // The corrections within 10 degrees of declination.
  struct Zone {
    int hour = -1;  // the hour that the entries are for
    std::vector<float> entryRa;
    Offsets entryDec;
  };

  // How far digits are from where they should be: chances in the same steps as the offsets.
  struct Spread {
    std::array<double, kOffsets> weights;
    double total = 0;
  };

  Offsets prior_{};
  std::vector<Zone> zones_;
  std::array<std::vector<Offsets>, 2> curves_;  // by coordinate, then half degree of declination
  std::vector<Years> wideYears_;                // by 5 degrees of declination
  std::vector<Years> years_;                    // by degree
  std::array<std::vector<Spread>, 2> spreads_;  // by coordinate, then 10 degrees and kind

  // Of the star at hand:
  std::size_t kind_ = 0;
  double degrees_ = 0;  // from the south pole
  std::size_t zoneIndex_ = 0;
  Zone* zone_ = nullptr;
  Years* wide_ = nullptr;
  Years* narrow_ = nullptr;
  std::array<double, 2> position_{};
  std::array<double, 2> motion_{};
  std::array<double, 2> baseShift_{};  // from an older equinox

  // Of the coordinate at hand:
  std::array<std::size_t, 10> places_{};            // center of each digit on the grid
  std::array<std::size_t, kYears> shiftOfYear_;     // by how much the motion shifts the digit
  std::array<std::size_t, kEntries> shiftOfEntry_;  // the same for a table entry
  Offsets entryShift_;                              // chances of the shift, from each source
  Offsets yearShift_;
  Offsets correction_;  // the table entry and the curve
  Offsets total_;
  Spread* spread_ = nullptr;
  DigitDistribution distribution_;
};

}  // namespace silpack::sao
