#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"
#include "core/symbols/symbol_model.h"
#include "files/mozilla/mozilla_package.h"

namespace silpack::mozilla {

// Codes everything in a package but the contents of the files, in either direction. To
// decode, start from an empty package. The files come out with contents of the right size.
class ManifestCoder {
 public:
  explicit ManifestCoder(SymbolCoder& coder) : coder_(coder) {}

  // The tar size bounds physical storage. The decoder limit bounds the
  // extracted contents and, separately, the arrays of manifest records.
  void code(MozillaPackage& package, std::size_t tarSize);

 private:
  void codeEntry(TarEntry& entry);
  void codeMember(ZipMember& member);
  std::size_t codeFileSize(File& file, std::size_t limit);
  void codeName(std::string& name, std::size_t limit);
  /// `about` says what kind of number it is.
  std::size_t codeNumber(std::size_t value, std::uint64_t about, std::size_t limit);
  /// The same, relative to an earlier number of the kind.
  void codeTime(std::uint32_t& time, std::uint32_t& previous, std::uint64_t about);

  SymbolCoder& coder_;
  std::size_t tarLeft_ = 0;
  std::size_t expandedLeft_ = 0;
  std::size_t metadataLeft_ = 0;
  bool hasDeflate_ = false;
  std::string previousName_;
  std::uint32_t entryModified_ = 0;
  std::uint32_t memberModified_ = 0;
  std::uint32_t memberAccessed_ = 0;
  SymbolModel letters_{{.bits = 8, .contexts = 6, .tableBits = 18}};
  SymbolModel flags_{{.bits = 4, .contexts = 2}};
  NumberModel numbers_{16};
};

}  // namespace silpack::mozilla
