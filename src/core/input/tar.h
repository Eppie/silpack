#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "core/array.h"
#include "core/bytes.h"

// Splitting a tar into its files, and putting it back together.
namespace silpack {

inline constexpr std::size_t kTarBlock = 512;
inline constexpr std::size_t kTarNameLength = 100;  // the name is at the start of a header
inline constexpr std::size_t kTarChecksumOffset = 148;
inline constexpr std::size_t kTarChecksumDigits = 6;
inline constexpr std::size_t kTarChecksumLength = 8;

/// The path in the name field, up to a NUL or the end of the field. Borrows from the header.
std::string_view tarNameField(ByteView header);

/// The part of the path after the last slash.
std::string tarMemberName(ByteView header);

/// Fill the checksum field with spaces and return the sum of the header bytes.
/// Each format writes the octal digits with its own padding.
std::size_t prepareTarChecksum(std::span<std::uint8_t> header);

/// The content size given in a tar header.
std::size_t tarContentSize(ByteView header);

struct TarMember {
  std::string name;  // without the directory
  ByteView bytes;    // the header, the content and the padding, verbatim
};

struct TarArchive {
  Array<TarMember> members;
  ByteView rest;  // the end-of-archive area, verbatim
};

/// The parts point into `input`. Returns nothing if it is not a tar.
std::optional<TarArchive> parseTar(ByteView input);

/// Inverse of parseTar().
Bytes buildTar(const TarArchive& archive);

}  // namespace silpack
