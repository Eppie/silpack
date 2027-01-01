#include "files/nci/molecule.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace silpack::nci {
namespace {

// One or two letters and a trailing zero for writeRecord's %s.
struct ElementSymbol {
  char text[3]{};
  std::uint8_t size;

  template <std::size_t N>
  consteval ElementSymbol(const char (&name)[N]) : size(N - 1) {
    static_assert(N <= 3);
    std::copy_n(name, N, text);
  }
};
constexpr ElementSymbol kNames[kElements] = {
    "",   "H",  "He", "Li", "Be", "B",  "C",  "N",  "O",  "F",  "Ne", "Na", "Mg", "Al", "Si",
    "P",  "S",  "Cl", "Ar", "K",  "Ca", "Sc", "Ti", "V",  "Cr", "Mn", "Fe", "Co", "Ni", "Cu",
    "Zn", "Ga", "Ge", "As", "Se", "Br", "Kr", "Rb", "Sr", "Y",  "Zr", "Nb", "Mo", "Tc", "Ru",
    "Rh", "Pd", "Ag", "Cd", "In", "Sn", "Sb", "Te", "I",  "Xe", "Cs", "Ba", "La", "Ce", "Pr",
    "Nd", "Pm", "Sm", "Eu", "Gd", "Tb", "Dy", "Ho", "Er", "Tm", "Yb", "Lu", "Hf", "Ta", "W",
    "Re", "Os", "Ir", "Pt", "Au", "Hg", "Tl", "Pb", "Bi", "Po", "At", "Rn", "Fr", "Ra", "Ac",
    "Th", "Pa", "U",  "Np", "Pu", "Am", "Cm", "Bk", "Cf", "Es", "Fm", "Md", "No", "Lr"};

constexpr std::string_view kConnectionTableEnd = "M  END\n";

template <typename... Args>
void print(std::string& text, const char* format, Args... args) {
  std::array<char, 128> buffer;
  const int length = std::snprintf(buffer.data(), buffer.size(), format, args...);
  text.append(buffer.data(), static_cast<std::size_t>(std::min<int>(length, buffer.size() - 1)));
}

/// Reads the text piece by piece. Once something is not as expected, everything after it
/// comes out as 0 or empty, and ok() is false.
class Reader {
 public:
  explicit Reader(std::string_view text) : text_(text) {}

  bool ok() const { return ok_; }
  bool startsWith(std::string_view expected) const { return text_.starts_with(expected); }

  void skip(std::size_t count) { take(count); }

  std::string_view take(std::size_t count) {
    if (count > text_.size()) {
      ok_ = false;
      text_ = {};
      return {};
    }
    const std::string_view result = text_.substr(0, count);
    text_.remove_prefix(count);
    return result;
  }

  std::string_view line() {
    const std::string_view result = take(text_.find('\n'));
    skip(1);
    return result;
  }

  /// A number that takes up `width` characters, padded with spaces on the left.
  int number(std::size_t width) { return toNumber(take(width)); }

  int toNumber(std::string_view digits) {
    digits.remove_prefix(std::min(digits.find_first_not_of(' '), digits.size()));
    int value = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), value);
    if (error != std::errc() || end != digits.data() + digits.size()) ok_ = false;
    return value;
  }

  /// A number with 4 decimals, times 10,000.
  int coordinate() {
    const std::string_view text = take(10);
    if (!ok_) return 0;
    const int whole = toNumber(text.substr(0, 5));
    const int decimals = toNumber(text.substr(6));
    const bool negative = text.substr(0, 5).find('-') != std::string_view::npos;
    return std::abs(whole) < 10000 ? (negative ? -1 : 1) * (std::abs(whole) * 10000 + decimals) : 0;
  }

 private:
  std::string_view text_;
  bool ok_ = true;
};

void writeCoordinate(std::string& text, int value, bool belowZero = false) {
  const int magnitude = std::abs(value);
  std::string whole = std::to_string(magnitude / 10000);
  if (value < 0 || belowZero) whole.insert(0, 1, '-');
  print(text, "%5s.%04d", whole.c_str(), magnitude % 10000);
}

void writeField(std::string& text, const char* name, const std::string& value) {
  print(text, "> <%s>\n", name);
  text += value;
  text += "\n\n";
}

}  // namespace

std::string_view elementName(int element) {
  const auto& symbol = kNames[element];
  return {symbol.text, symbol.size};
}

int findElement(std::string_view name) {
  if (name.empty() || name.size() > 2 || name.back() == '\0') return 0;
  const char symbol[] = {name[0], name.size() == 2 ? name[1] : '\0'};
  for (int i = 1; i < kElements; ++i) {
    if (std::memcmp(kNames[i].text, symbol, sizeof(symbol)) == 0) return i;
  }
  return 0;
}

std::string writeRecord(const Molecule& molecule) {
  std::string text;
  print(text, "%d\nROtclserve111500%02d%02d2D 0   0.00000     0.00000%d\n", molecule.number,
        molecule.minute / 60, molecule.minute % 60, molecule.serial);
  text += molecule.comment;
  print(text, "\n%3d%3d  0  0  0  0  0  0  0  0%3d V2000\n", static_cast<int>(molecule.atoms.size()),
        static_cast<int>(molecule.bonds.size()), static_cast<int>(molecule.properties.size()) + 1);

  for (const Atom& atom : molecule.atoms) {
    writeCoordinate(text, atom.x);
    writeCoordinate(text, atom.y, atom.belowZero);
    print(text, "    0.0000 %-3s 0%3d%3d  0  0  0  0  0  0  0  0  0\n", elementName(atom.element).data(),
          atom.charge, atom.parity);
  }
  for (const Bond& bond : molecule.bonds) {
    print(text, "%3d%3d%3d  0  0  0  0\n", bond.from + 1, bond.to + 1, bond.order);
  }
  for (const PropertyLine& line : molecule.properties) {
    print(text, "M  %s%3d", line.kind == PropertyLine::Kind::kCharge ? "CHG" : "RAD",
          static_cast<int>(line.entries.size()));
    for (const auto& entry : line.entries) print(text, "%4d%4d", entry.atom + 1, entry.value);
    text += '\n';
  }
  text += kConnectionTableEnd;

  writeField(text, "NSC", std::to_string(molecule.number));
  if (!molecule.casNumber.empty()) writeField(text, "CAS_RN", molecule.casNumber);
  writeField(text, "SMILES", molecule.smiles);
  std::string hash;
  print(hash, "%016llx", static_cast<unsigned long long>(molecule.hash));
  writeField(text, "HASH", hash);
  text += kRecordEnd;
  return text;
}

std::optional<Molecule> readRecord(std::string_view record) {
  Molecule molecule;
  Reader reader(record);
  molecule.number = reader.toNumber(reader.line());
  reader.skip(16);
  molecule.minute = reader.number(2) * 60;
  molecule.minute += reader.number(2);
  reader.skip(24);
  molecule.serial = reader.toNumber(reader.line());
  molecule.comment = reader.line();

  const int atoms = reader.number(3);
  const int bonds = reader.number(3);
  reader.line();
  for (int i = 0; i < atoms && reader.ok(); ++i) {
    Atom atom;
    atom.x = reader.coordinate();
    atom.belowZero = reader.startsWith("   -0.0000");
    atom.y = reader.coordinate();
    reader.skip(11);
    const std::string_view name = reader.take(3);
    atom.element = findElement(name.substr(0, name.find(' ')));
    reader.skip(2);
    atom.charge = reader.number(3);
    atom.parity = reader.number(3);
    reader.line();
    molecule.atoms.push_back(atom);
  }
  for (int i = 0; i < bonds && reader.ok(); ++i) {
    Bond bond;
    bond.from = reader.number(3) - 1;
    bond.to = reader.number(3) - 1;
    bond.order = reader.number(3);
    reader.line();
    molecule.bonds.push_back(bond);
  }
  while (reader.startsWith("M  CHG") || reader.startsWith("M  RAD")) {
    PropertyLine line;
    line.kind = reader.startsWith("M  CHG") ? PropertyLine::Kind::kCharge : PropertyLine::Kind::kRadical;
    reader.skip(6);
    const int entries = reader.number(3);
    for (int i = 0; i < entries && reader.ok(); ++i) {
      const int atom = reader.number(4) - 1;
      line.entries.push_back({atom, reader.number(4)});
    }
    reader.line();
    molecule.properties.push_back(line);
  }
  reader.line();

  while (reader.ok() && reader.startsWith("> <")) {
    const std::string_view name = reader.line();
    const std::string_view value = reader.line();
    reader.line();
    if (name == "> <CAS_RN>") molecule.casNumber = value;
    if (name == "> <SMILES>") molecule.smiles = value;
    if (name == "> <HASH>") {
      const auto end = value.data() + value.size();
      if (std::from_chars(value.data(), end, molecule.hash, 16).ptr != end) return std::nullopt;
    }
  }

  const auto validAtom = [&](int i) { return i >= 0 && i < atoms; };
  const auto plainText = [](const std::string& text) {
    return std::ranges::all_of(text, [](char c) { return c > 0; });  // this leaves out 128 and up, too
  };
  const bool valid =
      reader.ok() && plainText(molecule.comment) && plainText(molecule.casNumber) &&
      plainText(molecule.smiles) &&
      std::ranges::all_of(molecule.atoms,
                          [](const Atom& a) {
                            return a.element > 0 && a.charge >= 0 && a.charge <= kMaxCharge &&
                                   a.parity >= 0 && a.parity <= kMaxParity;
                          }) &&
      std::ranges::all_of(molecule.bonds, [&](const Bond& b) {
        return validAtom(b.from) && validAtom(b.to) && b.from != b.to && b.order >= 1 && b.order <= 3;
      });
  // This also catches everything that was skipped above.
  if (!valid || writeRecord(molecule) != record) return std::nullopt;
  return molecule;
}

}  // namespace silpack::nci
