#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/symbols/guided_model.h"
#include "files/sao/coordinate.h"
#include "files/sao/star.h"

namespace silpack::sao {

// Predicts how a star moves, from where it is and what kind of star it is.
//
// Stars seem to stream past in a direction that depends on where one looks, because the Sun
// is moving too. How fast depends on their distance. That is not known, but some types of
// stars tend to be farther away than others, and so do fainter ones. So a motion is expected
// to be
//
//   width * (flow + chance)
//
// where the width is learned for each type and brightness, and the flow is a smooth function
// of the position. The distribution of the chance part is learned, too.
//
// Everything here is in 0.001" per year in both directions.
class MotionModel {
 public:
  static constexpr std::size_t kExpectations = 3;
  static constexpr int kBits = 14;

  /// Motions as numbers below 2^kBits, in increasing order. Minus zero comes before zero.
  static std::uint32_t toCode(SignedNumber motion);
  static SignedNumber fromCode(std::uint32_t code);

  MotionModel();

  /// Starts the next star. Its position, spectrum and magnitude must be known.
  void begin(const Star& star);

  /// Expectations of the code. Those of the declination need the motion in right ascension.
  const Expectation* expect(Coordinate coordinate, std::size_t which) const {
    return &expectations_[static_cast<std::size_t>(coordinate)][which];
  }
  void learn(Coordinate coordinate, SignedNumber motion);

  /// Numbers that describe the situation.
  std::size_t kind() const { return kind_; }
  std::size_t surprise() const { return surprise_; }
  static constexpr std::size_t kKinds = 8;
  static constexpr std::size_t kSurprises = 12;

 private:
  static constexpr std::size_t kTerms = 15;
  using Terms = std::array<double, kTerms>;

  // Finds the best weights for a sum of terms, given many examples.
  struct Flow {
    std::array<Terms, kTerms> products{};
    Terms targets{};
    Terms weights{};
    int examples = 0;

    double at(const Terms& terms) const;
    void learn(const Terms& terms, double target, double importance);
    void solve();
  };

  // How far values spread around the expected one.
  struct Width {
    double square = 0;
    double examples = 0;
  };

  // The distribution of (value - expected) / width. The bins cover all numbers: they get wider with
  // the distance from 0.
  class Shape {
   public:
    Shape();
    float below(double x) const;
    void learn(double x);

   private:
    static constexpr std::size_t kBins = 64;
    static double toBins(double x);

    std::array<double, kBins> weights_;
    std::array<float, kBins + 1> below_{};
    double total_ = 0;
    void addUp();
  };

  class MotionExpectation final : public Expectation {
   public:
    float below(std::int32_t code) const override;

    double unit = 1;    // the size of one step of the coded number
    double center = 0;
    double width = 1;
    const Shape* shape = nullptr;
  };

  void expectAll(Coordinate coordinate);

  // By coordinate first:
  std::array<std::array<Flow, kKinds>, 2> flows_;
  std::array<std::vector<Width>, 2> byKind_;    // letter
  std::array<std::vector<Width>, 2> byStar_;    // letter, digit and brightness
  std::array<std::vector<Width>, 2> byPlace_;   // letter and declination
  std::vector<Width> bySurprise_;               // letter and surprise, for the declination
  std::array<std::array<Shape, kExpectations>, 2> shapes_;

  // Of the star at hand:
  std::size_t kind_ = 0;
  std::size_t surprise_ = 0;
  double unitRa_ = 1;
  double factor_ = 1;  // how much wider the declination is expected to be, squared
  Terms terms_{};
  std::array<std::array<Width*, kExpectations>, 2> widths_{};
  std::array<std::array<MotionExpectation, kExpectations>, 2> expectations_;
};

}  // namespace silpack::sao
