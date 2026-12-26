#include "files/nci/skeleton.h"

#include <algorithm>

namespace silpack::nci {

int Skeleton::bondSum(int i) const {
  int sum = 0;
  for (const Neighbor& neighbor : neighbors(i)) sum += neighbor.order;
  return sum;
}

int Skeleton::distance(int from, int to, int limit) const {
  std::vector<bool> reached(atoms_.size());
  std::vector<int> frontier = {from};
  reached[static_cast<std::size_t>(from)] = true;
  for (int steps = 0; steps < limit && !frontier.empty(); ++steps) {
    std::vector<int> next;
    for (const int atom : frontier) {
      if (atom == to) return steps;
      for (const Neighbor& neighbor : neighbors(atom)) {
        if (reached[static_cast<std::size_t>(neighbor.atom)]) continue;
        reached[static_cast<std::size_t>(neighbor.atom)] = true;
        next.push_back(neighbor.atom);
      }
    }
    frontier = std::move(next);
  }
  return limit;
}

int countHeavyAtoms(const Molecule& molecule) {
  return static_cast<int>(
      std::ranges::count_if(molecule.atoms, [](const Atom& a) { return a.element != kHydrogen; }));
}

bool isRegular(const Molecule& molecule) {
  const int heavyAtoms = countHeavyAtoms(molecule);
  const int atoms = static_cast<int>(molecule.atoms.size());
  const int heavyBonds = static_cast<int>(molecule.bonds.size()) - (atoms - heavyAtoms);
  if (heavyAtoms == 0 || heavyBonds < 0) return false;

  for (int i = 0; i < atoms; ++i) {
    const Atom& atom = molecule.atoms[static_cast<std::size_t>(i)];
    if ((atom.element == kHydrogen) != (i >= heavyAtoms)) return false;
    if (i >= heavyAtoms && (atom.charge != 0 || atom.parity != 0)) return false;
  }
  int parent = 0;
  for (int i = 0; i < static_cast<int>(molecule.bonds.size()); ++i) {
    const Bond& bond = molecule.bonds[static_cast<std::size_t>(i)];
    if (i < heavyBonds) {
      if (bond.from >= heavyAtoms || bond.to >= heavyAtoms) return false;
    } else {
      if (bond.to != heavyAtoms + i - heavyBonds || bond.order != 1) return false;
      if (bond.from < parent || bond.from >= heavyAtoms) return false;
      parent = bond.from;
    }
  }
  return true;
}

}  // namespace silpack::nci
