#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/symbols/symbol_coder.h"
#include "core/symbols/symbol_model.h"
#include "files/nci/heavy_atom_graph.h"

namespace silpack::nci {

// Codes the SMILES of a molecule whose atoms and bonds are known.
//
// SMILES describes a walk through the molecule: it goes from atom to atom along the bonds,
// and returns to where it left off at the end of every branch. All that is new is where
// the walk starts, and which way it goes when there are several. The text follows.
class SmilesCoder {
 public:
  explicit SmilesCoder(SymbolCoder& coder) : coder_(coder) {}

  /// Compressing: returns whether the walk could be coded. If not, the text is still to be
  /// coded in another way. Decompressing: fills in `smiles` or returns false.
  bool code(const HeavyAtomGraph& heavyGraph, const std::vector<int>& hydrogens, std::string& smiles);

 private:
  static constexpr std::size_t kStartContexts = 6;
  static constexpr std::size_t kTurnContexts = 8;

  // A place where the walk could go next.
  struct Option {
    int atom = 0;
    int order = 0;            // of the bond that leads there
    int reach = 0;            // how many atoms can be visited from there before returning
    int ringSteps = 0;        // how many steps until it meets its own path again; 0 for never
    std::uint64_t looks = 0;  // of the atom's wide surroundings
  };

  // How the atoms look: a hash of each and of everything up to some distance from it.
  static constexpr std::size_t kDistances = 4;
  using Looks = std::vector<std::array<std::uint64_t, kDistances>>;

  /// Where the walk can start, or continue from `from`. Sorted, so that similar choices look
  /// the same, and with interchangeable atoms next to each other.
  std::vector<Option> options(const HeavyAtomGraph& heavyGraph, int from,
                              const std::vector<bool>& visited) const;
  /// The walk that gives `smiles`: atoms in the order of their first visit.
  std::optional<std::vector<int>> findWalk(const HeavyAtomGraph& heavyGraph, std::string_view smiles) const;
  std::string write(const HeavyAtomGraph& heavyGraph, const std::vector<int>& walk) const;

  /// Codes which option is taken. `next` is the atom, which only the compressor knows.
  int codeStart(const std::vector<Option>& options, int next);
  int codeTurn(const HeavyAtomGraph& heavyGraph, const std::vector<Option>& options, int from, int cameFrom,
               int next);

  SymbolCoder& coder_;
  SymbolModel isWalk_{{.bits = 1, .contexts = 1}};
  SymbolModel start_{{.bits = 1, .contexts = kStartContexts, .tableBits = 18}};
  SymbolModel turn_{{.bits = 1, .contexts = kTurnContexts, .tableBits = 18}};

  // Of the molecule at hand:
  std::vector<std::string> names_;  // each atom as SMILES writes it
  Looks looks_;
};

}  // namespace silpack::nci
