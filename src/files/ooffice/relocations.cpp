#include "files/ooffice/relocations.h"

#include <algorithm>

#include "files/ooffice/pe_image.h"

namespace silpack::ooffice {
namespace {

constexpr std::uint32_t kPageSize = 4096;
constexpr std::uint32_t kBlockHeaderSize = 8;
constexpr std::uint32_t kWholeAddress = 3;  // the type of relocation

std::uint32_t pageOf(std::uint32_t place) { return place / kPageSize * kPageSize; }

}  // namespace

std::optional<std::vector<std::uint32_t>> readRelocations(ByteView table) {
  std::vector<std::uint32_t> places;
  for (std::size_t at = 0; at + kBlockHeaderSize <= table.size();) {
    const std::uint32_t page = readWord(table, at), size = readWord(table, at + 4);
    if (size < kBlockHeaderSize || size > table.size() - at) return std::nullopt;
    for (std::size_t i = kBlockHeaderSize; i + 2 <= size; i += 2) {
      const auto entry = static_cast<std::uint32_t>(table[at + i] | table[at + i + 1] << 8);
      if (entry / kPageSize == kWholeAddress) places.push_back(page + entry % kPageSize);
    }
    at += size;
  }
  if (!std::is_sorted(places.begin(), places.end())) return std::nullopt;
  const Bytes rewritten = writeRelocations(places);
  if (!std::equal(rewritten.begin(), rewritten.end(), table.begin(), table.end())) return std::nullopt;
  return places;
}

Bytes writeRelocations(const std::vector<std::uint32_t>& places) {
  Bytes table;
  for (auto first = places.begin(); first != places.end();) {
    const std::uint32_t page = pageOf(*first);
    const auto last =
        std::find_if(first, places.end(), [&](std::uint32_t place) { return pageOf(place) != page; });
    const auto entries = static_cast<std::uint32_t>(last - first);
    const std::uint32_t size = kBlockHeaderSize + (entries + entries % 2) * 2;  // a multiple of 4
    const std::size_t start = table.size();
    table.resize(start + size);
    writeWord(table, start, page);
    writeWord(table, start + 4, size);
    for (std::size_t at = start + kBlockHeaderSize; first != last; ++first, at += 2) {
      const std::uint32_t entry = kWholeAddress * kPageSize + *first % kPageSize;
      table[at] = static_cast<std::uint8_t>(entry);
      table[at + 1] = static_cast<std::uint8_t>(entry >> 8);
    }
  }
  return table;
}

}  // namespace silpack::ooffice
