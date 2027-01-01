#include "files/nci/molecule_coder.h"

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>

#include "core/hash.h"
#include "core/sort.h"
#include "files/nci/structure_hash.h"

namespace silpack::nci {
namespace {

std::uint64_t u(int value) { return static_cast<std::uint64_t>(value); }

// V2000 atom, bond and property entry counts each occupy three decimal digits.
constexpr std::size_t kMaxCount = 999;

// A CAS registry number ends with a weighted check digit. Separate the last
// two digits of the serial number and restore the hyphens.
std::string registryNumber(int serial) {
  std::string digits = std::to_string(serial);
  if (digits.size() < 3) return {};
  int sum = 0, weight = 1;
  for (auto it = digits.rbegin(); it != digits.rend(); ++it) sum += (*it - '0') * weight++;
  digits.insert(digits.size() - 2, "-");
  return digits + "-" + static_cast<char>('0' + sum % 10);
}

int serialOf(const std::string& number) {
  if (number.size() < 6 || number.size() > 11) return 0;
  int serial = 0;
  for (std::size_t i = 0; i < number.size() - 2; ++i) {
    if (number[i] == '-') continue;
    if (number[i] < '0' || number[i] > '9') return 0;
    serial = 10 * serial + number[i] - '0';
  }
  return registryNumber(serial) == number ? serial : 0;
}

// Some records list several disconnected parts in succession. Each has its
// own trailing hydrogens and its own consecutive group of bonds.
Array<Molecule> splitFragments(const Molecule& whole) {
  Array<Molecule> pieces;
  std::size_t nextBond = 0;
  const int size = static_cast<int>(whole.atoms.size());
  for (int start = 0; start < size;) {
    int end = start + 1;
    while (end < size &&
           (whole.atoms[u(end - 1)].element != kHydrogen || whole.atoms[u(end)].element == kHydrogen))
      ++end;
    auto& part = pieces.emplace_back();
    part.atoms.assign(whole.atoms.begin() + start, whole.atoms.begin() + end);
    while (nextBond < whole.bonds.size()) {
      Bond bond = whole.bonds[nextBond];
      if (bond.from >= end || bond.to >= end) break;
      if (bond.from < start || bond.to < start) return {};
      bond.from -= start;
      bond.to -= start;
      part.bonds.push_back(bond);
      ++nextBond;
    }
    if (!isRegular(part)) return {};
    start = end;
  }
  if (nextBond != whole.bonds.size() || pieces.size() < 2) return {};
  return pieces;
}

// The charge field on an atom usually tells us its entry in the property
// lines as well. Charge code 4 denotes a doublet radical.
Array<PropertyLine> propertiesOf(const Molecule& molecule) {
  using Kind = PropertyLine::Kind;
  Array<PropertyLine> lines;
  for (const auto kind : {Kind::kCharge, Kind::kRadical}) {
    for (std::size_t i = 0; i < molecule.atoms.size(); ++i) {
      const int code = molecule.atoms[i].charge;
      if (code == 0 || (code == 4) != (kind == Kind::kRadical)) continue;
      if (lines.empty() || lines.back().kind != kind || lines.back().entries.size() == 8)
        lines.push_back({kind, {}});
      lines.back().entries.push_back({static_cast<int>(i), code == 4 ? 2 : 4 - code});
    }
  }
  return lines;
}

}  // namespace

int MoleculeCoder::codeSmall(SymbolModel& model, int value, std::initializer_list<std::uint64_t> contexts) {
  return static_cast<int>(coder_.code(model, static_cast<std::uint32_t>(value), contexts));
}

void MoleculeCoder::code(Molecule& molecule, std::size_t maxRecordBytes) {
  remaining_ = maxRecordBytes;
  codeCatalogNumbers(molecule);
  std::optional<HeavyAtomGraph> heavyGraph;
  if (codeSmall(regular_, isRegular(molecule), {0})) {
    heavyGraph = codeHeavyAtomGraph(molecule);
  } else if (!codeFragments(molecule)) {
    codeAtoms(molecule);
    codeBonds(molecule);
  }
  codeZeroSigns(molecule);
  codeProperties(molecule);
  if (!heavyGraph || !smiles_.code(*heavyGraph, countHydrogens(*heavyGraph, molecule), molecule.smiles)) {
    codeText(molecule.smiles, smilesText_);
  }
  codeHash(molecule);
  previous_ = molecule;
}

void MoleculeCoder::codeCatalogNumbers(Molecule& molecule) {
  const auto codeChange = [&](NumberModel& model, int& value, int before) {
    value = before + static_cast<int>(model.code(coder_, value - before));
  };
  codeChange(number_, molecule.number, previous_.number);
  codeChange(minute_, molecule.minute, previous_.minute);

  // Two series of serials are interleaved. Send which previous serial is
  // closer, then the change within that series. In the second series both
  // catalog numbers usually advance by the same amount.
  const auto distance = [&](int value) { return std::abs(std::int64_t{molecule.serial} - value); };
  const bool second = distance(lastSerial_[1]) < distance(lastSerial_[0]);
  const auto track =
      coder_.code(track_, second, {lastTrack_, std::int64_t{molecule.number} - previous_.number != 1});
  const auto advance = std::int64_t{molecule.number} - lastNumber_[track];
  const auto predicted = lastSerial_[track] + (track ? advance : 0);
  const auto residual = serial_.code(coder_, molecule.serial - predicted, track, track && advance > 1);
  if (residual < std::numeric_limits<int>::min() - predicted ||
      residual > std::numeric_limits<int>::max() - predicted)
    throw std::runtime_error("NCI serial out of range");
  molecule.serial = static_cast<int>(predicted + residual);
  lastSerial_[track] = molecule.serial;
  lastNumber_[track] = molecule.number;
  lastTrack_ = track;

  const int serial = serialOf(molecule.casNumber);
  const int kind = molecule.casNumber.empty() ? 0 : serial ? 1 : 2;
  const auto gap = std::int64_t{molecule.serial} - previous_.serial;
  const int form =
      codeSmall(catalog_, kind, {0, static_cast<std::uint64_t>(gap), previous_.casNumber.empty()});
  if (form == 1) {
    molecule.casNumber = registryNumber(registry_.code(coder_, serial));
  } else if (form == 0) {
    molecule.casNumber.clear();
  } else {
    codeText(molecule.casNumber, cas_);
  }
  // The comment usually repeats this number or consists of one space.
  const int comment = molecule.comment == " " ? 0 : molecule.comment == molecule.casNumber ? 1 : 2;
  const int choice = codeSmall(catalog_, comment, {1, u(form + 100), static_cast<std::uint64_t>(gap + 2)});
  if (choice == 2)
    codeText(molecule.comment, comment_);
  else
    molecule.comment = choice == 1 ? molecule.casNumber : " ";
}

HeavyAtomGraph MoleculeCoder::codeHeavyAtomGraph(Molecule& molecule) {
  // What the compressor knows and the decompressor finds out.
  HeavyAtomGraph whole;
  const int heavyAtoms = countHeavyAtoms(molecule);
  for (int i = 0; i < heavyAtoms; ++i) whole.addAtom(molecule.atoms[static_cast<std::size_t>(i)]);
  Array<Bond> bonds;
  Array<int> hydrogenParents;
  for (const Bond& bond : molecule.bonds) {
    if (bond.to >= heavyAtoms) {
      hydrogenParents.push_back(bond.from);
      continue;
    }
    whole.addBond(bond.from, bond.to, bond.order);
    bonds.push_back(bond);
  }

  HeavyAtomGraph heavyGraph;
  const auto count = count_.codeBounded(coder_, static_cast<std::size_t>(heavyAtoms), kMaxHeavyAtoms, 1);
  if (count == 0) throw std::runtime_error("empty NCI skeleton");
  const int size = static_cast<int>(count);
  for (int i = 0; i < size; ++i) codeAtom(heavyGraph, whole, i, size - i);

  codeBondList(heavyGraph, bonds);
  molecule.bonds = std::move(bonds);
  molecule.atoms.resize(static_cast<std::size_t>(size) + molecule.atoms.size() -
                        static_cast<std::size_t>(heavyAtoms));
  for (int i = 0; i < size; ++i) {
    Atom& atom = molecule.atoms[static_cast<std::size_t>(i)];
    atom.element = heavyGraph.atom(i).element;
    atom.charge = heavyGraph.atom(i).charge;
    atom.parity = heavyGraph.atom(i).parity;
  }
  codeHydrogens(heavyGraph, hydrogenParents, molecule);
  layout_.code(heavyGraph, molecule);
  return heavyGraph;
}

/// Adds atom `i` to `skeleton`, with its bonds to earlier atoms.
void MoleculeCoder::codeAtom(HeavyAtomGraph& heavyGraph, const HeavyAtomGraph& whole, int i, int left) {
  Array<HeavyAtomGraph::Neighbor> links;
  if (i < whole.size()) {
    for (const auto& neighbor : whole.neighbors(i)) {
      if (neighbor.atom < i) links.push_back(neighbor);
    }
    // Regular molecules have at most kMaxLinks bonds to distinct earlier atoms.
    insertionSort(links.data(), links.size(), [](const auto& a, const auto& b) { return a.atom > b.atom; });
  }
  const auto kind = [&](int a) {
    return a < 0 ? 0
                 : hashOf({u(heavyGraph.atom(a).element), u(heavyGraph.degree(a)), u(heavyGraph.bondSum(a))});
  };
  const auto elementOf = [&](int a) { return a < 0 ? 0 : u(heavyGraph.atom(a).element); };

  // Many drawings share entire chains. Describe the last few atoms by their
  // positions relative to earlier neighbors, so a chain can match anywhere.
  // The four hashes cover prefixes of the same walk, including when the
  // molecule has fewer than 3, 6 or 11 earlier atoms.
  std::uint64_t shortChain = 0, middle = 0, longChain = 0, full = 0;
  for (int j = i - 1; j >= 0; --j) {
    full = hashOf({full, elementOf(j)});
    for (const auto& link : heavyGraph.neighbors(j)) {
      if (link.atom < j) full = hashOf({full, u(j - link.atom), u(link.order)});
    }
    if (i - j <= 3) shortChain = full;
    if (i - j <= 6) middle = full;
    if (i - j <= 11) longChain = full;
  }
  const auto remaining = u(std::min(left, 5));
  const auto field = [&](Field which, ContextMixingSymbolModel& model, int value,
                         std::initializer_list<std::optional<std::uint64_t>> contexts) {
    const auto first = contexts.begin()->value();
    const auto second = (contexts.begin() + 1)->value();
    // Four groups of 256 tokens identify the last field and value. Other groups give
    // the field to predict, position in the molecule and the local bond pattern.
    const auto tokens = std::array<std::uint32_t, 6>{lastField_,
                                                     1024 + static_cast<std::uint32_t>(which),
                                                     1030 + static_cast<std::uint32_t>(std::min(i, 30)),
                                                     1062 + static_cast<std::uint32_t>(std::min(left, 30)),
                                                     1100 + static_cast<std::uint32_t>(first & 511),
                                                     1700 + static_cast<std::uint32_t>(kind(i - 1) & 1023)};
    chain_.advance(tokens);
    std::uint32_t open = 0;
    for (int j = std::max(0, i - 8); j < i; ++j) {
      const auto element = elementOf(j);
      const int typical = element == 6 ? 4 : element == 7 ? 3 : element == 8 ? 2 : 1;
      open = open * 2 + (heavyGraph.bondSum(j) < typical);
    }
    const std::array<std::uint32_t, 9> hints = {lastField_,
                                                1024 + static_cast<std::uint32_t>(which),
                                                1032 + static_cast<std::uint32_t>(std::min(left, 8)),
                                                1100 + static_cast<std::uint32_t>(elementOf(i - 1)),
                                                1300 + static_cast<std::uint32_t>(elementOf(i - 2)),
                                                1500 + open,
                                                1800 + static_cast<std::uint32_t>(second & 1023),
                                                2900 + static_cast<std::uint32_t>(first & 1023),
                                                3940 + static_cast<std::uint32_t>(std::min(i, 8))};
    neighbors_.advance(hints);
    const std::array forecasts = {chain_.forecast(fields_[which]), neighbors_.forecast(local_[which])};
    const std::array<std::size_t, 3> mixerContexts = {first & 63, second & 31, remaining};
    // An open bond near the end of the chain is a strong clue to which
    // atom a link can reach. Retain the whole pattern for short branches.
    const std::array<std::uint64_t, 8> links = {open,
                                                hashOf({open, remaining}),
                                                hashOf({open, shortChain}),
                                                hashOf({open, middle}),
                                                hashOf({open, first}),
                                                hashOf({first, remaining}),
                                                hashOf({lastField_, shortChain}),
                                                hashOf({open, lastField_})};
    model.begin(contexts, {}, mixerContexts, forecasts, links);
    const auto actual = coder_.codeWith(model, static_cast<std::uint32_t>(value));
    chain_.learn(actual);
    neighbors_.learn(actual);
    lastField_ = static_cast<std::uint32_t>(which * 256 + actual);
    return static_cast<int>(actual);
  };
  links.resize(static_cast<std::size_t>(field(
      kLinkCount, links_, static_cast<int>(links.size()),
      {kind(i - 1), hashOf({kind(i - 1), kind(i - 2)}), hashOf({kind(i - 1), kind(i - 2), kind(i - 3)}),
       hashOf({kind(i - 1), kind(i - 5), kind(i - 6)}), u(std::min(i, 3)), shortChain, middle, longChain,
       full, hashOf({full, u(left)}), hashOf({remaining, shortChain}), hashOf({kind(i - 1), remaining}),
       hashOf({kind(i - 1), kind(i - 2), kind(i - 3), kind(i - 4), kind(i - 5), kind(i - 6)})})));
  int before = i;
  int count = 0;
  for (auto& link : links) {
    // For a second bond, what matters is the size of the ring that it closes.
    const int first = count == 0 ? -1 : links[0].atom;
    const std::uint64_t ring5 = first >= 4 ? u(heavyGraph.boundedBondDistance(first, i - 5, 9)) : 0;
    const std::uint64_t ring6 = first >= 5 ? u(heavyGraph.boundedBondDistance(first, i - 6, 9)) : 0;
    const std::uint64_t place = hashOf({u(count), u(static_cast<int>(links.size()))});
    const int back =
        field(kDistance, linkBack_, before - link.atom,
              {place, hashOf({place, kind(i - 1)}), hashOf({place, kind(i - 1), kind(i - 2)}),
               hashOf({place, ring5, ring6, u(i - before)}), hashOf({place, kind(i - 5), kind(i - 6), ring6}),
               hashOf({place, shortChain}), hashOf({place, middle}), hashOf({place, longChain}),
               hashOf({place, full, u(left)}), hashOf({remaining, place, shortChain}),
               hashOf({kind(i - 1), kind(i - 2), kind(i - 3), kind(i - 4), kind(i - 5), place}),
               hashOf({ring5, ring6, place})});
    if (back < 1 || back > before) throw std::runtime_error("invalid NCI link distance");
    link.atom = before - back;
    before = link.atom;
    ++count;
  }

  const int parent = links.empty() ? -1 : links[0].atom;
  const int other = links.size() < 2 ? -1 : links[1].atom;
  Atom atom = i < whole.size() ? whole.atom(i) : Atom{};
  const auto back = hashOf({u(i - parent), u(i - other), u(count)});
  atom.element =
      field(kElement, linkedElement_, atom.element,
            {elementOf(parent), hashOf({kind(parent), u(count)}),
             hashOf({kind(parent), elementOf(i - 1), elementOf(i - 2)}),
             hashOf({kind(parent), elementOf(other), u(parent - other)}),
             hashOf({elementOf(i - 1), elementOf(i - 2), elementOf(i - 3), u(i - parent)}),
             hashOf({kind(parent), kind(i - 1), kind(i - 2), kind(i - 3)}), hashOf({back, shortChain}),
             hashOf({back, middle}), hashOf({back, longChain}), hashOf({back, full}),
             hashOf({back, full, u(left)}), hashOf({back, shortChain, remaining}),
             hashOf({remaining, kind(parent), back}), hashOf({u(left), kind(parent), kind(other)}),
             hashOf({elementOf(parent), kind(i - 1), kind(i - 2), remaining})});
  if (atom.element <= kHydrogen || atom.element >= kElements)
    throw std::runtime_error("invalid NCI heavy atom");
  heavyGraph.addAtom(atom);
  for (auto& link : links) {
    const std::uint64_t ends = hashOf({kind(link.atom), kind(i)});
    int lastOrder = 0;  // of the bond before this one in the chain
    for (const auto& neighbor : heavyGraph.neighbors(link.atom)) lastOrder = neighbor.order;
    link.order = field(
        kOrder, linkOrder_, link.order,
        {ends, hashOf({ends, u(lastOrder)}), hashOf({ends, u(count), u(i - link.atom)}),
         hashOf({ends, kind(link.atom - 1), kind(link.atom - 2)}), hashOf({ends, kind(i - 1), kind(i - 5)}),
         hashOf({elementOf(link.atom), elementOf(i)}), hashOf({back, ends, shortChain}),
         hashOf({back, ends, middle}), hashOf({back, ends, longChain}), hashOf({back, ends, full, u(left)}),
         hashOf({ends, u(lastOrder), remaining}), hashOf({back, kind(i - 1), elementOf(i), remaining})});
    heavyGraph.addBond(link.atom, i, link.order);
  }
  atom.charge =
      codeSmall(linkedCharge_, atom.charge, {kind(i), hashOf({kind(i), kind(parent)}), elementOf(i)});
  atom.parity =
      codeSmall(linkedParity_, atom.parity, {kind(i), hashOf({kind(i), kind(parent)}), elementOf(i)});
  heavyGraph.setCharge(i, atom.charge);
  heavyGraph.setParity(i, atom.parity);
}

/// The skeleton says which bonds there are. This adds the order they are listed in, and
/// which of its two atoms each one names first.
void MoleculeCoder::codeBondList(const HeavyAtomGraph& heavyGraph, Array<Bond>& bonds) {
  Array<Bond> left;  // in the usual order
  for (int i = 0; i < heavyGraph.size(); ++i) {
    for (const auto& neighbor : heavyGraph.neighbors(i)) {
      if (neighbor.atom < i) left.push_back({neighbor.atom, i, neighbor.order});
    }
  }
  if (left.size() > kMaxHeavyBonds) throw std::runtime_error("too many NCI skeleton bonds");
  bonds.resize(left.size());
  int rank = 0;
  int flipped = 0;
  for (Bond& bond : bonds) {
    const auto found = std::ranges::find_if(
        left, [&](const Bond& b) { return std::minmax(b.from, b.to) == std::minmax(bond.from, bond.to); });
    const bool closesRing = left.size() > 1 && left[1].to == left[0].to;
    rank = codeSmall(
        bondRank_, static_cast<int>(found - left.begin()),
        {u(rank), hashOf({u(rank), closesRing}), hashOf({u(rank), u(static_cast<int>(left.size()))})});
    if (std::cmp_greater_equal(rank, left.size())) throw std::runtime_error("invalid NCI bond rank");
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
void MoleculeCoder::codeHydrogens(const HeavyAtomGraph& heavyGraph, const Array<int>& parents,
                                  Molecule& molecule) {
  Array<int> counts(static_cast<std::size_t>(heavyGraph.size()));
  for (const int parent : parents) ++counts[static_cast<std::size_t>(parent)];

  int total = 0;
  for (int i = 0; i < heavyGraph.size(); ++i) {
    const Atom& atom = heavyGraph.atom(i);
    const std::uint64_t kind = hashOf({u(atom.element), u(atom.charge), u(heavyGraph.bondSum(i))});
    int& count = counts[static_cast<std::size_t>(i)];
    count = codeSmall(hydrogens_, count,
                      {kind, hashOf({kind, u(heavyGraph.degree(i)), u(atom.parity)}), u(atom.element)});
    for (int k = 0; k < count; ++k) molecule.bonds.push_back({i, heavyGraph.size() + total++, 1});
  }
  if (molecule.bonds.size() > kMaxCount || std::cmp_greater(heavyGraph.size() + total, kMaxCount))
    throw std::runtime_error("too many NCI hydrogens");
  molecule.atoms.resize(static_cast<std::size_t>(heavyGraph.size() + total));
  for (int i = heavyGraph.size(); i < heavyGraph.size() + total; ++i) {
    molecule.atoms[static_cast<std::size_t>(i)].element = kHydrogen;
  }
}

bool MoleculeCoder::codeFragments(Molecule& molecule) {
  auto pieces = splitFragments(molecule);
  if (!codeSmall(fragments_, !pieces.empty(), {0})) return false;
  molecule.atoms.clear();
  molecule.bonds.clear();
  std::size_t i = 0;
  do {
    if (i == pieces.size()) pieces.emplace_back();
    auto& piece = pieces[i++];
    codeHeavyAtomGraph(piece);
    if (piece.atoms.size() > kMaxCount - molecule.atoms.size() ||
        piece.bonds.size() > kMaxCount - molecule.bonds.size())
      throw std::runtime_error("oversized NCI fragment list");
    const int offset = static_cast<int>(molecule.atoms.size());
    molecule.atoms.insert(molecule.atoms.end(), piece.atoms.begin(), piece.atoms.end());
    for (const auto& bond : piece.bonds)
      molecule.bonds.push_back({offset + bond.from, offset + bond.to, bond.order});
  } while (codeSmall(moreFragments_, i < pieces.size(), {std::min<std::size_t>(i, 3)}));
  return true;
}

void MoleculeCoder::codeAtoms(Molecule& molecule) {
  molecule.atoms.resize(count_.codeBounded(coder_, molecule.atoms.size(), kMaxCount, 1));
  Atom one;
  Atom two;  // the atoms before this one
  int dx = 0;
  int dy = 0;
  for (Atom& atom : molecule.atoms) {
    atom.element =
        codeSmall(element_, atom.element,
                  {u(one.element), hashOf({u(one.element), u(two.element)}),
                   hashOf({u(one.element), u(dx), u(dy)}), hashOf({u(one.element), u(one.x), u(one.y)})});
    if (atom.element == 0 || atom.element >= kElements) throw std::runtime_error("invalid NCI element");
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
  molecule.bonds.resize(
      count_.codeBounded(coder_, molecule.bonds.size(), kMaxCount, 2, molecule.atoms.size()));
  const int atoms = static_cast<int>(molecule.atoms.size());
  const auto element = [&](int i) { return u(molecule.atoms[static_cast<std::size_t>(i)].element); };
  Bond one;
  int step = 0;
  int back = 0;
  for (Bond& bond : molecule.bonds) {
    const auto change = bondTo_.code(coder_, bond.to - one.to, u(step), hashOf({u(step), u(back)}));
    if (change < -one.to || change >= atoms - one.to) throw std::runtime_error("invalid NCI bond target");
    step = static_cast<int>(change);
    bond.to = one.to + step;
    const auto distance = bondFrom_.code(coder_, bond.to - bond.from, hashOf({u(step), element(bond.to)}),
                                         hashOf({u(step), u(back)}));
    if (distance <= bond.to - atoms || distance > bond.to || distance == 0)
      throw std::runtime_error("invalid NCI bond source");
    back = static_cast<int>(distance);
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
  auto predicted = propertiesOf(molecule);
  if (codeSmall(standardProperties_, predicted == molecule.properties, {0, predicted.size()})) {
    molecule.properties = std::move(predicted);
    return;
  }
  const auto codeInt = [&](int value, std::uint64_t what, std::uint64_t context) {
    return static_cast<int>(property_.code(coder_, value, what, context));
  };
  // A property line uses ten bytes for the label, count and newline, then two
  // four-column numbers for each entry.
  constexpr std::size_t kLineBytes = 10;
  constexpr std::size_t kEntryBytes = 8;
  molecule.properties.resize(
      property_.codeBounded(coder_, molecule.properties.size(), remaining_ / kLineBytes));
  remaining_ -= molecule.properties.size() * kLineBytes;
  for (PropertyLine& line : molecule.properties) {
    line.kind = static_cast<PropertyLine::Kind>(codeInt(static_cast<int>(line.kind), 1, 0));
    const auto limit = std::min(kMaxCount, remaining_ / kEntryBytes);
    line.entries.resize(
        property_.codeBounded(coder_, line.entries.size(), limit, 2, u(static_cast<int>(line.kind))));
    remaining_ -= line.entries.size() * kEntryBytes;
    int before = 0;
    for (auto& entry : line.entries) {
      entry.atom = before + codeInt(entry.atom - before, 3, 0);
      entry.value = codeInt(entry.value, 4, u(static_cast<int>(line.kind)));
      before = entry.atom;
    }
  }
}

void MoleculeCoder::codeHash(Molecule& molecule) {
  const std::uint64_t computed = structureHash(molecule);
  if (codeSmall(computedHash_, molecule.hash == computed, {0})) {
    molecule.hash = computed;
    return;
  }
  const auto high = coder_.codeEvenly(static_cast<std::uint32_t>(molecule.hash >> 32), 32);
  const auto low = coder_.codeEvenly(static_cast<std::uint32_t>(molecule.hash), 32);
  molecule.hash = (std::uint64_t{high} << 32) | low;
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
    if (remaining_ == 0) throw std::runtime_error("NCI text exceeds record size");
    --remaining_;
    result += next;
  }
  text = result;
}

}  // namespace silpack::nci
