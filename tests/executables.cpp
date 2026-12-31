#include "suite.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "core/array.h"
#include "core/little_endian.h"
#include "core/progress.h"
#include "files/mozilla/alpha.h"
#include "files/mozilla/alpha_instruction_coder.h"
#include "files/mozilla/charset_tables.h"
#include "files/mozilla/ecoff_layout.h"
#include "files/mozilla/object_coder.h"
#include "files/mozilla/relocation_coder.h"
#include "files/ooffice/forward_branches.h"
#include "files/ooffice/import_ordinals.h"
#include "files/ooffice/jump_labels.h"
#include "files/ooffice/x86_instruction_state.h"
#include "symbols.h"

namespace tests {
namespace {

using silpack::Bytes;

// Two grids with the same characters but different row widths, a cyclic
// displacement and occasional holes. The third table is unrelated.
bool charsetGrids() {
  using namespace silpack::mozilla;
  silpack::Array<CharsetTable> tables;
  constexpr unsigned count = 94 * 94;
  for (unsigned kind = 0; kind < 3; ++kind) {
    Bytes data(2 * (8 + count));
    constexpr std::array<unsigned, 8> header = {1, 4, 5, 8, 1, 0x4e00, 0x4e00 + count - 1, 0};
    for (std::size_t i = 0; i < header.size(); ++i) silpack::writeLittleEndian(data, 2 * i, 2, header[i]);
    for (unsigned i = 0; i < count; ++i) {
      const unsigned j = (i + 7) % count;
      unsigned code = 0x2121 + (j / 94) * 256 + j % 94;
      if (kind == 0) code = 0xa140 + (i / 157) * 256 + i % 157 + (i % 157 >= 63 ? 34 : 0);
      if (kind == 2) code = i * 17 % 8192;
      if (i % (89 + kind) == 0) code = 0xfffd;
      silpack::writeLittleEndian(data, 2 * (8 + i), 2, code);
    }
    tables.push_back({kind * 11, std::move(data)});
  }
  auto encoded = tables;
  const auto payload =
      encodeSymbols([&](silpack::SymbolCoder& writer) { CharsetCoder(writer).code(encoded); });
  silpack::ArithmeticDecoder decoder(payload);
  silpack::SymbolDecoder reader(decoder);
  silpack::Array<CharsetTable> decoded;
  CharsetCoder(reader).code(decoded);
  decoder.finish();
  return std::ranges::equal(tables, decoded, [](const auto& a, const auto& b) {
    return a.before == b.before && a.bytes == b.bytes;
  });
}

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
  const auto check = [&](SymbolCoder& coder, bool reading) {
    ooffice::ImportOrdinals ordinals;
    for (const auto entry : entries) {
      const auto value = ordinals.code(coder, reading ? 0 : entry);
      if (value.has_value() != ((entry >> 16) == 0x8000) || (value && *value != entry)) return false;
    }
    return true;
  };
  bool written = false;
  const auto payload = encodeSymbols([&](SymbolCoder& writer) { written = check(writer, false); });
  return written && decodeSymbols(payload, [&](SymbolCoder& reader) { return check(reader, true); });
}

bool backwardBranches() {
  silpack::ooffice::X86InstructionState state;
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
    memory(kStoreQuad, r + 2, kStackPointer, offset);
    input.words.push_back(0x39u << 26 | (r + 2) << 21 | 1);  // branch if zero
    memory(kLoadAddress, r, r, 8);
    memory(kLoadQuad, r + 1, kStackPointer, offset);
    memory(kStoreLong, r + 1, r, 4);
  }
  // An incoming argument, a direct dependency and a register save/restore
  // separated by a call. A new procedure must clear the inferred roles.
  input.procedures.push_back(input.address + 4 * input.words.size());
  memory(kStoreQuad, kReturnAddress, kStackPointer, 0);
  memory(kLoadQuad, 8, kFirstArgument, 16);
  memory(kLoadQuad, 2, 8, 8);
  input.words.push_back(kJump << 26 | kReturnAddress << 21 | kProcedureValue << 16 | kCall << 14);
  memory(kLoadQuad, kReturnAddress, kStackPointer, 0);
  {
    RegisterForecast registers;
    for (auto i = input.words.size() - 5; i < input.words.size() - 2; ++i) registers.observe(input.words[i]);
    const auto& r = registers.roles();
    if (r.unrestored() != (1u << kReturnAddress) || r.inputs != 1 || r.pending != (1u << 2)) return false;
    registers.observe(input.words[input.words.size() - 2]);
    if (!r.called || r.pending != 1 || r.branchAge != 0) return false;
    registers.observe(input.words.back());
    if (r.unrestored() != 0 || r.branchAge != 1) return false;
    registers.reset();
    if (r.saved || r.inputs || r.pending || r.called || r.recent(4)) return false;
  }
  // Similar procedures with a different schedule, a shifted frame and
  // changed registers. The address calculation can precede either load.
  for (unsigned i = 0; i < 12; ++i) {
    while ((input.address + 4 * input.words.size()) % CodeSection::kAlignment)
      input.words.push_back(kNoOperation1);
    input.procedures.push_back(input.address + 4 * input.words.size());
    const auto reg = 1u + i % 4;
    const auto displacement = (i + 1) * 16;
    if (i % 2 == 0) memory(kLoadAddress, reg, kStackPointer, displacement);
    memory(kLoadQuad, reg + 1, kFirstArgument, 0);
    if (i % 2 != 0) memory(kLoadAddress, reg, kStackPointer, displacement);
    memory(kLoadQuad, reg + 2, kFirstArgument, 8);
    memory(kStoreQuad, reg + 1, reg, 0);
    memory(kStoreQuad, reg + 2, reg, 8);
  }
  const auto original = input;
  silpack::progress::Stream progress(2 * 4 * input.words.size());
  const auto payload =
      encodeSymbols([&](SymbolCoder& writer) { AlphaInstructionCoder(writer).code(input, progress); });
  CodeSection decoded;
  decoded.address = original.address;
  decoded.words.resize(original.words.size());
  decodeSymbols(payload, [&](SymbolCoder& reader) { AlphaInstructionCoder(reader).code(decoded, progress); });
  return decoded.words == original.words && decoded.procedures == original.procedures;
}

// A frame descriptor and one with extra bits the prologue cannot predict.
// Relative addresses are negative so the decoder must sign-extend both.
bool alphaFrames() {
  using namespace silpack::mozilla;
  using std::uint32_t;
  File file;
  auto& bytes = file.contents;
  constexpr auto code = EcoffLayout::kFixedHeaderSize + 3 * EcoffLayout::kSectionHeaderSize;
  constexpr auto data = code + 16;
  constexpr auto table = data + 24;
  bytes.resize(table + 24);
  silpack::writeLittleEndian(bytes, 2, 2, 3);
  const auto section = [&](std::size_t n, std::string_view name, std::size_t start, std::size_t count) {
    const auto header = EcoffLayout::kFixedHeaderSize + n * EcoffLayout::kSectionHeaderSize;
    std::ranges::copy(name, bytes.data() + header);
    silpack::writeLittleEndian(bytes, header + 16, 8, start);
    silpack::writeLittleEndian(bytes, header + 24, 8, count);
    silpack::writeLittleEndian(bytes, header + 32, 8, start);
  };
  section(0, ".text", code, 16);
  section(1, ".xdata", data, 24);
  section(2, ".pdata", table, 24);
  const auto word = [&](uint32_t op, uint32_t reg, uint32_t offset) {
    return op << 26 | reg << 21 | kStackPointer << 16 | offset;
  };
  silpack::writeLittleEndian(bytes, code, 4, word(kLoadAddress, kStackPointer, 0xFFE0));
  silpack::writeLittleEndian(bytes, code + 4, 4, word(kStoreQuad, kReturnAddress, 0));
  silpack::writeLittleEndian(bytes, code + 8, 4, word(kStoreQuad, 9, 8));
  silpack::writeLittleEndian(bytes, code + 12, 4, kJump << 26);
  for (std::size_t at = 0; at < 16; at += 8) {
    silpack::writeLittleEndian(bytes, table + at, 4, code - table);
    silpack::writeLittleEndian(bytes, table + at + 4, 4, data - table - 4);
    const auto first = data + at;
    bytes[first] = 0x31;
    bytes[first + 3] = 2;
    bytes[first + 4] = 4;
    bytes[first + 7] = 3;
  }
  bytes[data + 9] = 0x80;
  bytes[data + 22] = 0xFF;  // No descriptor pointer in the last entry.
  const Bytes original = bytes;
  const silpack::Array<File*> files = {&file};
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
  silpack::Array<Relocation> sorted;
  for (std::uint32_t i = 0; i < 521; ++i) {
    const auto place = (i * 73u) % 521u;
    sorted.push_back({.relocationAddress = 8 * place, .symbolIndex = i % 2, .sectionNumber = 1, .value = i});
  }
  sortLikeLinker(sorted);
  const auto guess = findLinkOrder(sorted);
  const auto payload = encodeSymbols([&](SymbolCoder& writer) {
    auto corrected = guess.records;
    RelocationCoder(writer).codeOrder(corrected, guess.positions);
  });
  auto restored = guess.records;
  decodeSymbols(payload, [&](SymbolCoder& reader) { RelocationCoder(reader).codeOrder(restored, {}); });
  sortLikeLinker(restored);
  return std::ranges::equal(sorted, restored, [](const auto& a, const auto& b) {
    return a.symbolIndex == b.symbolIndex && a.relocationAddress == b.relocationAddress && a.value == b.value;
  });
}

// Even when the addresses go backward and neither search finds their
// order, applying the correction permutation must restore every entry.
bool descendingAddresses() {
  using namespace silpack::mozilla;
  silpack::Array<Relocation> sorted;
  for (std::uint32_t i = 0; i < 1301; ++i) {
    const auto section = i < 1290 ? 1u : i < 1292 ? 2u : 3u;
    sorted.push_back({.relocationAddress = (1301 - i) * 8, .symbolIndex = 3, .sectionNumber = section});
  }
  sortLikeLinker(sorted);
  const auto order = findLinkOrder(sorted, {.unwind = 2, .smallData = 3});
  silpack::Array<Relocation> corrected;
  for (const auto index : order.positions) corrected.push_back(order.records.at(index));
  sortLikeLinker(corrected);
  return std::ranges::equal(sorted, corrected, {}, &Relocation::relocationAddress,
                            &Relocation::relocationAddress);
}

}  // namespace

void testExecutables(Suite& suite) {
  suite.check(forwardBranches(), "forward jumps over instructions, tables, padding and partial instructions");
  suite.check(importOrdinals(), "import ordinals, repetitions and library boundaries");
  suite.check(backwardBranches(), "backward jumps within a function and at its boundaries");
  suite.check(forwardLabels(), "short and long jumps to the same instruction");
  suite.check(alphaRegisters(), "Alpha register dependencies");
  suite.check(alphaFrames(), "Alpha unwind descriptors");
  suite.check(charsetGrids(), "related character grids with wraparound, exceptions and an unrelated table");
  suite.check(descendingAddresses(), "linker correction after partition search");
  suite.check(linkerOrder(), "linker order with repeated symbols");
}

}  // namespace tests
