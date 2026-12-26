#pragma once

#include <string>

#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"
#include "core/symbols/symbol_model.h"
#include "files/nci/molecule.h"

namespace silpack::nci {

// Codes molecules one after another, in either direction.
class MoleculeCoder {
 public:
  explicit MoleculeCoder(SymbolCoder& coder) : coder_(coder) {}

  /// Compressing: codes `molecule`. Decompressing: fills it in.
  void code(Molecule& molecule);

 private:
  void codeCatalogNumbers(Molecule& molecule);
  void codeAtoms(Molecule& molecule);
  void codeBonds(Molecule& molecule);
  void codeProperties(Molecule& molecule);
  void codeHash(Molecule& molecule);
  void codeText(std::string& text, SymbolModel& model);
  /// Codes a number that fits in the symbols of `model`.
  int codeSmall(SymbolModel& model, int value, std::initializer_list<std::uint64_t> contexts);

  SymbolCoder& coder_;
  Molecule previous_;

  NumberModel number_;
  NumberModel minute_;
  NumberModel serial_;
  NumberModel count_;
  SymbolModel comment_{{.bits = 7, .contexts = 4}};
  SymbolModel cas_{{.bits = 7, .contexts = 4}};
  SymbolModel smiles_{{.bits = 7, .contexts = 6, .tableBits = 20}};

  SymbolModel element_{{.bits = 7, .contexts = 4}};
  SymbolModel charge_{{.bits = 3, .contexts = 2}};
  SymbolModel parity_{{.bits = 2, .contexts = 2}};
  NumberModel x_{18};
  NumberModel y_{18};
  NumberModel bondFrom_{18};
  NumberModel bondTo_{18};
  SymbolModel order_{{.bits = 2, .contexts = 3}};

  NumberModel property_;
  SymbolModel hash_{{.bits = 8, .contexts = 1}};
};

}  // namespace silpack::nci
