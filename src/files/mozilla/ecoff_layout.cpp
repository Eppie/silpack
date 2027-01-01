#include "files/mozilla/ecoff_layout.h"

#include <algorithm>
#include <cstring>
#include <utility>

#include "core/little_endian.h"
#include "core/sort.h"

namespace silpack::mozilla {
namespace {

constexpr std::size_t kSectionCountOffset = 2;
constexpr std::size_t kGlobalPointerOffset = 24 + 72;

}  // namespace

std::size_t EcoffLayout::headerSize(ByteView contents) {
  return kFixedHeaderSize + readLittleEndian(contents, kSectionCountOffset, 2) * kSectionHeaderSize;
}

std::optional<EcoffLayout> EcoffLayout::read(ByteView contents) {
  if (contents.size() < kFixedHeaderSize || contents.size() < headerSize(contents)) return std::nullopt;
  EcoffLayout layout;
  layout.globalPointer_ = readLittleEndian(contents, kGlobalPointerOffset, 8);
  for (std::size_t header = kFixedHeaderSize; header < headerSize(contents); header += kSectionHeaderSize) {
    const auto name = contents.subspan(header, 8);
    Section section{.address = readLittleEndian(contents, header + 16, 8),
                    .offset = readLittleEndian(contents, header + 32, 8),
                    .size = readLittleEndian(contents, header + 24, 8)};
    std::memcpy(section.nameBytes, name.data(), name.size());
    section.nameLength = static_cast<std::uint8_t>(std::ranges::find(name, 0) - name.begin());
    if (section.offset == 0) section.size = 0;
    if (section.offset > contents.size() || section.size > contents.size() - section.offset)
      return std::nullopt;
    layout.sections_.push_back(std::move(section));
  }
  stableSort(layout.sections_, {}, &Section::offset);
  return layout;
}

const Section& EcoffLayout::section(std::string_view name) const {
  static const Section kNone;
  const auto found = std::ranges::find(sections_, name, &Section::name);
  return found == sections_.end() ? kNone : *found;
}

std::optional<std::size_t> EcoffLayout::offsetOf(std::uint64_t address, std::size_t size) const {
  const auto found =
      std::ranges::find_if(sections_, [&](const Section& section) { return section.contains(address); });
  if (found == sections_.end() || !found->contains(address + size - 1)) return std::nullopt;
  return found->offset + (address - found->address);
}

}  // namespace silpack::mozilla
