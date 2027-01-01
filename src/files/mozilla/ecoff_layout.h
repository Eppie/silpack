#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "core/array.h"
#include "core/bytes.h"

namespace silpack::mozilla {

struct Section {
  char nameBytes[8]{};
  std::uint8_t nameLength = 0;
  std::uint64_t address = 0;  // in memory
  std::size_t offset = 0;     // in the file
  std::size_t size = 0;       // 0 if it is not in the file

  std::string_view name() const { return {nameBytes, nameLength}; }
  bool contains(std::uint64_t place) const { return place >= address && place - address < size; }
};

// Where to find what in a program or library in the ECOFF format of Tru64 UNIX for Alpha
// processors.
class EcoffLayout {
 public:
  static constexpr std::size_t kFixedHeaderSize = 24 + 80;
  static constexpr std::size_t kSectionHeaderSize = 64;

  /// The size of all headers, going by the first kFixedHeaderSize bytes.
  static std::size_t headerSize(ByteView contents);
  /// Only looks at the headers. Returns nothing if they are not as they should be.
  static std::optional<EcoffLayout> read(ByteView contents);

  /// An empty section if there is none with that name.
  const Section& section(std::string_view name) const;
  /// In the order in which they are in the file.
  const Array<Section>& sections() const { return sections_; }

  /// Where `size` bytes of memory are in the file. Nothing if they are not, or not in one section.
  std::optional<std::size_t> offsetOf(std::uint64_t address, std::size_t size) const;

  /// What the global pointer is set to. The global offset table is within reach of it.
  std::uint64_t globalPointer() const { return globalPointer_; }

 private:
  Array<Section> sections_;
  std::uint64_t globalPointer_ = 0;
};

}  // namespace silpack::mozilla
