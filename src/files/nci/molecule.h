#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace silpack::nci {

struct Atom {
  int element = 0;  // see elementName()
  int x = 0;        // in units of 0.0001
  int y = 0;
  bool belowZero = false;  // y is 0 only after rounding, and gets written as -0.0000
  int charge = 0;          // the file's own code: 0 for none, 3 for +1, 5 for -1, 4 for a radical...
  int parity = 0;          // which way around the neighbors are: 0 if that does not matter

  bool operator==(const Atom&) const = default;
};

struct Bond {
  int from = 0;  // positions in Molecule::atoms
  int to = 0;
  int order = 1;  // 1, 2 or 3

  bool operator==(const Bond&) const = default;
};

// A line such as "M  CHG  2   5   1   9  -1", which gives atoms their charge.
struct PropertyLine {
  enum class Kind { kCharge, kRadical };
  struct Entry {
    int atom = 0;
    int value = 0;
    bool operator==(const Entry&) const = default;
  };

  Kind kind = Kind::kCharge;
  std::vector<Entry> entries;

  bool operator==(const PropertyLine&) const = default;
};

// One record of the file: a molecule, how to draw it, and its entries in some catalogs.
struct Molecule {
  int number = 0;         // the NSC number
  int minute = 0;         // when the record was made, in minutes of the day
  int serial = 0;         // another catalog number
  std::string comment;    // the third line: " " or a CAS number
  std::string casNumber;  // empty if there is none
  std::vector<Atom> atoms;
  std::vector<Bond> bonds;
  std::vector<PropertyLine> properties;
  std::string smiles;  // the molecule once more, written as one line of text
  std::uint64_t hash = 0;
};

/// The chemical symbols, in order of atomic number: 1 is H.
std::string_view elementName(int element);
/// 0 if there is no such element.
int findElement(std::string_view name);
inline constexpr int kElements = 104;
inline constexpr int kHydrogen = 1;

/// The text of a record, including the line that ends it.
std::string writeRecord(const Molecule& molecule);

/// Inverse of writeRecord(). Returns nothing if `record` is anything other than what
/// writeRecord() would produce, or has values beyond the limits below or text that is not ASCII.
std::optional<Molecule> readRecord(std::string_view record);

inline constexpr int kMaxCharge = 7;
inline constexpr int kMaxParity = 3;

inline constexpr std::string_view kRecordEnd = "$$$$\n";

}  // namespace silpack::nci
