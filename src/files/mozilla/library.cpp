#include "files/mozilla/library.h"

#include <algorithm>
#include <bit>
#include <charconv>

#include "core/hash.h"
#include "core/little_endian.h"

namespace silpack::mozilla {
namespace {

// What the entries of the dynamic section say.
constexpr std::uint64_t kFirstGotEntry = 0x7000000A;
constexpr std::uint64_t kFirstSymbol = 0x70000013;

/// The hash function that the format prescribes for names.
std::uint32_t hashName(std::string_view name) {
  std::uint32_t hash = 0;
  for (const char c : name) {
    hash = (hash << 4) + static_cast<std::uint8_t>(c);
    const std::uint32_t top = hash & 0xF0000000;
    hash = (hash ^ top >> 24) & ~top;
  }
  return hash;
}

/// C++ compilers put the types of the parameters and the class in the name of a procedure:
/// AddRef__17nsImapMailboxSpecXv is a method of the class with the 17 letters after the number.
CodeFunction describe(std::string_view name) {
  const std::size_t end = name.find("__", 2);
  if (end == std::string_view::npos) return {.methodNameHash = hashText(name)};
  CodeFunction function{.methodNameHash = hashText(name.substr(0, end))};
  const std::string_view rest = name.substr(end + 2);
  std::size_t length = 0;
  const auto digits = std::from_chars(rest.data(), rest.data() + rest.size(), length);
  const auto start = static_cast<std::size_t>(digits.ptr - rest.data());
  if (digits.ec == std::errc() && length <= rest.size() - start)
    function.classNameHash = hashText(rest.substr(start, length));
  // After the class comes the parameter list, often shared between
  // different classes implementing the same interface.
  const auto tail = length <= rest.size() - start ? rest.substr(start + length) : std::string_view();
  function.parameterTypesHash = hashText(tail);
  function.methodPrefixHash = hashText(name.substr(0, std::min(end, std::size_t{3})));
  // Estimate the number of incoming arguments. Count the receiver,
  // primitive types and length-prefixed names, ignoring modifiers.
  std::size_t arity = function.classNameHash ? 1 : 0;
  for (std::size_t i = 0; i < tail.size(); ++i) {
    char c = tail[i];
    if (c >= '0' && c <= '9') {
      std::size_t count = 0;
      const auto number = std::from_chars(tail.data() + i, tail.data() + tail.size(), count);
      if (number.ec != std::errc() ||
          count > static_cast<std::size_t>(tail.data() + tail.size() - number.ptr))
        break;
      i = static_cast<std::size_t>(number.ptr - tail.data()) + count - 1;
      ++arity;
    } else if (c >= 'a' && c <= 'z' && (c != 'v' || i > 1))
      ++arity;
  }
  function.arity = std::min<std::size_t>(arity, 7);
  return function;
}

}  // namespace

ByteView sectionBytes(ByteView contents, const EcoffLayout& layout, std::string_view name) {
  const Section& section = layout.section(name);
  return contents.subspan(section.offset, section.size);
}

bool Library::readSymbols(ByteView contents, NameInterner& numbers) {
  const ByteView text = sectionBytes(contents, layout, ".dynstr");
  const ByteView table = sectionBytes(contents, layout, ".dynsym");
  for (std::size_t i = 0; i + kSymbolSize <= table.size(); i += kSymbolSize) {
    const std::size_t start = readLittleEndian(table, i, 4);
    if (start >= text.size()) return false;
    const auto end = std::find(text.begin() + static_cast<std::ptrdiff_t>(start), text.end(), 0);
    if (end == text.end()) return false;
    const std::size_t length = static_cast<std::size_t>(end - text.begin()) - start;
    names.emplace_back(reinterpret_cast<const char*>(text.data()) + start, length);
    symbols.push_back({.nameId = numbers.of(names.back()),
                       .value = readLittleEndian(table, i + 8, 8),
                       .size = static_cast<std::uint32_t>(readLittleEndian(table, i + 16, 4)),
                       .kind = static_cast<std::uint32_t>(readLittleEndian(table, i + 20, 2)),
                       .section = static_cast<std::uint32_t>(readLittleEndian(table, i + 22, 2))});
  }

  // The entries for the rows come in pairs.
  const ByteView dynamic = sectionBytes(contents, layout, ".dynamic");
  std::size_t firstGotEntry = 0;
  for (std::size_t i = 0; i + 16 <= dynamic.size(); i += 16) {
    const std::uint64_t kind = readLittleEndian(dynamic, i, 4);
    const std::uint64_t value = readLittleEndian(dynamic, i + 8, 4);
    if (kind == kFirstGotEntry) firstGotEntry = value;
    if (kind == kFirstSymbol) gotEntryRanges.push_back({firstGotEntry, value});
  }
  return true;
}

void Library::readProcedures(ByteView contents) {
  const std::uint64_t address = layout.section(".pdata").address;
  const ByteView table = sectionBytes(contents, layout, ".pdata");
  for (std::size_t i = 0; i + kProcedureSize <= table.size(); i += kProcedureSize) {
    const std::uint64_t start =
        address + static_cast<std::uint64_t>(static_cast<std::int32_t>(readLittleEndian(table, i, 4)));
    if (layout.section(".text").contains(start) && start % CodeSection::kAlignment == 0)
      procedures.push_back(start);
  }
  std::ranges::sort(procedures);
  procedures.erase(std::ranges::unique(procedures).begin(), procedures.end());
}

std::vector<Relocation> Library::readRelocations(ByteView contents) const {
  const ByteView table = sectionBytes(contents, layout, ".rel.dyn");
  std::vector<Relocation> relocations(table.size() / kRelocationSize);
  for (std::size_t i = 0; i < relocations.size(); ++i) {
    const ByteView entry = table.subspan(i * kRelocationSize, kRelocationSize);
    Relocation& relocation = relocations[i];
    relocation = {.relocationAddress = readLittleEndian(entry, 0, 8),
                  .symbolIndex = static_cast<std::uint32_t>(readLittleEndian(entry, 9, 3)),
                  .type = entry[8],
                  .unused = static_cast<std::uint32_t>(readLittleEndian(entry, 12, 4))};
    const auto& sections = layout.sections();
    const auto found = std::ranges::find_if(
        sections, [&](const Section& s) { return s.contains(relocation.relocationAddress); });
    if (found == sections.end() || !found->contains(relocation.relocationAddress + 7)) continue;
    relocation.sectionNumber = static_cast<std::uint32_t>(found - sections.begin()) + 1;
    relocation.value =
        readLittleEndian(contents, found->offset + (relocation.relocationAddress - found->address), 8);
  }
  return relocations;
}

std::optional<std::size_t> Library::symbolOfGotEntry(std::size_t slot) const {
  std::size_t end = symbols.size();  // of the symbols in the row
  for (std::size_t i = gotEntryRanges.size(); i-- > 0; end = gotEntryRanges[i].firstSymbol) {
    if (slot < gotEntryRanges[i].firstGotEntry) continue;
    const std::size_t symbol = slot - gotEntryRanges[i].firstGotEntry + gotEntryRanges[i].firstSymbol;
    return symbol < end ? std::optional(symbol) : std::nullopt;
  }
  return std::nullopt;
}

// The table has a chain of symbols for each bucket: the first one is in the bucket, and every
// symbol leads to the next. There are as many buckets as fit, but always a power of two.
Bytes Library::makeHashSection() const {
  Bytes section(layout.section(".hash").size);
  if (section.size() < 4 * (3 + symbols.size())) return section;
  const std::size_t buckets = std::bit_floor(section.size() / 4 - 2 - symbols.size());
  writeLittleEndian(section, 0, 4, buckets);
  writeLittleEndian(section, 4, 4, symbols.size());
  const std::size_t chains = 8 + 4 * buckets;
  std::vector<std::size_t> end(buckets);  // where the next symbol of each chain goes
  for (std::size_t i = 0; i < buckets; ++i) end[i] = 8 + 4 * i;
  for (std::size_t i = 1; i < symbols.size(); ++i) {
    std::size_t& place = end[hashName(names[i]) % buckets];
    writeLittleEndian(section, place, 4, i);
    place = chains + 4 * i;
  }
  return section;
}

Bytes Library::makeSymbolHashSection(ByteView relocations) const {
  Bytes section(layout.section(".msym").size);
  const std::size_t count = std::min(symbols.size(), section.size() / 8);
  for (std::size_t i = 0; i < count; ++i) writeLittleEndian(section, 8 * i, 4, hashName(names[i]));
  for (std::size_t i = relocations.size() / kRelocationSize; i-- > 0;) {
    const std::size_t symbol = readLittleEndian(relocations, i * kRelocationSize + 9, 3);
    if (symbol < count) writeLittleEndian(section, 8 * symbol + 4, 4, i << 8);
  }
  return section;
}

CodeSection readCode(ByteView contents, const Library& library, NameInterner& numbers) {
  const Section& offsetTable = library.layout.section(".got");
  CodeSection code{.address = library.layout.section(".text").address,
                   .globalPointer = library.layout.globalPointer(),
                   .gotAddress = offsetTable.address,
                   .gotEntries = {},
                   .functions = {},
                   .procedures = library.procedures,
                   .words = {}};
  const ByteView values = sectionBytes(contents, library.layout, ".got");
  std::uint32_t unnamed = GotEntry::kUnnamed;
  for (std::size_t i = 0; i < values.size() / 8; ++i) {
    const auto symbol = library.symbolOfGotEntry(i);
    code.gotEntries.push_back({.identity = symbol ? numbers.of(library.names[*symbol]) : unnamed++,
                               .value = readLittleEndian(values, i * 8, 8),
                               .classNameHash = symbol ? describe(library.names[*symbol]).classNameHash : 0});
  }
  for (std::size_t i = 0; i < library.symbols.size(); ++i) {
    if (!library.symbols[i].isProcedure()) continue;
    code.functions.push_back(describe(library.names[i]));
    code.functions.back().address = library.symbols[i].value;
  }
  const ByteView words = sectionBytes(contents, library.layout, ".text");
  for (std::size_t i = 0; i + 4 <= words.size(); i += 4)
    code.words.push_back(static_cast<std::uint32_t>(readLittleEndian(words, i, 4)));
  return code;
}

}  // namespace silpack::mozilla
