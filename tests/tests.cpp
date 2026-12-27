// Round-trips the files given as arguments, or a few small edge cases if there are none.

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <numeric>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/bytes.h"
#include "core/codec.h"
#include "core/hash.h"
#include "core/input/tar.h"
#include "core/model/byte_network.h"
#include "core/model/context_predictor.h"
#include "core/model/match_model.h"
#include "core/model/mixer_layer.h"
#include "core/model/review_network.h"
#include "core/model/sequence_network.h"
#include "core/symbols/blended_symbol_model.h"
#include "core/symbols/symbol_coder.h"
#include "core/symbols/value_history.h"
#include "files/all_formats.h"
#include "files/dickens/word_classes.h"
#include "files/dickens/word_codes.h"
#include "files/mozilla/alpha.h"
#include "files/mozilla/code_coder.h"
#include "files/mozilla/deflate.h"
#include "files/mozilla/object_coder.h"
#include "files/mozilla/picture_coder.h"
#include "files/mozilla/png.h"
#include "files/mozilla/relocation_coder.h"
#include "files/mozilla/text_model.h"
#include "files/mr/noise_network.h"
#include "files/mr/scanner.h"
#include "files/mr/slice.h"
#include "files/nci/molecule.h"
#include "files/ooffice/code_state.h"
#include "files/ooffice/forward_branches.h"
#include "files/ooffice/import_ordinals.h"
#include "files/ooffice/jump_labels.h"
#include "files/osdb/test_table.h"
#include "files/samba/header_list.h"
#include "files/samba/package.h"
#include "files/samba/pdf_page.h"
#include "files/samba/scope_forecast.h"
#include "files/samba/token_match.h"
#include "files/samba/word_memory.h"
#include "files/sao/star.h"

namespace {

using silpack::Bytes;

bool forwardBranches() {
  using namespace silpack::ooffice;
  using Kind = CodeListing::Item::Kind;
  CodeListing listing;
  for (auto pos : {2u, 5u, 7u, 12u, 15u}) {
    auto& item = listing.items.emplace_back();
    item.instruction.position = pos;
  }
  const auto count = [&](std::uint32_t start, std::uint32_t target) {
    return ForwardBranches::instructionCount(listing, start, target);
  };
  constexpr auto literal = ForwardBranches::kByteDistance;
  if (count(2, 12) != 3 || count(7, 12) != 1 || count(2, 11) != literal || count(4, 12) != literal ||
      count(2, 16) != literal)
    return false;
  for (auto kind : {Kind::kTable, Kind::kPadding}) {
    listing.items[2].kind = kind;
    if (count(2, 7) != literal || count(2, 12) != literal) return false;
  }

  // Two short jumps share a target. A four-byte offset points farther ahead.
  // The high bytes must be overwritten even where they are zero.
  ForwardBranches jumps;
  Bytes image(288, 0xFF);
  jumps.remember(100, 13, 4);
  jumps.remember(3, 2, 1);
  jumps.remember(3, 7, 1);
  jumps.resolve(2, 7, image);
  if (image != Bytes(288, 0xFF)) return false;
  jumps.resolve(3, 12, image);
  if (image[1] != 10 || image[6] != 5 || image[9] != 0xFF) return false;
  jumps.resolve(100, 280, image);
  return image[9] == 11 && image[10] == 1 && image[11] == 0 && image[12] == 0 && image[8] == 0xFF &&
         image[13] == 0xFF;
}

bool importOrdinals() {
  using namespace silpack;
  // Include both ends of the ordinal range and a repeat before and after a DLL boundary.
  constexpr std::array<std::uint32_t, 10> entries = {0x80000000u, 0x80000001u, 0x8000FFFFu, 0x80000001u, 0,
                                                     0x80000001u, 0xABCDEu,    0x80010000u, 0,           0};
  Bytes payload;
  ArithmeticEncoder encoder(payload);
  SymbolEncoder writer(encoder);
  ooffice::ImportOrdinals encode;
  for (const auto entry : entries) {
    const auto value = encode.code(writer, entry);
    if (value.has_value() != ((entry >> 16) == 0x8000) || (value && *value != entry)) return false;
  }
  encoder.finish();
  ArithmeticDecoder decoder(payload);
  SymbolDecoder reader(decoder);
  ooffice::ImportOrdinals decode;
  for (const auto entry : entries) {
    const auto value = decode.code(reader, 0);
    if (value.has_value() != ((entry >> 16) == 0x8000) || (value && *value != entry)) return false;
  }
  return true;
}

bool backwardBranches() {
  silpack::ooffice::CodeState state;
  state.enterFunction(100);
  for (auto pos : {100u, 104u, 106u, 113u}) {
    state.beginInstruction(pos);
    state.history.add(state.current);
  }
  state.beginInstruction(120);
  std::uint32_t steps = 1;
  for (auto target : {120u, 113u, 106u, 104u, 100u}) {
    if (state.stepsBack(target) != steps || state.previousTarget(steps) != target) return false;
    ++steps;
  }
  if (state.stepsBack(108) != 0 || state.stepsBack(130) != 0) return false;
  state.enterFunction(128);
  state.beginInstruction(128);
  return state.stepsBack(113) == 0 && state.stepsBack(128) == 1;
}

bool forwardLabels() {
  using namespace silpack::ooffice;
  Machine machine;
  CodeInstruction branch;
  branch.form = 72;
  JumpLabels labels;
  labels.advance(30, 100);
  const auto target = labels.nextInstruction() + 2;
  labels.add(target, machine, branch, 30);
  labels.add(110, machine, branch, 30);
  labels.advance(31, 102);
  if (labels.distance(102) != 2 || labels.branch() != branch.form) return false;
  labels.add(target, machine, branch, 31);
  labels.advance(32, 105);
  if (labels.distance(105) != 1 || labels.at(105)) return false;
  labels.advance(33, 110);
  const auto* merged = labels.at(110);
  return merged && merged->references == 3 && labels.size() == 1;
}

bool dickensWords() {
  using namespace silpack::dickens;
  // One common word, two words to classify, a double occurrence, and a single one.
  const auto groups = classifyWords({0, 1, 2, 3, 4, 0, 1, 2, 3, 0, 1, 2, 0}, 5, 4, 1);
  if (groups[0] != 4 || groups[1] >= 2 || groups[2] >= 2 || groups[3] != 2 || groups[4] != 3) return false;
  // In this sequence words 1 and 3 have identical predecessors. The
  // other two form the second pair. Both pairs should share a prefix.
  const auto paired = classifyWords({0, 1, 2, 3, 0, 3, 2, 1, 0, 1, 2, 3, 0, 3, 2, 1}, 4, 4, 4);
  if ((paired[1] ^ paired[3]) != 1 || (paired[0] ^ paired[2]) != 1) return false;
  // More recurring words than can have codes of their own.
  Bytes text;
  for (int pass = 0; pass < 3; ++pass) {
    for (int i = 0; i < 100; ++i) {
      text.push_back(pass == 1 ? 'A' : 'a');
      text.push_back(static_cast<std::uint8_t>('a' + i / 26));
      text.push_back(static_cast<std::uint8_t>('a' + i % 26));
      text.push_back(' ');
    }
  }
  const std::string suffix = "Unusual words, aab  Aab! Aac's Faraway.\n\"Faraway,\" said Aab.";
  text.insert(text.end(), suffix.begin(), suffix.end());
  text.insert(text.end(), {kCapital, kEscape, kCodeStart, 0xFF});
  const auto coded = encodeWords(text);
  return std::find(coded.begin(), coded.end(), kCodeStart + kLiteralClass) != coded.end() &&
         decodeWords(coded) == text;
}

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

// Extending a window by steps with no loss leaves its gradients unchanged.
// The extension shifts the boundaries between batches when going backward.
bool partialGradientBatch() {
  using silpack::SequenceNetwork;
  SequenceNetwork a({.tokens = 16, .cells = 32, .horizon = 11});
  SequenceNetwork b({.tokens = 16, .cells = 32, .horizon = 16});
  const auto outA = a.addOutput(7), outB = b.addOutput(7);
  constexpr std::array<std::uint32_t, 3> items = {0, 1, 3};
  for (std::uint32_t pass = 0; pass < 5; ++pass) {
    for (std::uint32_t i = 0; i < 11; ++i) {
      const std::array<std::uint32_t, 2> tokens = {i, (i + pass) % 16};
      a.advance(tokens);
      b.advance(tokens);
      if (!std::ranges::equal(a.forecast(outA), b.forecast(outB))) return false;
      a.learn(i % 7);
      b.learn(i % 7);
      if (!std::ranges::equal(a.forecastAmong(items), b.forecastAmong(items))) return false;
      a.learnAmong(i % 3);
      b.learnAmong(i % 3);
    }
    for (int i = 0; i < 5; ++i) b.advance({});
    std::vector<float> emptyA, emptyB;
    a.exchangeState(emptyA);
    b.exchangeState(emptyB);
  }
  return true;
}

// With zero passes the wrapper must forecast exactly like the original
// network. With replay enabled two independent runs must still agree.
bool replay() {
  const silpack::SequenceNetwork::Options options{.tokens = 256, .cells = 16, .horizon = 8};
  silpack::SequenceNetwork plain(options);
  const auto output = plain.addOutput(256);
  plain.forecast(output);
  silpack::ReviewNetwork<2> once(options, 0), a(options, 2), b(options, 2);
  // Keep one model on the current stream after two training windows.
  silpack::ReviewNetwork<2> limited(options, 2, 16), noReview(options, 2, 0);
  bool changed = false;
  bool diverged = false;
  for (std::uint8_t i = 0; i < 64; ++i) {
    const std::array<std::uint32_t, 2> tokens = {i, 255u - i};
    const auto inputs = std::span(tokens).first(1 + (i & 1u));
    plain.learn(i);
    plain.advance(inputs);
    const auto expected = plain.forecast(output);
    for (auto* network : {&once, &a, &b, &limited, &noReview}) {
      network->learn(i);
      network->advance(inputs);
    }
    if (!std::ranges::equal(once.chances(), expected) || !std::ranges::equal(a.chances(), b.chances()))
      return false;
    if (!std::ranges::equal(noReview.chances(), expected)) return false;
    const bool differs = !std::ranges::equal(a.chances(), limited.chances());
    if (i < 24 && differs) return false;
    diverged |= differs;
    changed |= !std::ranges::equal(a.chances(), expected);
  }
  return changed && diverged;
}

// Each alphabet takes a different number of bits. Exercise the last symbol
// and all its prefixes, as well as replacement of a context's older values.
bool fieldHistory() {
  using silpack::ValueHistory;
  constexpr std::array<std::uint64_t, 4> clues = {13, 67, 91, 127};
  for (const int bits : {1, 3, 5, 8}) {
    const std::uint32_t count = 1u << bits;
    const std::vector<float> forecast(count, 1.0f / static_cast<float>(count));
    ValueHistory history;
    float inputs[2]{};
    for (unsigned i = 0; i < 300; ++i) {
      history.begin(clues, forecast);
      const auto value = i < 80 ? i % count : count - 1;
      std::uint32_t prefix = 1;
      for (int left = bits; left > 0; --left) {
        history.predict(inputs, prefix, left);
        if (!(inputs[1] >= -1 && inputs[1] <= 1)) return false;
        if (i == 299 && !(inputs[1] > 0)) return false;
        prefix = 2 * prefix + ((value >> (left - 1)) & 1);
      }
      history.update(value);
    }
  }
  return true;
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
        const auto chances = every.expect();
        if ((x + y) % 13 == 0 || y + 1 == kHeight) {
          if (some.expect() != chances) return false;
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

// A recurring instruction feature determines a field that the generic
// contexts and a biased forecast cannot reliably distinguish.
bool fieldCorrections() {
  using namespace silpack;
  const auto code = [](SymbolCoder& coder, bool correct, bool reading) {
    BlendedSymbolModel model({.bits = 3,
                              .contexts = 1,
                              .aspects = {2},
                              .tableBits = 10,
                              .forecasts = 2,
                              .correctForecast = correct});
    std::mt19937 keys(12345);
    const std::array<float, 8> biased = {0.3f, 0.1f, 0.1f, 0.1f, 0.1f, 0.1f, 0.1f, 0.1f};
    const std::array<std::span<const float>, 2> forecasts = {biased, std::span<const float>{}};
    for (std::size_t i = 0; i < 4096; ++i) {
      const std::array<std::optional<std::uint64_t>, 1> contexts = {i % 5};
      const std::array<std::size_t, 1> aspects = {i % 2};
      const std::array<std::uint64_t, 1> clues = {keys() % 64};
      const auto value = static_cast<std::uint32_t>((clues[0] * 17 + 5) % 8);
      model.begin(contexts, {}, aspects, forecasts, clues);
      if (coder.codeWith(model, reading ? 0 : value) != value) return false;
    }
    return true;
  };
  const auto write = [&](bool correct) {
    Bytes payload;
    ArithmeticEncoder encoder(payload);
    SymbolEncoder writer(encoder);
    code(writer, correct, false);
    encoder.finish();
    return payload;
  };
  const Bytes corrected = write(true);
  ArithmeticDecoder decoder(corrected);
  SymbolDecoder reader(decoder);
  return code(reader, true, true) && corrected.size() < write(false).size();
}

// Mix register-dependent memory accesses, spills and a conditional branch.
// The decoder learns each memory base before the register that holds the data.
bool alphaRegisters() {
  using namespace silpack;
  using namespace silpack::mozilla;
  using std::uint32_t;
  CodeSection input;
  input.address = 0x10000;
  const auto memory = [&](uint32_t opcode, uint32_t data, uint32_t base, uint32_t displacement) {
    input.words.push_back(opcode << 26 | data << 21 | base << 16 | (displacement & 0xFFFF));
  };
  for (uint32_t i = 0; i < 32; ++i) {
    if (i % 8 == 0) input.procedures.push_back(input.address + 4 * input.words.size());
    const uint32_t r = 1 + i % 6, offset = 8 * (i % 8);
    memory(kLoadQuad, r, kFirstArgument, offset);
    memory(kLoadLong, r + 1, r, offset - 16);
    input.words.push_back(kFirstInteger << 26 | r << 21 | (r + 1) << 16 | (r + 2));
    memory(kStoreQuad, r + 2, kStack, offset);
    input.words.push_back(0x39u << 26 | (r + 2) << 21 | 1);  // branch if zero
    memory(kLoadAddress, r, r, 8);
    memory(kLoadQuad, r + 1, kStack, offset);
    memory(kStoreLong, r + 1, r, 4);
  }
  // An incoming argument, a direct dependency and a register save/restore
  // separated by a call. A new procedure must clear the inferred roles.
  input.procedures.push_back(input.address + 4 * input.words.size());
  memory(kStoreQuad, kReturn, kStack, 0);
  memory(kLoadQuad, 8, kFirstArgument, 16);
  memory(kLoadQuad, 2, 8, 8);
  input.words.push_back(kJump << 26 | kReturn << 21 | kProcedure << 16 | kCall << 14);
  memory(kLoadQuad, kReturn, kStack, 0);
  {
    RegisterForecast registers;
    for (auto i = input.words.size() - 5; i < input.words.size() - 2; ++i) registers.observe(input.words[i]);
    const auto& r = registers.roles();
    if (r.unrestored() != (1u << kReturn) || r.inputs != 1 || r.pending != (1u << 2)) return false;
    registers.observe(input.words[input.words.size() - 2]);
    if (!r.called || r.pending != 1 || r.branchAge != 0) return false;
    registers.observe(input.words.back());
    if (r.unrestored() != 0 || r.branchAge != 1) return false;
    registers.reset();
    if (r.saved || r.inputs || r.pending || r.called || r.recent(4)) return false;
  }
  CodeSection original = input;
  Bytes payload;
  ArithmeticEncoder encoder(payload);
  SymbolEncoder writer(encoder);
  CodeCoder(writer).code(input);
  encoder.finish();
  CodeSection decoded;
  decoded.address = original.address;
  decoded.words.resize(original.words.size());
  ArithmeticDecoder decoder(payload);
  SymbolDecoder reader(decoder);
  CodeCoder(reader).code(decoded);
  return decoded.words == original.words && decoded.procedures == original.procedures;
}

// A frame descriptor and one with extra bits the prologue cannot predict.
// Relative addresses are negative so the decoder must sign-extend both.
bool alphaFrames() {
  using namespace silpack::mozilla;
  using std::uint32_t;
  File file;
  auto& bytes = file.contents;
  constexpr auto code = ObjectLayout::kFixedHeaderSize + 3 * ObjectLayout::kSectionHeaderSize;
  constexpr auto data = code + 16;
  constexpr auto table = data + 24;
  bytes.resize(table + 24);
  writeNumber(bytes, 2, 2, 3);
  const auto section = [&](std::size_t n, std::string_view name, std::size_t start, std::size_t count) {
    const auto header = ObjectLayout::kFixedHeaderSize + n * ObjectLayout::kSectionHeaderSize;
    std::ranges::copy(name, bytes.data() + header);
    writeNumber(bytes, header + 16, 8, start);
    writeNumber(bytes, header + 24, 8, count);
    writeNumber(bytes, header + 32, 8, start);
  };
  section(0, ".text", code, 16);
  section(1, ".xdata", data, 24);
  section(2, ".pdata", table, 24);
  const auto word = [&](uint32_t op, uint32_t reg, uint32_t offset) {
    return op << 26 | reg << 21 | kStack << 16 | offset;
  };
  writeNumber(bytes, code, 4, word(kLoadAddress, kStack, 0xFFE0));
  writeNumber(bytes, code + 4, 4, word(kStoreQuad, kReturn, 0));
  writeNumber(bytes, code + 8, 4, word(kStoreQuad, 9, 8));
  writeNumber(bytes, code + 12, 4, kJump << 26);
  for (std::size_t at = 0; at < 16; at += 8) {
    writeNumber(bytes, table + at, 4, code - table);
    writeNumber(bytes, table + at + 4, 4, data - table - 4);
    const auto first = data + at;
    bytes[first] = 0x31;
    bytes[first + 3] = 2;
    bytes[first + 4] = 4;
    bytes[first + 7] = 3;
  }
  bytes[data + 9] = 0x80;
  bytes[data + 22] = 0xFF;  // No descriptor pointer in the last entry.
  const Bytes original = bytes;
  const std::vector<File*> files = {&file};
  ObjectCoder encoder(files);
  encoder.readLibraries();
  const Bytes encoded = encoder.takeRest();
  Bytes expected(24);
  expected[9] = 0x80;
  expected[22] = 0xFF;
  if (encoded != expected) return false;
  std::fill_n(bytes.data() + data, 24, 0);
  ObjectCoder decoder(files);
  decoder.readLibraries();
  decoder.putRest(encoded);
  decoder.moveTo(files);
  return bytes == original;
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

// Even when the addresses go backwards and neither search finds their
// order, applying the correction permutation must restore every entry.
bool descendingAddresses() {
  using namespace silpack::mozilla;
  std::vector<Relocation> sorted;
  for (std::uint32_t i = 0; i < 1301; ++i) {
    const auto section = i < 1290 ? 1u : i < 1292 ? 2u : 3u;
    sorted.push_back({.place = (1301 - i) * 8, .symbol = 3, .section = section});
  }
  sortLikeLinker(sorted);
  const auto order = findLinkOrder(sorted, {.unwind = 2, .smallData = 3});
  std::vector<Relocation> corrected;
  for (const auto index : order.positions) corrected.push_back(order.records.at(index));
  sortLikeLinker(corrected);
  return std::ranges::equal(sorted, corrected, {}, &Relocation::place, &Relocation::place);
}

// A three-column grayscale image with one line of each PNG filter type.
// The surrounding fields need to survive even if the checksums are wrong.
bool pngFilters() {
  using namespace silpack;
  using namespace silpack::mozilla;
  const Bytes rows = {0, 2, 4, 6, 1, 1, 2, 3, 2, 9, 9, 9, 3, 10, 10, 10, 4, 7, 6, 5};
  const Bytes pixels = {0, 1, 2, 3, 4, 2, 4, 6, 1, 3, 6, 10, 12, 15, 15, 23, 29, 22, 29, 34};
  const auto block = deflate({rows, {rows.size()}}, true);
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

// The second list starts with a literal copy marker, and the third has
// a different declaration. Only the first list should be regenerated.
bool sambaHeaders() {
  using namespace silpack;
  using namespace silpack::samba;
  const std::string label = "/*The following definitions come from  test/one.c  */\n\n";
  const std::string declaration = "int apply(int a, int b)";
  const std::string header =
      label + declaration + ";\n" + label + '\1' + '\0' + "literal\n" + label + "int fallback(void);\n";
  Bytes archive;
  const auto file = [&](const std::string& name, const std::string& contents) {
    const std::string path = "samba-2.2.3a/source/" + name + "\n";
    HeaderList list;
    list.names.assign(path.begin(), path.end());
    list.numbers.push_back({.size = contents.size()});
    const Bytes block = joinHeaders(list);
    archive.insert(archive.end(), block.begin(), block.end());
    archive.insert(archive.end(), contents.begin(), contents.end());
    archive.resize((archive.size() + kTarBlock - 1) / kTarBlock * kTarBlock);
  };
  // Two successive hunks only renumber messages in an earlier version.
  // The last line of each file starts with a literal marker at a position
  // where a generated line could occur.
  const std::string script =
      "a\nb\nc\necho configure:5: test\nd\ne\nf\nseparator\n"
      "g\nh\ni\n#line 13 file\nj\nk\nl\n#line \1 literal\n";
  const std::string patch =
      "@@ -10,7 +12,7 @@\n a\n b\n c\n-echo configure:14: test\n+echo configure:16: test\n"
      " d\n e\n f\n@@ -18,7 +20,7 @@\n g\n h\n i\n-#line 22 file\n+#line 24 file\n"
      " j\n k\n l\n\1literal\n";
  file("configure.patch", patch);
  file("configure", script);
  file("test/one.c", declaration + "\n{\n  return a + b;\n}\n");
  file("include/proto.h", header);
  file("codepages/UnicodeData-Latest.txt", "0041;LATIN CAPITAL LETTER A;Lu;0;L;;;;;N;;;;0061;\n");
  const auto package = unpack(archive);
  return package && package->rewrittenSizes.size() == 3 && package->rewrittenSizes[1] < patch.size() / 2 &&
         package->rewrittenSizes[2] < header.size() && packUp(*package, archive.size()) == archive;
}

bool sambaWordMemory() {
  using namespace silpack::samba;
  const std::string_view first = "/* receive packet from source */\n";
  const std::string_view second = "receive_pa";
  silpack::History history;
  TextState state(history,
                  {{first.size(), TextKind::kCode}, {first.size() + second.size() + 12, TextKind::kCode}});
  ScopeForecast scope;
  WordMemory words;
  for (auto text : {first, second}) {
    for (char c : text) {
      const auto byte = static_cast<std::uint8_t>(c);
      history.next(byte);
      state.next(byte);
      words.next(state, kNeutralOdds, scope);
    }
  }
  const auto result = words.chances();
  return result['c'] > result['b'] && result['c'] > result['t'];
}

bool sambaScope() {
  silpack::samba::ScopeForecast scope;
  silpack::samba::CodeState code;
  Bytes bytes;
  std::array<float, 256> base;
  base.fill(1.0f / 256.0f);
  const auto feed = [&](std::string_view text) {
    for (char c : text) {
      bytes.push_back(static_cast<std::uint8_t>(c));
      code.next(bytes);
      scope.observe(bytes, code);
      scope.forecast(bytes, base);
    }
  };
  const auto likes = [&](char c) { return scope.chances()[static_cast<std::size_t>(c)] > 1.0f / 256; };
  feed("struct Point { int x, y; };\nint len(struct Point *p) {\n return p->");
  if (!likes('x') || !likes('y') || likes('p')) return false;
  feed("x + p->y;\n}\nint side(int radius) {\n { int left; return ");
  if (!likes('l') || !likes('r')) return false;
  feed("left; } return ");
  if (likes('l') || !likes('r')) return false;
  feed("ra");
  if (!likes('d')) return false;
  scope.reset();
  return !likes('d');
}

// Mozilla shares Samba's token contexts but uses the unmodified token history,
// even where the Samba predictor recognizes a renamed identifier.
bool mozillaTokenHistory() {
  using namespace silpack;
  constexpr std::string_view snippet = "p = make(); test(p); q = make(); test(";
  mozilla::File file{"example.js", mozilla::Kind::kText, Bytes(snippet.begin(), snippet.end())};
  History history;
  mozilla::TextModel script(history, {&file});
  samba::TextState source(history, {{file.contents.size(), samba::TextKind::kCode}});
  for (const auto byte : file.contents) {
    history.next(byte);
    source.next(byte);
    script.next(byte);
  }
  if (!source.tokenMatch().hasGuess() || source.tokenMatch().guess(history.bytes()) != 'q') return false;
  const auto& code = source.code();
  auto seven = hashOf({code.current(), 1});
  for (std::size_t age = 1; age <= 7; ++age) seven = hashOf({seven, code.previous(age)});
  const auto gap = hashOf({code.current(), 2, code.previous(2), code.previous(3)});
  const auto contexts = script.contexts();
  const auto item = std::ranges::find(contexts, "matching code", &Context::name);
  const auto previous = std::ranges::find(contexts, "matching code, last byte", &Context::name);
  return item != contexts.end() && previous != contexts.end() && item->value() == hashOf({seven, 0}) &&
         previous->value() == hashOf({gap, 0});
}

bool sambaTokenMatch() {
  silpack::samba::TokenMatch match;
  Bytes bytes;
  const auto add = [&](char c) {
    bytes.push_back(static_cast<std::uint8_t>(c));
    match.next(bytes);
  };
  for (char c : std::string_view("p = make(); test(p); q = make(); test(")) add(c);
  if (!match.hasGuess() || match.guess(bytes) != 'q') return false;
  add('q');
  return match.hasGuess() && match.guess(bytes) == ')';
}

bool pdfEscapes() {
  using silpack::samba::PdfPage;
  for (unsigned byte = 0; byte < 256; ++byte) {
    const auto text = std::string("(a)Tj\n1.2 0 Td\n(x)Tj\n~~~\n~") + static_cast<char>(byte) + "abc\n~\n";
    const Bytes original(text.begin(), text.end());
    const auto packed = PdfPage{}.rewrite(original, true);
    if (PdfPage{}.rewrite(packed, false) != original) return false;
  }
  return true;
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
    check(partialGradientBatch(), "recurrent gradients across partial and complete batches");
    check(replay(), "repeatable review of past training windows");
    check(fieldHistory(), "whole-value history at multiple field widths");
    check(packedCounters(), "compact upper and lower nibble histories");
    check(sharedMixers(), "shared mixer weights in different worker orders");
    check(sharedWeights(), "weight averaging in different worker orders");

    check(forwardBranches(), "forward jumps over instructions, tables, padding and partial instructions");
    check(importOrdinals(), "import ordinals, repetitions and library boundaries");
    check(backwardBranches(), "backward jumps within a function and at its boundaries");
    check(forwardLabels(), "short and long jumps to the same instruction");
    check(dickensWords(), "literal and recurring words with punctuation and escapes");
    check(fieldCorrections(), "learned symbol corrections");
    check(alphaRegisters(), "Alpha register dependencies");
    check(alphaFrames(), "Alpha unwind descriptors");
    check(descendingAddresses(), "linker correction after partition search");
    check(pngFilters(), "PNG filters and original Deflate block");
    check(sambaHeaders(), "Samba generated headers, configure changes and literal markers");
    check(sambaWordMemory(), "Samba words from comments reused in identifiers");
    check(sambaScope(), "Samba in-scope locals, arguments and fields");
    check(mozillaTokenHistory(), "Mozilla scripts retain token history across renamed identifiers");
    check(sambaTokenMatch(), "Samba code with renamed variables");
    check(pdfEscapes(), "PDF move escape followed by any byte");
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

    const std::string dictionary =
        "1913 Webster Unabridged Dictionary\n"
        "<p><hw>Ar*bor</hw>, <def>See <u>Tree</u>.</def></p>\n"
        "<p><hw>Tree</hw> <hw>Tree</hw> <def>Arbors and trees.</def></p>\n"
        "<hw></hw> <hw>Unfinished";
    ok &= roundTrips("headwords with references and a truncated tag",
                     Bytes(dictionary.begin(), dictionary.end()));

    const bool fade = scannerFade();
    std::printf("%s  MR scanner fade\n", fade ? "ok  " : "FAIL");
    ok &= fade;

    const bool delayed = delayedNoise();
    std::printf("%s  MR delayed noise forecast\n", delayed ? "ok  " : "FAIL");
    ok &= delayed;

    Bytes cut = molecules(3, "CO");
    cut.pop_back();
    ok &= roundTrips("molecules", molecules(3, "CO"));
    ok &= roundTrips("fragments and exceptional charge records", disconnectedRecords());
    ok &= roundTrips("molecules with a registry number", molecules(3, "CO", "67-56-1"));
    ok &= roundTrips("largest registry serial", molecules(3, "CO", "999999-99-4"));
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
    ok &= roundTrips("X-ray calibration across batches", radiograph());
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
