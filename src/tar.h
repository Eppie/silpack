#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "bytes.h"

// Splitting the input into its individual XML files. The Silesia `xml` file is a GNU
// tar of 21 regular files.
namespace xmlpack {

inline constexpr std::size_t kTarBlock = 512;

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

}  // namespace xmlpack
