#include "files/mozilla/object_file.h"

#include <algorithm>
#include <utility>

namespace silpack::mozilla {
namespace {

constexpr std::size_t kSectionCountOffset = 2;
constexpr std::size_t kGlobalPointerOffset = 24 + 72;

}  // namespace

std::uint64_t readNumber(ByteView bytes, std::size_t offset, std::size_t size) {
  std::uint64_t value = 0;
  while (size-- > 0) value = value << 8 | bytes[offset + size];
  return value;
}

void writeNumber(Bytes& bytes, std::size_t offset, std::size_t size, std::uint64_t value) {
  for (; size > 0; --size, value >>= 8) bytes[offset++] = static_cast<std::uint8_t>(value);
}

std::size_t ObjectLayout::headerSize(ByteView contents) {
  return kFixedHeaderSize + readNumber(contents, kSectionCountOffset, 2) * kSectionHeaderSize;
}

std::optional<ObjectLayout> ObjectLayout::read(ByteView contents) {
  if (contents.size() < kFixedHeaderSize || contents.size() < headerSize(contents)) return std::nullopt;
  ObjectLayout layout;
  layout.globalPointer_ = readNumber(contents, kGlobalPointerOffset, 8);
  for (std::size_t header = kFixedHeaderSize; header < headerSize(contents); header += kSectionHeaderSize) {
    const auto name = contents.subspan(header, 8);
    Section section{.name = std::string(name.begin(), std::ranges::find(name, 0)),
                    .address = readNumber(contents, header + 16, 8),
                    .offset = readNumber(contents, header + 32, 8),
                    .size = readNumber(contents, header + 24, 8)};
    if (section.offset == 0) section.size = 0;
    if (section.offset > contents.size() || section.size > contents.size() - section.offset)
      return std::nullopt;
    layout.sections_.push_back(std::move(section));
  }
  std::ranges::stable_sort(layout.sections_, {}, &Section::offset);
  return layout;
}

const Section& ObjectLayout::section(std::string_view name) const {
  static const Section kNone;
  const auto found = std::ranges::find(sections_, name, &Section::name);
  return found == sections_.end() ? kNone : *found;
}

std::optional<std::size_t> ObjectLayout::offsetOf(std::uint64_t address, std::size_t size) const {
  const auto found =
      std::ranges::find_if(sections_, [&](const Section& section) { return section.contains(address); });
  if (found == sections_.end() || !found->contains(address + size - 1)) return std::nullopt;
  return found->offset + (address - found->address);
}

}  // namespace silpack::mozilla
