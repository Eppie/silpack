// Round-trips the files given as arguments, or a few small edge cases if there are none.

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <numeric>
#include <random>
#include <string>
#include <string_view>

#include "core/bytes.h"
#include "core/codec.h"
#include "core/model/byte_network.h"
#include "core/model/context_predictor.h"
#include "core/model/match_model.h"
#include "core/model/mixer_layer.h"
#include "files/all_formats.h"
#include "files/mozilla/picture_coder.h"
#include "files/mozilla/relocation_coder.h"
#include "files/mr/scanner.h"
#include "files/nci/molecule.h"
#include "files/osdb/test_table.h"
#include "files/sao/star.h"

namespace {

using silpack::Bytes;

bool roundTrips(const std::string& name, const Bytes& data) {
  using Clock = std::chrono::steady_clock;
  const auto formats = silpack::allFormats();
  const auto start = Clock::now();
  const Bytes packed = silpack::compress(data, formats);
  const auto middle = Clock::now();
  const Bytes unpacked = silpack::decompress(packed, formats);
  const auto end = Clock::now();
  const bool ok = unpacked == data;
  const std::chrono::duration<double> encode = middle - start;
  const std::chrono::duration<double> decode = end - middle;
  const auto rate = [&](double seconds) {
    return seconds > 0 ? static_cast<double>(data.size()) / seconds : 0;
  };
  std::printf("%s  %s: %zu -> %zu  encode %.3f s (%.0f B/s)  decode %.3f s (%.0f B/s)\n",
              ok ? "ok  " : "FAIL", name.c_str(), data.size(), packed.size(), encode.count(),
              rate(encode.count()), decode.count(), rate(decode.count()));
  return ok;
}

Bytes randomBytes(std::size_t size) {
  std::mt19937 generator(12345);
  Bytes data(size);
  for (auto& byte : data) byte = static_cast<std::uint8_t>(generator());
  return data;
}

bool sharedMatches() {
  using silpack::MatchModel;
  MatchModel first(5, 1), second(5, 1);
  std::array<MatchModel*, 2> streams{&first, &second};
  Bytes a, b;
  const auto add = [](MatchModel& model, Bytes& bytes, std::string_view text) {
    for (char c : text) {
      bytes.push_back(static_cast<std::uint8_t>(c));
      model.next(bytes);
    }
  };
  add(first, a, "prefix");
  add(second, b, "prefix");
  MatchModel::share(streams);
  add(first, a, "abcd");
  for (auto* stream : streams) stream->publish();
  add(first, a, "efghi");
  add(second, b, "abcde");
  if (second.expectedByte()) return false;  // first has not published the continuation
  for (auto* stream : streams) stream->publish();
  add(second, b, "f");
  if (second.expectedByte() != 'g') return false;
  add(second, b, "gh");
  if (second.expectedByte() != 'i') return false;
  add(second, b, "i");
  return !second.expectedByte();
}

bool sharedCounters() {
  using silpack::ContextPredictor;
  ContextPredictor first(false, 10), second(false, 10);
  auto common = ContextPredictor::sharedTable(12);
  first.share(common);
  second.share(common);
  const auto begin = [](ContextPredictor& model, std::uint64_t key) {
    model.setContext(key);
    model.beginByte();
  };
  const auto finish = [](ContextPredictor& model, std::uint8_t byte) {
    std::uint32_t partial = 1;
    float chances[ContextPredictor::kInputs];
    for (int shift = 7; shift >= 0; --shift) {
      const auto bit = (byte >> shift) & 1;
      model.predict(partial, chances);
      model.update(bit);
      partial = partial * 2 + static_cast<std::uint32_t>(bit);
    }
    model.endByte(byte);
  };
  begin(first, 17);
  finish(first, 'a');
  begin(first, 21);
  begin(second, 42);
  // A block ends after the predictor has already started the first byte of the next one.
  first.publish();
  second.publish();
  finish(first, 'b');
  finish(second, 'c');
  begin(second, 17);
  if (!second.seenBefore()) return false;
  finish(second, 'a');
  begin(first, 42);
  if (first.seenBefore()) return false;
  first.publish();
  second.publish();
  begin(second, 21);
  return second.seenBefore();
}

// Each possible byte starts a separate context. Publish the counters after one
// observation and after several, including when the upper nibble folds case.
bool packedCounters() {
  using silpack::ContextPredictor;
  for (bool fold : {false, true}) {
    const auto common = ContextPredictor::sharedTable(16, 4);
    ContextPredictor reference(fold, 16, 4);
    for (int pass = 0; pass < 4; ++pass) {
      ContextPredictor worker(fold, 16, 4);
      worker.share(common);
      for (std::uint32_t key = 0; key < 256; ++key) {
        const auto byte = static_cast<std::uint8_t>(key ^ (pass == 2 ? 32u : 0u));
        for (auto* model : {&reference, &worker}) {
          model->setContext(key);
          model->beginByte();
        }
        std::uint32_t partial = 1;
        for (int bit = 7; bit >= 0; --bit) {
          float a[ContextPredictor::kInputs], b[ContextPredictor::kInputs];
          // The counter and its trust are shared. The learned calibration of
          // the other three probabilities is local to each worker.
          if (reference.predict(partial, a) != worker.predict(partial, b) || a[0] != b[0]) return false;
          int value = (byte >> bit) & 1;
          reference.update(value);
          worker.update(value);
          partial = partial * 2 + static_cast<std::uint32_t>(value);
        }
        reference.endByte(byte);
        worker.endByte(byte);
      }
      worker.setContext(std::nullopt);
      worker.beginByte();
      worker.publish();
    }
  }
  return true;
}

// Exercise both sets trained by several participants and sets used by just
// one. Publishing slices in reverse order must reproduce a serial merge.
bool sharedMixers() {
  using silpack::Aspect;
  using silpack::MixerLayer;
  std::size_t set = 0;
  const std::vector<Aspect> aspects{{"test", 23, [&] { return set; }, Aspect::Detail::kNone}};
  const auto make = [&] { return MixerLayer(aspects, 16, 0.02f); };
  auto a = make(), b = make(), c = make(), d = make(), e = make(), f = make();
  std::array<MixerLayer*, 3> serial{&a, &b, &c}, split{&d, &e, &f};
  MixerLayer::share(serial);
  MixerLayer::share(split);
  std::array<float, 16> inputs{};
  inputs.fill(0.2f);
  const silpack::BitPosition at{};
  for (std::size_t step = 0; step < 10; ++step) {
    for (set = 0; set < 23; ++set) {
      for (std::size_t i = 0; i <= set % 3; ++i) {
        const auto participant = (i + step) % 3;
        for (auto* layer : {serial[participant], split[participant]}) {
          layer->beginByte();
          layer->mix(inputs, at);
          layer->update(inputs, static_cast<int>((step + i) % 2), 0.003f);
        }
      }
    }
    for (auto* layer : serial) layer->publish(0, 1);
    for (std::size_t i = 4; i > 0; --i)
      for (auto* layer : split) layer->publish(i - 1, 4);
    for (set = 0; set < 23; ++set) {
      a.beginByte();
      const float expected = a.mix(inputs, at)[0];
      for (auto* layer : {&b, &c, &d, &e, &f}) {
        layer->beginByte();
        if (layer->mix(inputs, at)[0] != expected) return false;
      }
    }
  }
  return true;
}

bool sharedWeights() {
  using silpack::ByteNetwork;
  using silpack::SequenceNetwork;
  const SequenceNetwork::Options options{.tokens = 3, .cells = 16, .horizon = 4};
  ByteNetwork a(options), b(options), c(options), d(options);
  std::array<SequenceNetwork*, 2> serial{&a.network(), &b.network()};
  std::array<SequenceNetwork*, 2> split{&c.network(), &d.network()};
  for (std::uint8_t i = 0; i < 32; ++i) {
    a.next(i);
    b.next(31 - i);
    c.next(i);
    d.next(31 - i);
    if (!std::ranges::equal(a.chances(), c.chances()) || !std::ranges::equal(b.chances(), d.chances()))
      return false;
    if (i % 7 == 6) {
      SequenceNetwork::synchronize(serial);
      // Reversing the slices must give the same predictions as a single pass.
      for (std::size_t j = 3; j > 0; --j) SequenceNetwork::synchronize(split, j - 1, 3);
      // For later blocks, an input row is shared only by streams that trained it.
      if (i == 6) {
        for (auto* network : serial) network->prepareSharing();
        for (auto* network : split) network->prepareSharing();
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

// The guessed input to the linker's sort and the exact one differ only
// inside groups of records that refer to the same symbol.
bool linkerOrder() {
  using namespace silpack;
  using namespace silpack::mozilla;
  std::vector<Relocation> sorted;
  for (std::uint32_t i = 0; i < 521; ++i) {
    const auto place = (i * 73u) % 521u;
    sorted.push_back({.place = 8 * place, .symbol = i % 2, .section = 1, .value = i});
  }
  sortLikeLinker(sorted);
  const auto guess = findLinkOrder(sorted);
  Bytes payload;
  ArithmeticEncoder encoder(payload);
  SymbolEncoder writer(encoder);
  auto corrected = guess.records;
  RelocationCoder(writer).codeOrder(corrected, guess.positions);
  encoder.finish();

  ArithmeticDecoder decoder(payload);
  SymbolDecoder reader(decoder);
  auto restored = guess.records;
  RelocationCoder(reader).codeOrder(restored, {});
  sortLikeLinker(restored);
  return std::ranges::equal(sorted, restored, [](const auto& a, const auto& b) {
    return a.symbol == b.symbol && a.place == b.place && a.value == b.value;
  });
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
      .pixels = {}};
  for (std::size_t y = 0; y < frame.height; ++y)
    for (std::size_t x = 0; x < frame.width; ++x) {
      frame.pixels.push_back(static_cast<std::uint8_t>((x % 6 + y + x / 6) % 8));
    }
  const auto original = frame;
  Bytes payload;
  ArithmeticEncoder encoder(payload);
  SymbolEncoder symbols(encoder);
  PictureCoder(symbols).code(frame);
  encoder.finish();
  if (frame.pixels != original.pixels || frame.palette != original.palette) return false;
  frame.pixels.clear();
  ArithmeticDecoder decoder(payload);
  SymbolDecoder reader(decoder);
  PictureCoder(reader).code(frame);
  return frame.pixels == original.pixels && frame.palette == original.palette;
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
    const auto check = [&](bool passed, const char* name) {
      std::printf("%s  %s\n", passed ? "ok  " : "FAIL", name);
      ok &= passed;
    };
    check(sharedMatches(), "matches across block boundaries");
    check(sharedCounters(), "shared counters with a pending byte");
    check(packedCounters(), "compact upper and lower nibble histories");
    check(sharedMixers(), "shared mixer weights in different worker orders");
    check(sharedWeights(), "weight averaging in different worker orders");

    const bool order = linkerOrder();
    const bool colors = paletteRoundTrip();
    std::printf("%s  linker order with repeated symbols\n", order ? "ok  " : "FAIL");
    std::printf("%s  duplicate colors in GIF palette\n", colors ? "ok  " : "FAIL");
    ok &= order && colors;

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

    const bool fade = scannerFade();
    std::printf("%s  MR scanner fade\n", fade ? "ok  " : "FAIL");
    ok &= fade;

    Bytes cut = molecules(3, "CO");
    cut.pop_back();
    ok &= roundTrips("molecules", molecules(3, "CO"));
    ok &= roundTrips("fragments and exceptional charge records", disconnectedRecords());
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
