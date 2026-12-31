#pragma once

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "core/model/gru_predictor.h"
#include "core/symbols/context_mixing_symbol_model.h"
#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"
#include "files/nci/molecule.h"
#include "files/nci/heavy_atom_graph.h"

namespace silpack::nci {

struct Point {
  double x = 0;
  double y = 0;
};

// Codes where the atoms of a regular molecule are drawn, once it is known how they are
// connected.
//
// The program that made the drawings used the same angles and lengths over and over. So
// each atom is described by its place relative to an atom it is bonded to, as seen from the
// bonds that this one already has: "60 degrees to the left, at distance 1". Such a
// place is called a shape here. Shapes are learned along the way.
//
// Everything here uses only basic arithmetic and square roots, which give the same
// results on every computer. Sines and the like do not.
class MoleculeLayoutCoder {
 public:
  explicit MoleculeLayoutCoder(SymbolCoder& coder) : coder_(coder) {}

  void code(const HeavyAtomGraph& heavyGraph, Molecule& molecule);

 private:
  struct Shape {
    double along = 0;   // in the direction that the existing bonds point to
    double across = 0;  // to the side of that, never negative
    int uses = 0;
  };

  // The shapes of one kind of atom, and the models to predict them.
  struct ShapeSet {
    static constexpr std::size_t kIdContexts = 7;
    static constexpr std::size_t kSideContexts = 6;

    std::vector<Shape> shapes = {Shape{}};  // number 0 stands for a new shape
    // Predict a shape and its orientation from the sequence of previous
    // placements, the local topology and the free space on each side.
    GruPredictor sequence{
        {.tokenCount = 8192, .hiddenSize = 96, .bpttWindow = 64, .outputLearningRate = 0.04f}};
    std::array<std::size_t, 3> outputs{sequence.addOutputHead(64), sequence.addOutputHead(64),
                                       sequence.addOutputHead(2)};
    std::uint32_t previous = 0;
    ContextMixingSymbolModel idHigh{{.bits = 6,
                                     .contexts = kIdContexts,
                                     .mixerContextSizes = {32, 16},
                                     .tableBits = 16,
                                     .forecasts = 1,
                                     .correctForecast = true}};
    ContextMixingSymbolModel idLow{{.bits = 6,
                                    .contexts = kIdContexts,
                                    .mixerContextSizes = {32, 16},
                                    .tableBits = 16,
                                    .forecasts = 1,
                                    .correctForecast = true}};
    ContextMixingSymbolModel side{{.bits = 1,
                                   .contexts = kSideContexts,
                                   .mixerContextSizes = {32, 16},
                                   .tableBits = 16,
                                   .forecasts = 1,
                                   .correctForecast = true}};
    NumberModel along{17};
    NumberModel across{17};
    // X and Y alternate. The earlier residuals on both axes tell how
    // the original drawing was rounded, even across distinct shapes.
    GruPredictor rounding{
        {.tokenCount = 8192, .hiddenSize = 64, .bpttWindow = 64, .outputLearningRate = 0.04f}};
    std::size_t errorOutput = rounding.addOutputHead(16);
    std::uint32_t previousError = 7;
    bool vertical = false;
    ContextMixingSymbolModel error{{.bits = 4,
                                    .contexts = 22,
                                    .mixerContextSizes = {5, 18, 16},
                                    .tableBits = 16,
                                    .forecasts = 1,
                                    .correctForecast = true}};
    std::unordered_map<int, unsigned> coordinates;
    NumberModel largeError;
  };

  // How an atom got its place.
  struct Placement {
    int atom = 0;
    int parent = -1;  // the atom it is attached to, or -1 for the first of a part
    int shape = 0;
    int side = 0;  // 1 is left, -1 is right, 0 is straight ahead
  };

  // What a shape can be predicted from.
  struct Clues {
    std::array<std::uint64_t, ShapeSet::kIdContexts> id{};
    std::array<std::uint64_t, ShapeSet::kSideContexts> side{};
  };

  void codeHeavyAtoms(const HeavyAtomGraph& heavyGraph, Molecule& molecule);
  void codeHydrogens(const HeavyAtomGraph& heavyGraph, Molecule& molecule);

  Clues cluesFor(const HeavyAtomGraph& heavyGraph, const std::vector<Placement>& placements, int atom,
                 int parent) const;

  /// Codes a shape and returns the place it leads to, relative to the parent. `actual` is
  /// the real one, which only the compressor knows. The two directions are those of the
  /// existing bonds, according to the predicted and to the real places.
  Point codeShape(ShapeSet& set, Placement& placement, Clues& clues, Point direction, Point actual,
                  Point actualDirection, const std::vector<Point>& others);
  /// Improves a shape now that the real place is known.
  static void learn(ShapeSet& set, const Placement& placement, Point actual, Point actualDirection);
  /// Codes the difference between the predicted and the real position, in one direction.
  /// Returns the real one.
  int codeError(ShapeSet& set, double predicted, int actual, int uses, int& lastError, double aligned);

  SymbolCoder& coder_;
  ShapeSet heavy_;
  ShapeSet hydrogen_;
  NumberModel originX_;
  NumberModel originY_;

  // Rounded grid lines reused by atoms of the same molecule.
  std::unordered_map<int, int> localLines_;
  // Of the molecule at hand:
  std::vector<Point> places_;  // as predicted, by atom
  std::vector<bool> placed_;
  std::vector<int> placementOf_;  // by atom: position in the list of placements
};

}  // namespace silpack::nci
