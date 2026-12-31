#include "files/ooffice/relocations.h"

#include <algorithm>

#include "files/ooffice/pe_image.h"

namespace silpack::ooffice {
namespace {

constexpr std::uint32_t kPageSize = 4096;
constexpr std::uint32_t kBlockHeaderSize = 8;
constexpr std::uint32_t kRelBasedHighLow = 3;  // the type of relocation

std::uint32_t pageRvaOf(std::uint32_t place) { return place / kPageSize * kPageSize; }

}  // namespace

std::optional<std::vector<std::uint32_t>> readRelocations(ByteView table) {
  std::vector<std::uint32_t> relocationRvas;
  for (std::size_t at = 0; at + kBlockHeaderSize <= table.size();) {
    const std::uint32_t pageRva = readLe32(table, at), size = readLe32(table, at + 4);
    if (size < kBlockHeaderSize || size > table.size() - at) return std::nullopt;
    for (std::size_t i = kBlockHeaderSize; i + 2 <= size; i += 2) {
      const auto entry = static_cast<std::uint32_t>(table[at + i] | table[at + i + 1] << 8);
      if (entry / kPageSize == kRelBasedHighLow) relocationRvas.push_back(pageRva + entry % kPageSize);
    }
    at += size;
  }
  if (!std::is_sorted(relocationRvas.begin(), relocationRvas.end())) return std::nullopt;
  const Bytes rewritten = writeRelocations(relocationRvas);
  if (!std::equal(rewritten.begin(), rewritten.end(), table.begin(), table.end())) return std::nullopt;
  return relocationRvas;
}

Bytes writeRelocations(const std::vector<std::uint32_t>& relocationRvas) {
  Bytes table;
  for (auto first = relocationRvas.begin(); first != relocationRvas.end();) {
    const std::uint32_t pageRva = pageRvaOf(*first);
    const auto last = std::find_if(first, relocationRvas.end(),
                                   [&](std::uint32_t place) { return pageRvaOf(place) != pageRva; });
    const auto entries = static_cast<std::uint32_t>(last - first);
    const std::uint32_t size = kBlockHeaderSize + (entries + entries % 2) * 2;  // a multiple of 4
    const std::size_t start = table.size();
    table.resize(start + size);
    writeLe32(table, start, pageRva);
    writeLe32(table, start + 4, size);
    for (std::size_t at = start + kBlockHeaderSize; first != last; ++first, at += 2) {
      const std::uint32_t entry = kRelBasedHighLow * kPageSize + *first % kPageSize;
      table[at] = static_cast<std::uint8_t>(entry);
      table[at + 1] = static_cast<std::uint8_t>(entry >> 8);
    }
  }
  return table;
}

}  // namespace silpack::ooffice
