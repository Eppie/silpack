#pragma once

#include <vector>

#include "files/nci/molecule.h"

namespace silpack::nci {

// How the atoms of a molecule are connected, leaving out the hydrogens. Atoms get added
// one at a time, each with its bonds to earlier ones.
class HeavyAtomGraph {
 public:
  struct Neighbor {
    int atom = 0;
    int order = 1;
  };

  void addAtom(const Atom& atom) {
    atoms_.push_back(atom);
    neighbors_.emplace_back();
  }
  void addBond(int a, int b, int order) {
    neighbors_[static_cast<std::size_t>(a)].push_back({b, order});
    neighbors_[static_cast<std::size_t>(b)].push_back({a, order});
  }

  void setCharge(int i, int charge) { atoms_[static_cast<std::size_t>(i)].charge = charge; }
  void setParity(int i, int parity) { atoms_[static_cast<std::size_t>(i)].parity = parity; }

  int size() const { return static_cast<int>(atoms_.size()); }
  const Atom& atom(int i) const { return atoms_[static_cast<std::size_t>(i)]; }
  const std::vector<Neighbor>& neighbors(int i) const { return neighbors_[static_cast<std::size_t>(i)]; }
  int degree(int i) const { return static_cast<int>(neighbors(i).size()); }
  /// The sum of the orders of an atom's bonds.
  int bondSum(int i) const;

  /// The number of bonds between two atoms, at most `limit`. `limit` if there is no path.
  int boundedBondDistance(int from, int to, int limit) const;

 private:
  std::vector<Atom> atoms_;
  std::vector<std::vector<Neighbor>> neighbors_;
};

// Most molecules list their atoms and bonds in a regular way: hydrogens after all other
// atoms, their bonds after all other bonds, and both in the order of the atoms they belong
// to. Then it is enough to know how many hydrogens each atom has.

/// Also says no to molecules beyond the limits below, or with two bonds between the same
/// atoms, so that others do not have to deal with them.
bool isRegular(const Molecule& molecule);

inline constexpr int kMaxHeavyAtoms = 255;
inline constexpr int kMaxHeavyBonds = 255;
inline constexpr int kMaxLinks = 7;      // of an atom to earlier ones
inline constexpr int kMaxHydrogens = 7;  // of an atom

/// The number of atoms other than hydrogen. They come first in a regular molecule.
int countHeavyAtoms(const Molecule& molecule);

/// The number of hydrogens on each of the other atoms of a regular molecule.
std::vector<int> countHydrogens(const HeavyAtomGraph& heavyGraph, const Molecule& molecule);

}  // namespace silpack::nci
