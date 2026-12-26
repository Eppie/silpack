#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "core/bytes.h"

// Splitting a tar into its files, and putting it back together.
namespace silpack {

inline constexpr std::size_t kTarBlock = 512;
inline constexpr std::size_t kTarNameLength = 100;  // the name is at the start of a header

/// The content size given in a tar header.
std::size_t tarContentSize(ByteView header);

struct TarMember {
  std::string name;  // without the directory
  ByteView bytes;    // the header, the content and the padding, verbatim
};

struct TarArchive {
  std::vector<TarMember> members;
  ByteView rest;  // the end-of-archive area, verbatim
};

/// The parts point into `input`. Returns nothing if it is not a tar.
std::optional<TarArchive> parseTar(ByteView input);

/// Inverse of parseTar().
Bytes buildTar(const TarArchive& archive);

}  // namespace silpack
