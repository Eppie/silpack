#include "files/nci/molecule_coder.h"

#include <algorithm>
#include <utility>

#include "core/hash.h"

namespace silpack::nci {
namespace {

std::uint64_t u(int value) { return static_cast<std::uint64_t>(value); }

}  // namespace

int MoleculeCoder::codeSmall(SymbolModel& model, int value, std::initializer_list<std::uint64_t> contexts) {
  return static_cast<int>(coder_.code(model, static_cast<std::uint32_t>(value), contexts));
}

void MoleculeCoder::code(Molecule& molecule) {
  codeCatalogNumbers(molecule);
  if (codeSmall(regular_, isRegular(molecule), {0})) {
    codeSkeleton(molecule);
  } else {
    codeAtoms(molecule);
    codeBonds(molecule);
  }
  codeZeroSigns(molecule);
  codeProperties(molecule);
  codeText(molecule.smiles, smiles_);
  codeHash(molecule);
  previous_ = molecule;
}

void MoleculeCoder::codeCatalogNumbers(Molecule& molecule) {
  const auto codeChange = [&](NumberModel& model, int& value, int before) {
    value = before + static_cast<int>(model.code(coder_, value - before));
  };
  codeChange(number_, molecule.number, previous_.number);
  codeChange(minute_, molecule.minute, previous_.minute);
  codeChange(serial_, molecule.serial, previous_.serial);
  codeText(molecule.comment, comment_);
  codeText(molecule.casNumber, cas_);
}

void MoleculeCoder::codeSkeleton(Molecule& molecule) {
  // What the compressor knows and the decompressor finds out.
  Skeleton whole;
  const int heavyAtoms = countHeavyAtoms(molecule);
  for (int i = 0; i < heavyAtoms; ++i) whole.addAtom(molecule.atoms[static_cast<std::size_t>(i)]);
  std::vector<Bond> bonds;
  std::vector<int> hydrogenParents;
  for (const Bond& bond : molecule.bonds) {
    if (bond.to >= heavyAtoms) {
      hydrogenParents.push_back(bond.from);
      continue;
    }
    whole.addBond(bond.from, bond.to, bond.order);
    bonds.push_back(bond);
  }

  Skeleton skeleton;
  const int size = static_cast<int>(count_.code(coder_, heavyAtoms, 1));
  for (int i = 0; i < size; ++i) codeAtom(skeleton, whole, i);

  codeBondList(skeleton, bonds);
  molecule.bonds = std::move(bonds);
  molecule.atoms.resize(static_cast<std::size_t>(size) + molecule.atoms.size() -
                        static_cast<std::size_t>(heavyAtoms));
  for (int i = 0; i < size; ++i) {
    Atom& atom = molecule.atoms[static_cast<std::size_t>(i)];
    atom.element = skeleton.atom(i).element;
    atom.charge = skeleton.atom(i).charge;
    atom.parity = skeleton.atom(i).parity;
  }
  codeHydrogens(skeleton, hydrogenParents, molecule);
  codePositions(skeleton, molecule);
}

/// Adds atom `i` to `skeleton`, with its bonds to earlier atoms.
void MoleculeCoder::codeAtom(Skeleton& skeleton, const Skeleton& whole, int i) {
  std::vector<Skeleton::Neighbor> links;
  if (i < whole.size()) {
    for (const auto& neighbor : whole.neighbors(i)) {
      if (neighbor.atom < i) links.push_back(neighbor);
    }
    std::ranges::sort(links, [](const auto& a, const auto& b) { return a.atom > b.atom; });
  }
  const auto kind = [&](int a) {
    return a < 0 ? 0 : hashOf({u(skeleton.atom(a).element), u(skeleton.degree(a)), u(skeleton.bondSum(a))});
  };
  const auto elementOf = [&](int a) { return a < 0 ? 0 : u(skeleton.atom(a).element); };

  links.resize(static_cast<std::size_t>(codeSmall(
      links_, static_cast<int>(links.size()),
      {kind(i - 1), hashOf({kind(i - 1), kind(i - 2)}), hashOf({kind(i - 1), kind(i - 2), kind(i - 3)}),
       hashOf({kind(i - 1), kind(i - 5), kind(i - 6)}), u(std::min(i, 3))})));
  int before = i;
  int count = 0;
  for (auto& link : links) {
    // For a second bond, what matters is the size of the ring that it closes.
    const int first = count == 0 ? -1 : links[0].atom;
    const std::uint64_t ring5 = first >= 4 ? u(skeleton.distance(first, i - 5, 9)) : 0;
    const std::uint64_t ring6 = first >= 5 ? u(skeleton.distance(first, i - 6, 9)) : 0;
    const std::uint64_t place = hashOf({u(count), u(static_cast<int>(links.size()))});
    const int back = codeSmall(
        linkBack_, before - link.atom,
        {place, hashOf({place, kind(i - 1)}), hashOf({place, kind(i - 1), kind(i - 2)}),
         hashOf({place, ring5, ring6, u(i - before)}), hashOf({place, kind(i - 5), kind(i - 6), ring6})});
    link.atom = before - back;
    before = link.atom;
    ++count;
  }

  const int parent = links.empty() ? -1 : links[0].atom;
  const int other = links.size() < 2 ? -1 : links[1].atom;
  Atom atom = i < whole.size() ? whole.atom(i) : Atom{};
  atom.element = codeSmall(linkedElement_, atom.element,
                           {elementOf(parent), hashOf({kind(parent), u(count)}),
                            hashOf({kind(parent), elementOf(i - 1), elementOf(i - 2)}),
                            hashOf({kind(parent), elementOf(other), u(parent - other)}),
                            hashOf({elementOf(i - 1), elementOf(i - 2), elementOf(i - 3), u(i - parent)}),
                            hashOf({kind(parent), kind(i - 1), kind(i - 2), kind(i - 3)})});
  skeleton.addAtom(atom);
  for (auto& link : links) {
    const std::uint64_t ends = hashOf({kind(link.atom), kind(i)});
    int lastOrder = 0;  // of the bond before this one in the chain
    for (const auto& neighbor : skeleton.neighbors(link.atom)) lastOrder = neighbor.order;
    link.order =
        codeSmall(linkOrder_, link.order,
                  {ends, hashOf({ends, u(lastOrder)}), hashOf({ends, u(count), u(i - link.atom)}),
                   hashOf({ends, kind(link.atom - 1), kind(link.atom - 2)}),
                   hashOf({ends, kind(i - 1), kind(i - 5)}), hashOf({elementOf(link.atom), elementOf(i)})});
    skeleton.addBond(link.atom, i, link.order);
  }
  atom.charge =
      codeSmall(linkedCharge_, atom.charge, {kind(i), hashOf({kind(i), kind(parent)}), elementOf(i)});
  atom.parity =
      codeSmall(linkedParity_, atom.parity, {kind(i), hashOf({kind(i), kind(parent)}), elementOf(i)});
  skeleton.setCharge(i, atom.charge);
  skeleton.setParity(i, atom.parity);
}

/// The skeleton says which bonds there are. This adds the order they are listed in, and
/// which of its two atoms each one names first.
void MoleculeCoder::codeBondList(const Skeleton& skeleton, std::vector<Bond>& bonds) {
  std::vector<Bond> left;  // in the usual order
  for (int i = 0; i < skeleton.size(); ++i) {
    for (const auto& neighbor : skeleton.neighbors(i)) {
      if (neighbor.atom < i) left.push_back({neighbor.atom, i, neighbor.order});
    }
  }
  bonds.resize(left.size());
  int rank = 0;
  int flipped = 0;
  for (Bond& bond : bonds) {
    const auto found = std::ranges::find_if(
        left, [&](const Bond& b) { return std::minmax(b.from, b.to) == std::minmax(bond.from, bond.to); });
    const bool closesRing = left.size() > 1 && left[1].to == left[0].to;
    rank = codeSmall(
        bondRank_, static_cast<int>(std::min<std::ptrdiff_t>(found - left.begin(), 255)),
        {u(rank), hashOf({u(rank), closesRing}), hashOf({u(rank), u(static_cast<int>(left.size()))})});
    const auto chosen = left.begin() + rank;
    flipped = codeSmall(
        bondFlipped_, bond.from > bond.to,
        {u(flipped), hashOf({u(flipped), u(rank)}), hashOf({u(flipped), u(chosen->to - chosen->from)})});
    bond = *chosen;
    if (flipped) std::swap(bond.from, bond.to);
    left.erase(chosen);
  }
}

/// `parents` has the atom that each hydrogen belongs to.
void MoleculeCoder::codeHydrogens(const Skeleton& skeleton, const std::vector<int>& parents,
                                  Molecule& molecule) {
  std::vector<int> counts(static_cast<std::size_t>(skeleton.size()));
  for (const int parent : parents) ++counts[static_cast<std::size_t>(parent)];

  int total = 0;
  for (int i = 0; i < skeleton.size(); ++i) {
    const Atom& atom = skeleton.atom(i);
    const std::uint64_t kind = hashOf({u(atom.element), u(atom.charge), u(skeleton.bondSum(i))});
    int& count = counts[static_cast<std::size_t>(i)];
    count = codeSmall(hydrogens_, count,
                      {kind, hashOf({kind, u(skeleton.degree(i)), u(atom.parity)}), u(atom.element)});
    for (int k = 0; k < count; ++k) molecule.bonds.push_back({i, skeleton.size() + total++, 1});
  }
  molecule.atoms.resize(static_cast<std::size_t>(skeleton.size() + total));
  for (int i = skeleton.size(); i < skeleton.size() + total; ++i) {
    molecule.atoms[static_cast<std::size_t>(i)].element = kHydrogen;
  }
}

/// Codes every position relative to an atom that is already in place.
void MoleculeCoder::codePositions(const Skeleton& skeleton, Molecule& molecule) {
  const auto at = [&](int i) -> Atom& { return molecule.atoms[static_cast<std::size_t>(i)]; };
  const auto offset = [&](int from, int to) {
    return from < 0 || to < 0 ? 0 : hashOf({u(at(to).x - at(from).x), u(at(to).y - at(from).y)});
  };
  const auto earlierNeighbor = [&](int i) {
    int result = -1;
    for (const auto& neighbor : skeleton.neighbors(i)) {
      if (neighbor.atom < i) result = std::max(result, neighbor.atom);
    }
    return result;
  };

  for (int i = 0; i < skeleton.size(); ++i) {
    const int parent = earlierNeighbor(i);
    const int origin = parent >= 0 ? parent : i - 1;
    const int grandparent = parent >= 0 ? earlierNeighbor(parent) : -1;
    const std::uint64_t last = hashOf({offset(grandparent, parent), parent >= 0});
    const std::uint64_t lastTwo =
        hashOf({last, grandparent >= 0 ? offset(earlierNeighbor(grandparent), grandparent) : 0});
    const int x0 = origin >= 0 ? at(origin).x : 0;
    const int y0 = origin >= 0 ? at(origin).y : 0;
    const int dx = static_cast<int>(heavyX_.code(coder_, at(i).x - x0, last, lastTwo));
    const int dy =
        static_cast<int>(heavyY_.code(coder_, at(i).y - y0, hashOf({last, u(dx)}), hashOf({lastTwo, u(dx)})));
    at(i).x = x0 + dx;
    at(i).y = y0 + dy;
  }

  int lastParent = -1;
  int rank = 0;  // among the hydrogens of the same atom
  for (std::size_t b =
           molecule.bonds.size() - (molecule.atoms.size() - static_cast<std::size_t>(skeleton.size()));
       b < molecule.bonds.size(); ++b) {
    const Bond& bond = molecule.bonds[b];
    rank = bond.from == lastParent ? rank + 1 : 0;
    lastParent = bond.from;
    std::uint64_t around = hashOf({u(rank), u(skeleton.atom(bond.from).element)});
    for (const auto& neighbor : skeleton.neighbors(bond.from))
      around = hashOf({around, offset(bond.from, neighbor.atom)});
    const std::uint64_t last = hashOf({u(rank), rank > 0 ? offset(bond.from, bond.to - 1) : 0});
    const int dx = static_cast<int>(hydrogenX_.code(coder_, at(bond.to).x - at(bond.from).x, around, last));
    const int dy = static_cast<int>(hydrogenY_.code(coder_, at(bond.to).y - at(bond.from).y,
                                                    hashOf({around, u(dx)}), hashOf({last, u(dx)})));
    at(bond.to).x = at(bond.from).x + dx;
    at(bond.to).y = at(bond.from).y + dy;
  }
}

void MoleculeCoder::codeAtoms(Molecule& molecule) {
  molecule.atoms.resize(
      static_cast<std::size_t>(count_.code(coder_, static_cast<int>(molecule.atoms.size()), 1)));
  Atom one;
  Atom two;  // the atoms before this one
  int dx = 0;
  int dy = 0;
  for (Atom& atom : molecule.atoms) {
    atom.element =
        codeSmall(element_, atom.element,
                  {u(one.element), hashOf({u(one.element), u(two.element)}),
                   hashOf({u(one.element), u(dx), u(dy)}), hashOf({u(one.element), u(one.x), u(one.y)})});
    atom.charge =
        codeSmall(charge_, atom.charge, {u(atom.element), hashOf({u(atom.element), u(one.element)})});
    atom.parity =
        codeSmall(parity_, atom.parity, {u(atom.element), hashOf({u(atom.element), u(one.element)})});
    const std::uint64_t kinds = hashOf({u(atom.element), u(one.element)});
    dx = static_cast<int>(x_.code(coder_, atom.x - one.x, kinds, hashOf({kinds, u(dx), u(dy)})));
    dy = static_cast<int>(y_.code(coder_, atom.y - one.y, hashOf({kinds, u(dx)}), hashOf({u(dx), u(dy)})));
    atom.x = one.x + dx;
    atom.y = one.y + dy;
    two = one;
    one = atom;
  }
}

void MoleculeCoder::codeBonds(Molecule& molecule) {
  molecule.bonds.resize(static_cast<std::size_t>(
      count_.code(coder_, static_cast<int>(molecule.bonds.size()), 2, molecule.atoms.size())));
  const auto element = [&](int i) { return u(molecule.atoms[static_cast<std::size_t>(i)].element); };
  Bond one;
  int step = 0;
  int back = 0;
  for (Bond& bond : molecule.bonds) {
    step = static_cast<int>(bondTo_.code(coder_, bond.to - one.to, u(step), hashOf({u(step), u(back)})));
    bond.to = one.to + step;
    back = static_cast<int>(bondFrom_.code(coder_, bond.to - bond.from, hashOf({u(step), element(bond.to)}),
                                           hashOf({u(step), u(back)})));
    bond.from = bond.to - back;
    const std::uint64_t kinds = hashOf({element(bond.from), element(bond.to)});
    bond.order = codeSmall(order_, bond.order,
                           {kinds, hashOf({kinds, u(one.order)}), hashOf({u(one.order), u(back)})});
    one = bond;
  }
}

void MoleculeCoder::codeZeroSigns(Molecule& molecule) {
  int before = 0;  // 0 at the first zero of the molecule, then 1 or 2
  int zeros = 0;
  for (Atom& atom : molecule.atoms) {
    if (atom.y != 0) continue;
    atom.belowZero =
        codeSmall(belowZero_, atom.belowZero,
                  {u(before), hashOf({u(before), u(atom.element)}), hashOf({u(before), u(zeros)})});
    before = atom.belowZero ? 2 : 1;
    ++zeros;
  }
}

void MoleculeCoder::codeProperties(Molecule& molecule) {
  const auto codeInt = [&](int value, std::uint64_t what, std::uint64_t context) {
    return static_cast<int>(property_.code(coder_, value, what, context));
  };
  molecule.properties.resize(
      static_cast<std::size_t>(codeInt(static_cast<int>(molecule.properties.size()), 0, 0)));
  for (PropertyLine& line : molecule.properties) {
    line.kind = static_cast<PropertyLine::Kind>(codeInt(static_cast<int>(line.kind), 1, 0));
    line.entries.resize(static_cast<std::size_t>(
        codeInt(static_cast<int>(line.entries.size()), 2, u(static_cast<int>(line.kind)))));
    int before = 0;
    for (auto& entry : line.entries) {
      entry.atom = before + codeInt(entry.atom - before, 3, 0);
      entry.value = codeInt(entry.value, 4, u(static_cast<int>(line.kind)));
      before = entry.atom;
    }
  }
}

void MoleculeCoder::codeHash(Molecule& molecule) {
  std::uint64_t hash = 0;
  for (int shift = 56; shift >= 0; shift -= 8) {
    hash = hash << 8 | coder_.code(hash_, molecule.hash >> shift & 0xFF, {0});
  }
  molecule.hash = hash;
}

void MoleculeCoder::codeText(std::string& text, SymbolModel& model) {
  constexpr char kEnd = '\0';
  std::string result;
  for (std::size_t i = 0;; ++i) {
    const char c = i < text.size() ? text[i] : kEnd;
    // The model takes as many of these as it has room for.
    std::uint64_t contexts[6];
    for (std::size_t length = 0; length < 6; ++length) {
      contexts[length] =
          hashText(std::string_view(result).substr(result.size() - std::min(result.size(), length + 1)));
    }
    const char next = static_cast<char>(
        model.contexts() == 4
            ? coder_.code(model, static_cast<std::uint8_t>(c),
                          {result.size(), contexts[0], contexts[1], contexts[2]})
            : coder_.code(model, static_cast<std::uint8_t>(c),
                          {contexts[0], contexts[1], contexts[2], contexts[3], contexts[4], contexts[5]}));
    if (next == kEnd) break;
    result += next;
  }
  text = result;
}

}  // namespace silpack::nci
