#include "files/nci/heavy_atom_graph.h"

#include <algorithm>
#include <utility>

namespace silpack::nci {

int HeavyAtomGraph::bondSum(int i) const {
  int sum = 0;
  for (const Neighbor& neighbor : neighbors(i)) sum += neighbor.order;
  return sum;
}

int HeavyAtomGraph::boundedBondDistance(int from, int to, int limit) const {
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

std::vector<int> countHydrogens(const HeavyAtomGraph& heavyGraph, const Molecule& molecule) {
  std::vector<int> counts(static_cast<std::size_t>(heavyGraph.size()));
  for (const Bond& bond : molecule.bonds) {
    if (bond.to >= heavyGraph.size()) ++counts[static_cast<std::size_t>(bond.from)];
  }
  return counts;
}

bool isRegular(const Molecule& molecule) {
  const int heavyAtoms = countHeavyAtoms(molecule);
  const int atoms = static_cast<int>(molecule.atoms.size());
  const int heavyBonds = static_cast<int>(molecule.bonds.size()) - (atoms - heavyAtoms);
  if (heavyAtoms == 0 || heavyAtoms > kMaxHeavyAtoms) return false;
  if (heavyBonds < 0 || heavyBonds > kMaxHeavyBonds) return false;

  for (int i = 0; i < atoms; ++i) {
    const Atom& atom = molecule.atoms[static_cast<std::size_t>(i)];
    if ((atom.element == kHydrogen) != (i >= heavyAtoms)) return false;
    if (i >= heavyAtoms && (atom.charge != 0 || atom.parity != 0)) return false;
  }
  std::vector<int> links(static_cast<std::size_t>(heavyAtoms));
  std::vector<int> hydrogens(static_cast<std::size_t>(heavyAtoms));
  std::vector<std::pair<int, int>> pairs;
  int parent = 0;
  for (int i = 0; i < static_cast<int>(molecule.bonds.size()); ++i) {
    const Bond& bond = molecule.bonds[static_cast<std::size_t>(i)];
    if (i < heavyBonds) {
      if (bond.from >= heavyAtoms || bond.to >= heavyAtoms) return false;
      pairs.emplace_back(std::minmax(bond.from, bond.to));
      if (++links[static_cast<std::size_t>(pairs.back().second)] > kMaxLinks) return false;
    } else {
      if (bond.to != heavyAtoms + i - heavyBonds || bond.order != 1) return false;
      if (bond.from < parent || bond.from >= heavyAtoms) return false;
      parent = bond.from;
      if (++hydrogens[static_cast<std::size_t>(parent)] > kMaxHydrogens) return false;
    }
  }
  std::ranges::sort(pairs);
  return std::ranges::adjacent_find(pairs) == pairs.end();
}

}  // namespace silpack::nci
