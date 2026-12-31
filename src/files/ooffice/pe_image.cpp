#include "files/ooffice/pe_image.h"

#include <algorithm>

namespace silpack::ooffice {
namespace {

constexpr std::uint32_t kDosSignature = 0x5A4D;     // MZ
constexpr std::uint32_t kPeSignature = 0x00004550;  // PE, 0, 0
constexpr std::uint32_t kIntel386 = 0x014C;
constexpr std::uint32_t kPe32 = 0x010B;
constexpr std::uint32_t kSectionMemExecute = 0x20000000;

constexpr std::size_t kPeHeaderField = 0x3C;
constexpr std::size_t kPeSignatureAndCoffHeaderSize = 24;  // with the magic number
constexpr std::size_t kMinOptionalHeaderSize = 200;
constexpr std::size_t kSectionHeaderSize = 40;

std::uint32_t readLe16(ByteView bytes, std::size_t at) {
  return static_cast<std::uint32_t>(bytes[at] | bytes[at + 1] << 8);
}

}  // namespace

std::uint32_t readLe32(ByteView bytes, std::size_t at) {
  return readLe16(bytes, at) | readLe16(bytes, at + 2) << 16;
}

void writeLe32(std::span<std::uint8_t> bytes, std::size_t at, std::uint32_t word) {
  for (std::size_t i = 0; i < 4; ++i) bytes[at + i] = static_cast<std::uint8_t>(word >> (8 * i));
}

std::optional<PeImage> PeImage::parse(ByteView header, std::size_t fileSize) {
  if (!validFileSize(fileSize) || header.size() < kHeaderSize || readLe16(header, 0) != kDosSignature)
    return std::nullopt;
  const std::size_t pe = readLe32(header, kPeHeaderField);
  const std::size_t optional = pe + kPeSignatureAndCoffHeaderSize;
  if (pe >= kHeaderSize || optional + kMinOptionalHeaderSize > kHeaderSize) return std::nullopt;
  if (readLe32(header, pe) != kPeSignature || readLe16(header, pe + 4) != kIntel386) return std::nullopt;
  if (readLe16(header, optional) != kPe32) return std::nullopt;

  PeImage image;
  image.imageBase = readLe32(header, optional + 28);
  image.sizeOfImage = readLe32(header, optional + 56);
  image.iatRva = readLe32(header, optional + 192);
  const std::uint32_t iatSize = readLe32(header, optional + 196);
  if (image.iatRva > image.sizeOfImage || iatSize > image.sizeOfImage - image.iatRva) return std::nullopt;
  image.iatEndRva = image.iatRva + iatSize;
  const std::uint32_t baseRelocRva = readLe32(header, optional + 136);
  image.baseRelocSize = readLe32(header, optional + 140);

  const std::size_t sections = readLe16(header, pe + 6);
  const std::size_t optionalSize = readLe16(header, pe + 20);
  if (optionalSize < kMinOptionalHeaderSize) return std::nullopt;
  const std::size_t table = optional + optionalSize;
  if (table + sections * kSectionHeaderSize > kHeaderSize) return std::nullopt;
  std::uint32_t end = kHeaderSize;
  bool hasExecutableSection = false;
  for (std::size_t i = 0; i < sections; ++i) {
    const std::size_t at = table + i * kSectionHeaderSize;
    Section section;
    section.rva = readLe32(header, at + 12);
    section.rawDataOffset = readLe32(header, at + 20);
    const std::uint32_t size = readLe32(header, at + 16);
    section.isExecutable = (readLe32(header, at + 36) & kSectionMemExecute) != 0;
    if (size == 0) continue;
    if (section.rawDataOffset < end || section.rawDataOffset > fileSize ||
        size > fileSize - section.rawDataOffset)
      return std::nullopt;
    if (section.rva >= image.sizeOfImage || size > image.sizeOfImage - section.rva) return std::nullopt;
    section.rawDataEnd = end = section.rawDataOffset + size;
    if (section.isExecutable && section.rva != section.rawDataOffset) return std::nullopt;
    hasExecutableSection |= section.isExecutable;
    if (baseRelocRva >= section.rva && baseRelocRva - section.rva < size && !section.isExecutable) {
      image.baseRelocFileOffset = section.rawDataOffset + (baseRelocRva - section.rva);
      if (image.baseRelocSize > section.rawDataEnd - image.baseRelocFileOffset) return std::nullopt;
    }
    image.sections.push_back(section);
  }
  if (image.baseRelocFileOffset == 0) image.baseRelocSize = 0;
  return hasExecutableSection ? std::optional(image) : std::nullopt;
}

}  // namespace silpack::ooffice
