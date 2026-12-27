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
#include "files/nci/molecule.h"
#include "files/osdb/test_table.h"
#include "files/sao/star.h"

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

/// An alcohol with the given number of hydrogens on its first atom, twice.
Bytes molecules(int hydrogens, const std::string& smiles, const std::string& registry = {}) {
  using namespace silpack::nci;
  Molecule molecule;
  molecule.atoms = {{.element = 6, .x = 20000}, {.element = 8, .x = 28660, .y = 5000}};
  molecule.bonds = {{0, 1, 1}};
  for (int i = 0; i < hydrogens; ++i) {
    molecule.atoms.push_back({.element = kHydrogen, .x = i * 1000, .y = -i});
    molecule.bonds.push_back({0, i + 2, 1});
  }
  molecule.smiles = smiles;
  molecule.casNumber = registry;
  molecule.comment = registry;
  molecule.hash = 123456;
  const std::string text = writeRecord(molecule) + writeRecord(molecule);
  return Bytes(text.begin(), text.end());
}

Bytes closeStars() {
  using namespace silpack::sao;
  Bytes data(kStarSize);
  data[24] = kStarSize;
  // Cross the equator in each pair and include more than one batch of motions.
  for (int i = 0; i < 80; ++i) {
    Star star;
    star.rightAscension = 100000 * i;
    star.declination = -43 - i;
    star.spectrum = {'F', '5'};
    star.magnitude = 750;
    star.motionRa = {.value = 0, .isMinusZero = true};
    star.motionDec.value = 40 - i;
    writeStar(star, data);

    star.rightAscension += 517;
    star.declination = 31 + i;
    if (i % 2 == 0) star.spectrum = {'K', '0'};
    star.motionRa.isMinusZero = false;
    writeStar(star, data);
  }
  return data;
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

    // More than 64 distinct words exercise both the individual and the grouped word codes.
    std::string paragraph = "I couldn't, said Emma. \"Why?\"\r\n";
    for (char a = 'a'; a <= 'z'; ++a) {
      for (char b = 'a'; b <= 'h'; ++b) {
        paragraph += a;
        paragraph += b;
        paragraph += ' ';
      }
    }
    paragraph += "\r\n";
    const std::string book = paragraph + paragraph;
    ok &= roundTrips("repeated paragraph", Bytes(book.begin(), book.end()));

    Bytes cut = molecules(3, "CO");
    cut.pop_back();
    ok &= roundTrips("molecules", molecules(3, "CO"));
    ok &= roundTrips("molecules with a registry number", molecules(3, "CO", "67-56-1"));
    ok &= roundTrips("molecules with a nonstandard check digit", molecules(3, "CO", "67-56-9"));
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
    ok &= roundTrips("close double stars with signed zero motions", closeStars());
  }
  for (int i = 1; i < argc; ++i) {
    std::ifstream file(argv[i], std::ios::binary);
    const Bytes contents(std::istreambuf_iterator<char>(file), {});
    if (contents.empty()) std::printf("FAIL  %s: missing, empty or a folder\n", argv[i]);
    ok &= !contents.empty() && roundTrips(argv[i], contents);
  }
  return ok ? 0 : 1;
}
