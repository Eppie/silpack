#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "core/array.h"
#include "core/bytes.h"

// The Silesia file `mozilla` is a tar with the installed program: libraries, zip archives with
// its user interface, and loose files. This takes the tar and the zips apart into plain
// files, and puts them together again.
namespace silpack::mozilla {

/// What is inside a file. Each kind has a model of its own.
enum class Kind { kText, kPicture, kObject, kOther, kInterfaces };
inline constexpr std::size_t kKinds = 5;

struct File {
  std::string name;  // with the path
  Kind kind = Kind::kOther;
  Bytes contents;  // not compressed

  /// The part of the name after the last dot.
  std::string_view extension() const;
  void setContents(ByteView bytes);  // and the kind that goes with them
};

// A file inside a zip.
struct ZipMember {
  File file;
  std::uint32_t modified = 0;  // both are seconds since 1970
  std::uint32_t accessed = 0;
  std::uint32_t hoursBehind = 0;  // of the local time, in which the zip also has the first one
  bool markedAsText = false;
  bool deflated = false;
  Array<std::size_t> blockLengths;  // of the Deflate data, but the last one is left out
};

// A file or a folder inside the tar.
struct TarEntry {
  File file;
  std::uint32_t mode = 0;
  std::uint32_t modified = 0;
  bool isFolder = false;
  bool isZip = false;  // then the contents are left empty
  Array<ZipMember> members;
};

struct MozillaPackage {
  Array<TarEntry> entries;
  std::size_t zerosAtEnd = 0;

  /// All files of a kind, inside zips and outside, with similar ones next to each other.
  /// The order depends on nothing but the names.
  Array<File*> filesOf(Kind kind);
};

/// Returns nothing if the input is anything but a tar with exactly the kind of headers that
/// `mozilla` has.
std::optional<MozillaPackage> unpack(ByteView input);

/// Inverse of unpack().
Bytes pack(const MozillaPackage& package);

}  // namespace silpack::mozilla
