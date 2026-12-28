#include "files/ooffice/pe_image.h"

#include <algorithm>

namespace silpack::ooffice {
namespace {

constexpr std::uint32_t kDosMagic = 0x5A4D;     // MZ
constexpr std::uint32_t kPeMagic = 0x00004550;  // PE, 0, 0
constexpr std::uint32_t kIntel386 = 0x014C;
constexpr std::uint32_t kPe32 = 0x010B;
constexpr std::uint32_t kExecutable = 0x20000000;

constexpr std::size_t kPeHeaderField = 0x3C;
constexpr std::size_t kCoffHeaderSize = 24;  // with the magic number
constexpr std::size_t kMinOptionalHeaderSize = 200;
constexpr std::size_t kSectionHeaderSize = 40;

std::uint32_t readHalf(ByteView bytes, std::size_t at) {
  return static_cast<std::uint32_t>(bytes[at] | bytes[at + 1] << 8);
}

}  // namespace

std::uint32_t readWord(ByteView bytes, std::size_t at) {
  return readHalf(bytes, at) | readHalf(bytes, at + 2) << 16;
}

void writeWord(std::span<std::uint8_t> bytes, std::size_t at, std::uint32_t word) {
  for (std::size_t i = 0; i < 4; ++i) bytes[at + i] = static_cast<std::uint8_t>(word >> (8 * i));
}

std::optional<PeImage> PeImage::parse(ByteView header, std::size_t fileSize) {
  if (!validFileSize(fileSize) || header.size() < kHeaderSize || readHalf(header, 0) != kDosMagic)
    return std::nullopt;
  const std::size_t pe = readWord(header, kPeHeaderField);
  const std::size_t optional = pe + kCoffHeaderSize;
  if (pe >= kHeaderSize || optional + kMinOptionalHeaderSize > kHeaderSize) return std::nullopt;
  if (readWord(header, pe) != kPeMagic || readHalf(header, pe + 4) != kIntel386) return std::nullopt;
  if (readHalf(header, optional) != kPe32) return std::nullopt;

  PeImage image;
  image.base = readWord(header, optional + 28);
  image.size = readWord(header, optional + 56);
  image.importsStart = readWord(header, optional + 192);
  const std::uint32_t importsSize = readWord(header, optional + 196);
  if (image.importsStart > image.size || importsSize > image.size - image.importsStart) return std::nullopt;
  image.importsEnd = image.importsStart + importsSize;
  const std::uint32_t relocations = readWord(header, optional + 136);
  image.relocationsSize = readWord(header, optional + 140);

  const std::size_t sections = readHalf(header, pe + 6);
  const std::size_t optionalSize = readHalf(header, pe + 20);
  if (optionalSize < kMinOptionalHeaderSize) return std::nullopt;
  const std::size_t table = optional + optionalSize;
  if (table + sections * kSectionHeaderSize > kHeaderSize) return std::nullopt;
  std::uint32_t end = kHeaderSize;
  bool hasCode = false;
  for (std::size_t i = 0; i < sections; ++i) {
    const std::size_t at = table + i * kSectionHeaderSize;
    Section section;
    section.address = readWord(header, at + 12);
    section.start = readWord(header, at + 20);
    const std::uint32_t size = readWord(header, at + 16);
    section.isCode = (readWord(header, at + 36) & kExecutable) != 0;
    if (size == 0) continue;
    if (section.start < end || section.start > fileSize || size > fileSize - section.start)
      return std::nullopt;
    if (section.address >= image.size || size > image.size - section.address) return std::nullopt;
    section.end = end = section.start + size;
    if (section.isCode && section.address != section.start) return std::nullopt;
    hasCode |= section.isCode;
    if (relocations >= section.address && relocations - section.address < size && !section.isCode) {
      image.relocationsStart = section.start + (relocations - section.address);
      if (image.relocationsSize > section.end - image.relocationsStart) return std::nullopt;
    }
    image.sections.push_back(section);
  }
  if (image.relocationsStart == 0) image.relocationsSize = 0;
  return hasCode ? std::optional(image) : std::nullopt;
}

}  // namespace silpack::ooffice
