#include "files/mozilla/object_tables.h"

#include <algorithm>
#include <bit>
#include <span>

namespace silpack::mozilla {
namespace {

// What the entries of the dynamic section say.
constexpr std::uint64_t kLocalSlotCount = 0x7000000A;
constexpr std::uint64_t kFirstSymbolInTable = 0x70000013;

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

ByteView bytesOf(ByteView contents, const Section& section) {
  return contents.subspan(section.offset, section.size);
}

}  // namespace

std::optional<ObjectTables> ObjectTables::read(ByteView contents, const ObjectLayout& layout) {
  ObjectTables tables;
  const ByteView text = bytesOf(contents, layout.section(".dynstr"));
  const ByteView symbols = bytesOf(contents, layout.section(".dynsym"));
  for (std::size_t i = 0; i + kSymbolSize <= symbols.size(); i += kSymbolSize) {
    const std::size_t start = readNumber(symbols, i, 4);
    if (start >= text.size()) return std::nullopt;
    const auto end = std::find(text.begin() + static_cast<std::ptrdiff_t>(start), text.end(), 0);
    if (end == text.end()) return std::nullopt;
    const std::size_t length = static_cast<std::size_t>(end - text.begin()) - start;
    tables.names_.emplace_back(reinterpret_cast<const char*>(text.data()) + start, length);
    tables.hashes_.push_back(hashName(tables.names_.back()));
  }

  const ByteView dynamic = bytesOf(contents, layout.section(".dynamic"));
  for (std::size_t i = 0; i + 16 <= dynamic.size(); i += 16) {
    const std::uint64_t kind = readNumber(dynamic, i, 4);
    const std::uint64_t value = readNumber(dynamic, i + 8, 8) & 0xFFFFFFFF;
    if (kind == kLocalSlotCount && tables.localSlots_ == 0) tables.localSlots_ = value;
    if (kind == kFirstSymbolInTable) tables.firstInTable_ = value;
  }
  return tables;
}

// The table has a chain of symbols for each bucket: the first one is in the bucket, and every
// symbol leads to the next. There are as many buckets as fit, but always a power of two.
Bytes ObjectTables::makeHashSection(std::size_t size) const {
  Bytes section(size);
  if (size < 4 * (3 + symbolCount())) return section;
  const std::size_t buckets = std::bit_floor(size / 4 - 2 - symbolCount());
  writeNumber(section, 0, 4, buckets);
  writeNumber(section, 4, 4, symbolCount());
  const std::size_t chains = 8 + 4 * buckets;
  std::vector<std::size_t> end(buckets);  // where the next symbol of each chain goes
  for (std::size_t i = 0; i < buckets; ++i) end[i] = 8 + 4 * i;
  for (std::size_t i = 1; i < symbolCount(); ++i) {
    std::size_t& place = end[hashes_[i] % buckets];
    writeNumber(section, place, 4, i);
    place = chains + 4 * i;
  }
  return section;
}

Bytes ObjectTables::makeSymbolHashSection(ByteView relocations, std::size_t size) const {
  Bytes section(size);
  const std::size_t count = std::min(symbolCount(), size / 8);
  for (std::size_t i = 0; i < count; ++i) writeNumber(section, 8 * i, 4, hashes_[i]);
  for (std::size_t i = relocations.size() / kRelocationSize; i-- > 0;) {
    const std::size_t symbol = readNumber(relocations, i * kRelocationSize + 8, 4) >> 8;
    if (symbol < count) writeNumber(section, 8 * symbol + 4, 4, i << 8);
  }
  return section;
}

std::vector<GlobalSlot> ObjectTables::slots(ByteView offsetTable, NameNumbers& numbers) const {
  std::vector<GlobalSlot> slots(offsetTable.size() / 8);
  std::uint32_t unnamed = GlobalSlot::kUnnamed;
  for (std::size_t i = 0; i < slots.size(); ++i) {
    const std::size_t symbol = i - localSlots_ + firstInTable_;
    const bool hasName = i >= localSlots_ && symbol < symbolCount();
    slots[i] = {.identity = hasName ? numbers.of(names_[symbol]) : unnamed++,
                .value = readNumber(offsetTable, i * 8, 8)};
  }
  return slots;
}

}  // namespace silpack::mozilla
