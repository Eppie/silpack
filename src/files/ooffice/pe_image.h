#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "core/bytes.h"

namespace silpack::ooffice {

// How a 32-bit Windows program is laid out, as told by its headers. The model only takes
// programs whose sections are stored at the same distance from the start as they have in
// memory, apart from resources and such at the end. A position in the file is then also an address.
struct PeImage {
  struct Section {
    std::uint32_t rawDataOffset = 0;
    std::uint32_t rawDataEnd = 0;
    std::uint32_t rva = 0;  // in memory, from the image base
    bool isExecutable = false;
  };

  std::uint32_t imageBase = 0;    // where the program is meant to be loaded
  std::uint32_t sizeOfImage = 0;  // in memory
  std::vector<Section> sections;  // in order
  /// The table of all places that hold an absolute address.
  std::uint32_t baseRelocFileOffset = 0;
  std::uint32_t baseRelocSize = 0;
  /// The table of addresses of functions in other programs. It is filled in on loading.
  std::uint32_t iatRva = 0;
  std::uint32_t iatEndRva = 0;

  /// All of this must be found in this many bytes at the start of the file.
  static constexpr std::uint32_t kHeaderSize = 0x1000;

  // A program includes at least one byte of code, and the model uses
  // 32-bit offsets for the end of each section and file.
  static bool validFileSize(std::size_t size) {
    return size > kHeaderSize && std::in_range<std::uint32_t>(size);
  }

  /// `header` is the first kHeaderSize bytes. Empty if this is something else or too unusual.
  static std::optional<PeImage> parse(ByteView header, std::size_t fileSize);

  /// Whether a number looks like the address of something in the program.
  bool isAddress(std::uint32_t number) const {
    return number - imageBase >= kHeaderSize && number - imageBase < sizeOfImage;
  }
};

std::uint32_t readLe32(ByteView bytes, std::size_t at);
void writeLe32(std::span<std::uint8_t> bytes, std::size_t at, std::uint32_t word);

}  // namespace silpack::ooffice
