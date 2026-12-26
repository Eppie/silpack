#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "bytes.h"

// Splitting the input into its individual XML files. The Silesia `xml` file is a GNU
// tar of 21 regular files whose padding and end-of-archive blocks are all zeros.
//
// NOT IMPLEMENTED: declarations only. See "Planned stages" in README.md.
namespace xmlpack {

struct TarMember {
  std::string name;
  Bytes header;   // the 512-byte tar header, verbatim
  Bytes content;  // file data, without the zero padding after it
};

struct TarArchive {
  std::vector<TarMember> members;
  std::size_t trailingZeros = 0;  // size of the end-of-archive area
};

TarArchive parseTar(ByteView input);

/// Inverse of parseTar().
Bytes buildTar(const TarArchive& archive);

}  // namespace xmlpack
