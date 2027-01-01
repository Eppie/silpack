#include "suite.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <stdexcept>
#include <string>
#include <string_view>

#include "core/codec.h"
#include "core/deflate/deflate.h"
#include "core/little_endian.h"
#include "files/mozilla/glyph_tables.h"
#include "files/mozilla/name_order.h"
#include "files/mozilla/palette_pixel_coder.h"
#include "files/mozilla/png.h"
#include "files/mr/noise_network.h"
#include "files/mr/scanner.h"
#include "files/mr/slice.h"
#include "files/nci/molecule.h"
#include "files/nci/structure_hash.h"
#include "files/osdb/test_table.h"
#include "files/reymont/pdf_frame.h"
#include "files/samba/zlib_stream.h"
#include "files/sao/star.h"
#include "symbols.h"

namespace tests {
namespace {

using silpack::Bytes;

bool glyphMetrics() {
  using namespace silpack::mozilla;
  constexpr std::size_t count = 96;
  Bytes original(16 + count * 72);
  silpack::writeLittleEndian(original, 0, 8, count);
  for (std::size_t i = 0; i < count; ++i) {
    const auto at = 16 + i * 72;
    silpack::writeLittleEndian(original, at, 8, 32 + i);
    silpack::writeLittleEndian(original, at + 8, 8, std::bit_cast<std::uint64_t>(72.0));
    silpack::writeLittleEndian(original, at + 40, 8, std::bit_cast<std::uint64_t>(-8.0));
  }
  auto packed = original;
  glyphs::pack(packed);
  if (packed.back() != 1 || packed.size() >= original.size()) return false;
  auto damaged = packed;
  glyphs::restore(packed);
  if (packed != original) return false;
  damaged[damaged.size() - 2] = 0xff;
  try {
    glyphs::restore(damaged);
    return false;
  } catch (const std::runtime_error&) {
  }
  silpack::writeLittleEndian(original, 24, 8, std::bit_cast<std::uint64_t>(0.5));
  packed = original;
  glyphs::pack(packed);
  if (packed.back()) return false;
  glyphs::restore(packed);
  return packed == original;
}

bool symbolSequences() {
  using namespace silpack;
  struct Predictor {
    BitProbability32 p1() const { return 1u << 31; }
    void update(int) {}
  } predictor;
  Bytes original;
  for (const auto* name : {"a__3Cat", "b__3Dog", "__vtbl_3Cat", "__vtbl_3Dog", "__T_3Cat", "__T_3Fox",
                           "__T_3Dog", ".rconst", "__vtbl_1X", "__T_9999"}) {
    for (; *name; ++name) original.push_back(static_cast<std::uint8_t>(*name));
    original.push_back(0);
  }
  const auto stream = encodeSymbols([&](SymbolCoder& coder) {
    mozilla::NameOrder order;
    for (auto byte : original) order.code(coder, predictor, byte);
  });
  ArithmeticDecoder arithmetic(stream);
  SymbolDecoder reader(arithmetic);
  mozilla::NameOrder order;
  for (auto byte : original)
    if (order.code(reader, predictor, 0) != byte) return false;
  arithmetic.finish();
  return true;
}

// Two formats recognize the same input. The first match determines the ID,
// and decoding uses that ID without calling the recognizers again.
bool formatDispatch() {
  using namespace silpack;
  constexpr auto accept = [](ByteView, ArithmeticEncoder&) { return true; };
  constexpr FileFormat first{accept, [](ArithmeticDecoder&, std::size_t n) { return Bytes(n, 1); }};
  constexpr FileFormat second{accept, [](ArithmeticDecoder&, std::size_t n) { return Bytes(n, 2); }};
  constexpr std::array formats{first, second};
  const Bytes input(128, 1);  // The original size needs multiple header bytes.
  auto packed = compress(input, formats);
  if (packed.empty() || (packed.front() & 15) != 1 || decompress(packed, formats) != input) return false;
  ++packed.front();
  if (decompress(packed, formats) != Bytes(input.size(), 2)) return false;
  ++packed.front();
  try {
    decompress(packed, formats);
    return false;
  } catch (const std::runtime_error&) {
    // Only two formats are registered.
  }
  std::array<FileFormat, 16> tooMany;
  tooMany.fill(first);
  try {
    compress(input, tooMany);
    return false;
  } catch (const std::invalid_argument&) {
    return true;
  }
}

// Delaying a noise forecast must give the same states as computing them for
// every pixel. Exercise both side borders, reuse of ring slots and new slices.
bool delayedNoise() {
  using namespace silpack::mr;
  constexpr std::size_t kWidth = 12;
  constexpr std::size_t kHeight = 25;
  Scanner scanner({}, kWidth, kHeight, 2);
  NoiseNetwork every({}, kWidth, 2, 0);
  NoiseNetwork some({}, kWidth, 2, 0);
  for (std::size_t s = 0; s < 2; ++s) {
    Slice image(kWidth, kHeight);
    for (std::size_t y = 0; y < kHeight; ++y) {
      for (std::size_t x = 0; x < kWidth; ++x) {
        const Origin origin = scanner.findOrigin(s, y, x);
        float* pixel = image.row(y) + x;
        every.visit(pixel, y, x, origin);
        some.visit(pixel, y, x, origin);
        const auto probabilities = every.expect();
        if ((x + y) % 13 == 0 || y + 1 == kHeight) {
          if (some.expect() != probabilities) return false;
        }
        *pixel = static_cast<float>((y * 17 + x * 11 + s * 23) % 32);
      }
    }
  }
  return true;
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

bool elementNames() {
  using namespace silpack::nci;
  for (int i = 0; i < kElements; ++i) {
    const auto name = elementName(i);
    if (name.data()[name.size()] != '\0' || findElement(name) != i) return false;
  }
  return findElement(std::string_view("H\0", 2)) == 0 && findElement("Hel") == 0;
}

/// Hashes of a chain, two molecules where many atoms look the same, and two ions.
bool structureHashes() {
  using namespace silpack::nci;
  struct Atom {
    int element;
    int hydrogens;
    int charge = 0;  // the file's code
  };
  const auto hashOf = [](std::initializer_list<Atom> atoms, silpack::Array<Bond> bonds) {
    Molecule molecule;
    molecule.bonds = std::move(bonds);
    for (const Atom& atom : atoms) molecule.atoms.push_back({.element = atom.element, .charge = atom.charge});
    int parent = 0;
    for (const Atom& atom : atoms) {
      for (int i = 0; i < atom.hydrogens; ++i) {
        molecule.bonds.push_back({parent, static_cast<int>(molecule.atoms.size()), 1});
        molecule.atoms.push_back({.element = kHydrogen});
      }
      ++parent;
    }
    return structureHash(molecule);
  };
  constexpr int kCarbon = 6, kOxygen = 8, kSodium = 11, kPlus = 3, kMinus = 5;
  const auto ether =
      hashOf({{kCarbon, 3}, {kCarbon, 2}, {kOxygen, 0}, {kCarbon, 2}, {kCarbon, 2}, {kOxygen, 1}},
             {{0, 1, 1}, {1, 2, 1}, {2, 3, 1}, {3, 4, 1}, {4, 5, 1}});
  const auto ethane = hashOf({{kCarbon, 3}, {kCarbon, 3}}, {{0, 1, 1}});
  const auto benzene =
      hashOf({{kCarbon, 1}, {kCarbon, 1}, {kCarbon, 1}, {kCarbon, 1}, {kCarbon, 1}, {kCarbon, 1}},
             {{0, 1, 2}, {1, 2, 1}, {2, 3, 2}, {3, 4, 1}, {4, 5, 2}, {5, 0, 1}});
  const auto acetate =
      hashOf({{kCarbon, 3}, {kCarbon, 0}, {kOxygen, 0}, {kOxygen, 0, kMinus}, {kSodium, 0, kPlus}},
             {{0, 1, 1}, {1, 2, 2}, {1, 3, 1}});
  return ether == 0xbd654be59f5902ac && ethane == 0x48f6c98bb4b46628 && benzene == 0x86c36efc0487888c &&
         acetate == 0x69445f47dab1815c;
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

Bytes disconnectedRecords() {
  using namespace silpack::nci;
  using Kind = PropertyLine::Kind;
  Molecule molecule;
  molecule.atoms = {{.element = 7, .x = 20000, .charge = 3},
                    {.element = kHydrogen, .x = 30000},
                    {.element = 8, .x = 50000, .charge = 4},
                    {.element = kHydrogen, .x = 60000}};
  molecule.bonds = {{0, 1, 1}, {2, 3, 1}};
  molecule.properties = {{Kind::kCharge, {{0, 1}}}, {Kind::kRadical, {{2, 2}}}};
  molecule.smiles = "N.O";
  std::string text = writeRecord(molecule);
  // An extra charge needs explicit storage. A bond between the parts
  // prevents coding them separately.
  molecule.properties.front().entries.push_back({2, -1});
  text += writeRecord(molecule);
  molecule.bonds.push_back({0, 2, 1});
  molecule.smiles = "NO";
  text += writeRecord(molecule);
  return Bytes(text.begin(), text.end());
}

// Exercise the first update of the pixel model and several later batches.
Bytes radiograph() {
  constexpr int width = 64;
  constexpr int height = 48;
  Bytes data = {0xD0, 0x01, 0x00, 0x10, 0, width, 0, height};
  data.resize(240);
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      const int value = (x * 59 + y * 7 + (x * y) % 19) & 4095;
      data.push_back(static_cast<std::uint8_t>(value));
      data.push_back(static_cast<std::uint8_t>(value >> 8));
    }
  }
  return data;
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
    // Both sides of the first bit, wraparound and the escape for unusual magnitudes.
    constexpr std::array<int, 8> magnitudes = {840, 850, 2120, 2130, 2540, 2550, -10, 753};
    star.magnitude = magnitudes[static_cast<std::size_t>(i) % magnitudes.size()];
    star.motionRa = {.value = 0, .isMinusZero = true};
    star.motionDec.value = 40 - i;
    writeStar(star, data);

    star.rightAscension += 517;
    star.declination = 31 + i;
    if (i % 2 == 0) star.spectrum = {'K', '0'};
    star.motionRa.isMinusZero = false;
    writeStar(star, data);
  }
  // The southern observations use precession. Include the zero-hour wrap.
  for (int i = 0; i <= 24; ++i) {
    Star star;
    star.rightAscension = 3600000 * i;
    star.declination = -52 * 360000 + i * 180000;
    star.motionRa.value = 150 - 13 * i;
    star.motionDec.value = 50 + 4 * i;
    writeStar(star, data);
  }
  return data;
}

bool deflateBlocks() {
  using namespace silpack::rfc1951;
  // Two fixed blocks. The second copies four bytes from distance one.
  Bytes blocks = {0x4A, 0x4C, 0x04, 0x0C, 0x04, 0x00};
  const Inflated expected{Bytes(6, 'a'), {2, 1}};
  const auto decoded = decodeBlocks(blocks);
  if (!decoded || decoded->contents != expected.contents || decoded->blockLengths != expected.blockLengths ||
      encodeBlocks(*decoded, false) != blocks)
    return false;
  // PNG's filtered strategy rejects this short match and emits six literals.
  const Bytes literals = {0x4B, 0x4C, 0x4C, 0x4C, 0x4C, 0x4C, 0x04, 0x00};
  if (encodeBlocks({expected.contents, {6}}, true) != literals) return false;
  blocks.push_back(0xFF);
  if (decodeBlocks(blocks) || decodePrefix(blocks) != expected.contents) return false;
  blocks.resize(blocks.size() - 2);
  if (decodeBlocks(blocks) || decodeBlocks(Bytes{0x07})) return false;

  // Stored bytes have no token count. Only the prefix reader accepts them.
  Bytes stored = {0x01, 1, 0, 0xFE, 0xFF, 'Z'};
  if (decodeBlocks(stored) || decodePrefix(stored) != Bytes{'Z'}) return false;
  stored[3] ^= 1;  // Bad one's complement of the length.
  return !decodePrefix(stored);
}

bool sambaZlib() {
  const Bytes plain(6, 'a');
  Bytes stream = {0x78, 0x9C, 0x4B, 0x4C, 0x04, 0x01, 0x00, 0x07, 0xFB, 0x02, 0x47};
  for (int level : {1, 6}) {
    stream[1] = level == 1 ? 0x01 : 0x9C;
    if (silpack::samba::encodeZlibStream(plain, level) != stream) return false;
    Bytes embedded = stream;
    embedded.push_back('!');
    const auto decoded = silpack::samba::decodeZlibPrefix(embedded);
    if (!decoded || decoded->content != plain || decoded->level != level || decoded->size != stream.size())
      return false;
  }
  stream.back() ^= 1;  // Bad Adler-32.
  if (silpack::samba::decodeZlibPrefix(stream)) return false;
  stream.pop_back();
  return !silpack::samba::decodeZlibPrefix(stream);
}

// A three-column grayscale image with one line of each PNG filter type.
// The surrounding fields need to survive even if the checksums are wrong.
bool pngFilters() {
  using namespace silpack;
  using namespace silpack::mozilla;
  const Bytes rows = {0, 2, 4, 6, 1, 1, 2, 3, 2, 9, 9, 9, 3, 10, 10, 10, 4, 7, 6, 5};
  const Bytes pixels = {0, 1, 2, 3, 4, 2, 4, 6, 1, 3, 6, 10, 12, 15, 15, 23, 29, 22, 29, 34};
  const auto block = rfc1951::encodeBlocks({rows, {rows.size()}}, true);
  Bytes file = {137, 'P', 'N', 'G', 13, 10, 26, 10};
  file.insert(file.end(), {0, 0, 0, 13, 'I', 'H', 'D', 'R'});
  file.insert(file.end(), {0, 0, 0, 3, 0, 0, 0, 5, 8, 0, 0, 0, 0, 9, 8, 7, 6});
  file.insert(file.end(), {0, 0, 0, static_cast<std::uint8_t>(block.size() + 6)});
  file.insert(file.end(), {'I', 'D', 'A', 'T', 120, 156});
  const auto start = file.size();
  file.insert(file.end(), block.begin(), block.end());
  file.insert(file.end(), {1, 2, 3, 4, 5, 6, 7, 8});
  auto expanded = expandPng(file);
  if (!expanded || !std::ranges::equal(ByteView(*expanded).subspan(start, pixels.size()), pixels))
    return false;
  expanded->push_back(123);
  ByteView rest = *expanded;
  if (restorePng(rest, file.size()) != file || rest.size() != 1 || rest[0] != 123) return false;
  file[28] = 1;  // interlaced
  return !expandPng(file);
}

// The original index must survive even if two palette entries have the
// same color. Each panel also copies some colors from the one to its left.
bool paletteRoundTrip() {
  using namespace silpack;
  using namespace silpack::mozilla;
  GifFrame frame{
      .width = 24,
      .height = 12,
      .palette = {0xFFFFFF, 0, 0x0077AA, 0xFFFFFF, 0x444444, GifFrame::kTransparent, 0x441122, 0x777777},
      .colorIndices = {}};
  for (std::size_t y = 0; y < frame.height; ++y)
    for (std::size_t x = 0; x < frame.width; ++x) {
      frame.colorIndices.push_back(static_cast<std::uint8_t>((x % 6 + y + x / 6) % 8));
    }
  const auto original = frame;
  const auto payload = encodeSymbols([&](SymbolCoder& writer) { PalettePixelCoder(writer).code(frame); });
  if (frame.colorIndices != original.colorIndices || frame.palette != original.palette) return false;
  frame.colorIndices.clear();
  decodeSymbols(payload, [&](SymbolCoder& reader) { PalettePixelCoder(reader).code(frame); });
  return frame.colorIndices == original.colorIndices && frame.palette == original.palette;
}

bool type1Frame() {
  using silpack::reymont::convertType1;
  const std::string header = "%!PS-AdobeFont-1.0\ncurrentfile eexec\n";
  const std::string program = std::string(4, '\0') + "/A 8 RD 1 RD abc ND\n/B 3 RD xyz ND\n";
  const auto font = "/Length1 " + std::to_string(header.size()) + "\n/Length2 " +
                    std::to_string(program.size()) + "\n/Length3 1\n=\n>>\nstream\n" + header + program +
                    "\n";
  const std::string truncated = font.substr(0, font.size() - 2);
  const std::string original = font + font + truncated;
  std::string frame = original;
  convertType1(frame, true);
  if (frame == original || frame.size() != original.size() || !frame.ends_with(truncated)) return false;
  convertType1(frame, false);
  if (frame != original) return false;

  // The end of a malformed outer header can coincide with a real font's
  // program. The inner transform must never change which header is accepted.
  const auto lengths = [](std::size_t n, std::size_t m) {
    return "/Length1 " + std::to_string(n) + "\n/Length2 " + std::to_string(m) +
           "\n/Length3 0\n=\n>>\nstream\n";
  };
  const std::string marker = "currentfile eexec\n";
  std::string inner = lengths(header.size(), marker.size()) + header + marker;
  convertType1(inner, true);
  const auto body = "%!PS-AdobeFont\n" + inner;
  const auto nested = lengths(body.size(), 0) + body;
  frame = nested;
  convertType1(frame, false);
  if (frame == nested) return false;
  convertType1(frame, true);
  return frame == nested;
}

}  // namespace

void testFormats(Suite& suite) {
  suite.check(glyphMetrics(), "Mozilla integer glyph metrics, fractional fallback and malformed sizes");
  suite.check(symbolSequences(), "Mozilla method and type order, mismatches and section boundaries");
  suite.check(formatDispatch(), "format priority, IDs and archive header limits");
  suite.check(deflateBlocks(), "DEFLATE block boundaries, filters and malformed streams");
  suite.check(type1Frame(), "Reymont embedded fonts, binary strings and short frames");
  suite.check(sambaZlib(), "Samba zlib levels, embedded streams and checksums");
  suite.check(pngFilters(), "PNG filters and original Deflate block");
  suite.check(paletteRoundTrip(), "duplicate colors in GIF palette");
  suite.check(scannerFade(), "MR scanner fade");
  suite.check(delayedNoise(), "MR delayed noise forecast");
  suite.check(elementNames(), "NCI element names and terminating zeros");
  suite.check(structureHashes(), "NCI structure hashes");
}

void roundTripFormats(Suite& suite) {
  // DICOM rows, columns, bits per pixel, then a partial row with an odd byte.
  const Bytes scan{40, 0, 16, 0, 2, 0, 0,  0, 32,  0,   40, 0, 17, 0, 2, 0, 0, 0, 32,  0,   40, 0,
                   0,  1, 2,  0, 0, 0, 16, 0, 224, 127, 16, 0, 5,  0, 0, 0, 0, 0, 255, 255, 13};
  suite.roundTrip("partial MR row with a trailing byte", scan);

  Bytes records = molecules(3, "CO");
  suite.roundTrip("molecules", records);
  suite.roundTrip("fragments and exceptional charge records", disconnectedRecords());
  suite.roundTrip("molecules with a registry number", molecules(3, "CO", "67-56-1"));
  suite.roundTrip("largest registry serial", molecules(3, "CO", "999999-99-4"));
  suite.roundTrip("molecules with a nonstandard check digit", molecules(3, "CO", "67-56-9"));
  records.pop_back();
  suite.roundTrip("molecules without the last newline", records);
  suite.roundTrip("molecules with too many hydrogens", molecules(9, "CO"));
  suite.roundTrip("molecules with a strange SMILES", molecules(3, "C\x80"));

  silpack::osdb::TableParameters parameters;
  std::iota(parameters.states.begin(), parameters.states.end(), 12345u);
  std::iota(parameters.addressLengths.begin(), parameters.addressLengths.end(), std::uint8_t{14});
  for (std::uint8_t& length : parameters.addressLengths)
    length = std::min<std::uint8_t>(length, silpack::osdb::kMaxAddress);
  const Bytes table = silpack::osdb::makeTable(parameters);
  suite.roundTrip("database table", table);
  suite.roundTrip("part of a database table", Bytes(table.begin(), table.begin() + 100001));
  suite.roundTrip("X-ray calibration across batches", radiograph());
  suite.roundTrip("close double stars with signed zero motions", closeStars());
}

}  // namespace tests
