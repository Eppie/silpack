#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/model/gru_predictor.h"
#include "core/symbols/context_mixing_symbol_model.h"
#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"
#include "core/symbols/symbol_model.h"
#include "files/nci/molecule_layout_coder.h"
#include "files/nci/molecule.h"
#include "files/nci/registry_model.h"
#include "files/nci/heavy_atom_graph.h"
#include "files/nci/smiles_coder.h"

namespace silpack::nci {

// Codes molecules one after another, in either direction.
class MoleculeCoder {
 public:
  explicit MoleculeCoder(SymbolCoder& coder) : coder_(coder), smiles_(coder), layout_(coder) {}

  /// Compressing: codes `molecule`. Decompressing: fills it in.
  void code(Molecule& molecule, std::size_t maxRecordBytes);

 private:
  void codeCatalogNumbers(Molecule& molecule);

  // Regular molecules, piece by piece.
  HeavyAtomGraph codeHeavyAtomGraph(Molecule& molecule);
  void codeAtom(HeavyAtomGraph& heavyGraph, const HeavyAtomGraph& whole, int i, int left);
  void codeBondList(const HeavyAtomGraph& heavyGraph, std::vector<Bond>& bonds);
  void codeHydrogens(const HeavyAtomGraph& heavyGraph, const std::vector<int>& parents, Molecule& molecule);

  // All other molecules.
  bool codeFragments(Molecule& molecule);
  void codeAtoms(Molecule& molecule);
  void codeBonds(Molecule& molecule);

  void codeZeroSigns(Molecule& molecule);
  void codeProperties(Molecule& molecule);
  void codeHash(Molecule& molecule);
  void codeText(std::string& text, SymbolModel& model);
  /// Codes a number that fits in the symbols of `model`.
  int codeSmall(SymbolModel& model, int value, std::initializer_list<std::uint64_t> contexts);

  SymbolCoder& coder_;
  std::size_t remaining_ = 0;  // budget for variable-length fields in the current record
  Molecule previous_;

  NumberModel number_;
  RegistryModel registry_;
  NumberModel minute_;
  NumberModel serial_;
  SymbolModel track_{{.bits = 1, .contexts = 2, .tableBits = 10}};
  std::array<int, 2> lastSerial_{};
  std::array<int, 2> lastNumber_{};
  std::size_t lastTrack_ = 0;
  NumberModel count_;
  SymbolModel comment_{{.bits = 7, .contexts = 4, .guides = 2}};
  SymbolModel cas_{{.bits = 7, .contexts = 4, .guides = 2}};
  SmilesCoder smiles_;
  SymbolModel smilesText_{{.bits = 7, .contexts = 6, .tableBits = 20, .guides = 2}};

  SymbolModel fragments_{{.bits = 1, .contexts = 1}};
  SymbolModel moreFragments_{{.bits = 1, .contexts = 1}};
  SymbolModel standardProperties_{{.bits = 1, .contexts = 2}};
  SymbolModel regular_{{.bits = 1, .contexts = 1}};

  // Read the graph one field at a time. Each type of field has a different set of
  // possible answers, but the recurrent state follows the whole chain.
  enum Field : std::size_t { kLinkCount, kDistance, kElement, kOrder };
  GruPredictor chain_{{.tokenCount = 3072,
                       .hiddenSize = 160,
                       .bpttWindow = 96,
                       .recurrentLearningRate = 0.002f,
                       .outputLearningRate = 0.04f}};
  std::array<std::size_t, 4> fields_{chain_.addOutputHead(8), chain_.addOutputHead(256),
                                     chain_.addOutputHead(128), chain_.addOutputHead(4)};
  std::uint32_t lastField_ = 0;
  // A second view follows the graph through recent element types and the
  // remaining bond capacity of earlier atoms, regardless of their indices.
  GruPredictor neighbors_{{.tokenCount = 4096,
                           .hiddenSize = 128,
                           .bpttWindow = 64,
                           .recurrentLearningRate = 0.003f,
                           .outputLearningRate = 0.04f}};
  std::array<std::size_t, 4> local_{neighbors_.addOutputHead(8), neighbors_.addOutputHead(256),
                                    neighbors_.addOutputHead(128), neighbors_.addOutputHead(4)};

  ContextMixingSymbolModel links_{{.bits = 3,
                                   .contexts = 13,
                                   .mixerContextSizes = {64, 32, 32},
                                   .tableBits = 18,
                                   .forecasts = 2,
                                   .correctForecast = true}};
  ContextMixingSymbolModel linkBack_{{.bits = 8,
                                      .contexts = 12,
                                      .mixerContextSizes = {64, 32, 32},
                                      .tableBits = 18,
                                      .forecasts = 2,
                                      .correctForecast = true}};
  ContextMixingSymbolModel linkedElement_{{.bits = 7,
                                           .contexts = 15,
                                           .mixerContextSizes = {64, 32, 32},
                                           .tableBits = 18,
                                           .forecasts = 2,
                                           .correctForecast = true}};
  ContextMixingSymbolModel linkOrder_{{.bits = 2,
                                       .contexts = 12,
                                       .mixerContextSizes = {64, 32, 32},
                                       .tableBits = 18,
                                       .forecasts = 2,
                                       .correctForecast = true}};
  SymbolModel linkedCharge_{{.bits = 3, .contexts = 3, .guides = 2}};
  SymbolModel linkedParity_{{.bits = 2, .contexts = 3, .guides = 2}};
  SymbolModel bondRank_{{.bits = 8, .contexts = 3, .guides = 2}};
  SymbolModel bondFlipped_{{.bits = 1, .contexts = 3, .guides = 2}};
  SymbolModel hydrogens_{{.bits = 3, .contexts = 3, .guides = 2}};
  MoleculeLayoutCoder layout_;

  SymbolModel element_{{.bits = 7, .contexts = 4, .guides = 2}};
  SymbolModel charge_{{.bits = 3, .contexts = 2}};
  SymbolModel parity_{{.bits = 2, .contexts = 2}};
  NumberModel x_{18};
  NumberModel y_{18};
  NumberModel bondFrom_{18};
  NumberModel bondTo_{18};
  SymbolModel order_{{.bits = 2, .contexts = 3, .guides = 2}};

  SymbolModel belowZero_{{.bits = 1, .contexts = 3, .guides = 2}};
  NumberModel property_;
  SymbolModel computedHash_{{.bits = 1, .contexts = 1}};
  SymbolModel catalog_{{.bits = 2, .contexts = 3, .guides = 2}};
};

}  // namespace silpack::nci
