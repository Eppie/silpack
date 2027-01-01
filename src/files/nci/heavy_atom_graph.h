#pragma once

#include "files/nci/molecule.h"

#include "core/array.h"

namespace silpack::nci {

// How the atoms of a molecule are connected, leaving out the hydrogens. Atoms get added
// one at a time, each with its bonds to earlier ones.
class HeavyAtomGraph {
 public:
  struct Neighbor {
    int atom = 0;
    int order = 1;
  };

  void addAtom(const Atom& atom) { atoms_.push_back({atom, {}}); }
  void addBond(int a, int b, int order) {
    addNeighbor(a, b, order);
    addNeighbor(b, a, order);
  }

  void setCharge(int i, int charge) { atoms_[static_cast<std::size_t>(i)].atom.charge = charge; }
  void setParity(int i, int parity) { atoms_[static_cast<std::size_t>(i)].atom.parity = parity; }

  int size() const { return static_cast<int>(atoms_.size()); }
  const Atom& atom(int i) const { return atoms_[static_cast<std::size_t>(i)].atom; }
  const Array<Neighbor>& neighbors(int i) const { return atoms_[static_cast<std::size_t>(i)].neighbors; }
  int degree(int i) const { return static_cast<int>(neighbors(i).size()); }
  /// The sum of the orders of an atom's bonds.
  int bondSum(int i) const { return atoms_[static_cast<std::size_t>(i)].bondSum; }

  /// The number of bonds between two atoms, at most `limit`. `limit` if there is no path.
  int boundedBondDistance(int from, int to, int limit) const;

 private:
  struct Vertex {
    Atom atom;
    Array<Neighbor> neighbors;
    int bondSum = 0;
  };
  Array<Vertex> atoms_;

  void addNeighbor(int from, int to, int order) {
    auto& vertex = atoms_[static_cast<std::size_t>(from)];
    vertex.neighbors.push_back({to, order});
    vertex.bondSum += order;
  }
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
Array<int> countHydrogens(const HeavyAtomGraph& heavyGraph, const Molecule& molecule);

}  // namespace silpack::nci
