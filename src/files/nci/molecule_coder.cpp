#include "files/nci/molecule_coder.h"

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
  codeAtoms(molecule);
  codeBonds(molecule);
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
