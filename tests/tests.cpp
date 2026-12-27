// Round-trips the files given as arguments, or a few small edge cases if there are none.

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <numeric>
#include <random>
#include <string>

#include "core/bytes.h"
#include "core/codec.h"
#include "files/all_formats.h"
#include "files/mr/scanner.h"
#include "files/nci/molecule.h"
#include "files/osdb/test_table.h"

namespace {

using silpack::Bytes;

bool roundTrips(const std::string& name, const Bytes& data) {
  const Bytes packed = silpack::compress(data, silpack::allFormats());
  const bool ok = silpack::decompress(packed, silpack::allFormats()) == data;
  std::printf("%s  %s: %zu -> %zu\n", ok ? "ok  " : "FAIL", name.c_str(), data.size(), packed.size());
  return ok;
}

Bytes randomBytes(std::size_t size) {
  std::mt19937 generator(12345);
  Bytes data(size);
  for (auto& byte : data) byte = static_cast<std::uint8_t>(generator());
  return data;
}

bool scannerFade() {
  using silpack::mr::Scanner;
  // Both factors in the fade must be valid even when a row is far from one edge.
  float previous = 0;
  for (std::size_t row = 0; row < Scanner::kSide / 2; ++row) {
    const float strength = Scanner::strengthOfRow(row);
    if (!(strength >= previous && strength <= 1.0f)) return false;
    if (strength != Scanner::strengthOfRow(Scanner::kSide - 1 - row)) return false;
    if (row >= Scanner::kSide / 8 && strength < 0.99f) return false;
    previous = strength;
  }
  return Scanner::strengthOfRow(0) < 0.5f;
}

/// An alcohol with the given number of hydrogens on its first atom, twice.
Bytes molecules(int hydrogens, const std::string& smiles) {
  using namespace silpack::nci;
  Molecule molecule;
  molecule.atoms = {{.element = 6, .x = 20000}, {.element = 8, .x = 28660, .y = 5000}};
  molecule.bonds = {{0, 1, 1}};
  for (int i = 0; i < hydrogens; ++i) {
    molecule.atoms.push_back({.element = kHydrogen, .x = i * 1000, .y = -i});
    molecule.bonds.push_back({0, i + 2, 1});
  }
  molecule.smiles = smiles;
  const std::string text = writeRecord(molecule) + writeRecord(molecule);
  return Bytes(text.begin(), text.end());
}

}  // namespace

int main(int argc, char** argv) {
  bool ok = true;
  if (argc == 1) {
    ok &= roundTrips("empty", {});
    ok &= roundTrips("one byte", {'<'});
    ok &= roundTrips("all zeros", Bytes(100000, 0x00));
    ok &= roundTrips("all ones", Bytes(100000, 0xFF));
    ok &= roundTrips("random", randomBytes(100000));

    const bool fade = scannerFade();
    std::printf("%s  MR scanner fade\n", fade ? "ok  " : "FAIL");
    ok &= fade;

    Bytes cut = molecules(3, "CO");
    cut.pop_back();
    ok &= roundTrips("molecules", molecules(3, "CO"));
    ok &= roundTrips("molecules without the last newline", cut);
    ok &= roundTrips("molecules with too many hydrogens", molecules(9, "CO"));
    ok &= roundTrips("molecules with a strange SMILES", molecules(3, "C\x80"));

    silpack::osdb::Recipe recipe;
    std::iota(recipe.states.begin(), recipe.states.end(), 12345u);
    std::iota(recipe.addressLengths.begin(), recipe.addressLengths.end(), std::uint8_t{14});
    for (std::uint8_t& length : recipe.addressLengths) length = std::min<std::uint8_t>(length, 80);
    const Bytes table = silpack::osdb::makeTable(recipe);
    ok &= roundTrips("database table", table);
    ok &= roundTrips("part of a database table", Bytes(table.begin(), table.begin() + 100001));
  }
  for (int i = 1; i < argc; ++i) {
    std::ifstream file(argv[i], std::ios::binary);
    const Bytes contents(std::istreambuf_iterator<char>(file), {});
    if (contents.empty()) std::printf("FAIL  %s: missing, empty or a folder\n", argv[i]);
    ok &= !contents.empty() && roundTrips(argv[i], contents);
  }
  return ok ? 0 : 1;
}
