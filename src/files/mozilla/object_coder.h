#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <future>
#include <span>
#include <vector>

#include "core/bytes.h"
#include "core/symbols/symbol_coder.h"
#include "files/mozilla/library.h"
#include "files/mozilla/mozilla_package.h"

namespace silpack::mozilla {

/// Whether a file is a program or library with everything where ObjectCoder expects it.
bool isObject(ByteView contents);

// Codes programs and libraries in several stages. Each stage may use everything that the stages
// before it have coded. To compress, every stage can start from the complete files, so that all of
// them can run at the same time. When decompressing, a library can proceed to the next
// stage as soon as its own data are available.
class ObjectCoder {
 public:
  /// Keeps a copy of the contents.
  explicit ObjectCoder(const std::vector<File*>& files);

  /// Reads everything that is known from complete files. Only to compress, before any stage.
  void readLibraries();

  // Two kinds of sections have models of their own. They are coded first, one after the other.

  /// The names of all symbols.
  Bytes takeNames() const { return takeSections(".dynstr"); }
  /// Strings and other constants.
  Bytes takeConstants() const { return takeSections(".rconst"); }

  /// The headers and the symbols, but not the addresses of procedures. When decoding, fill
  /// in the names of each library and signal as soon as its symbols can be used.
  using ReadNames = std::function<void(std::span<std::uint8_t>)>;
  void codeSymbols(SymbolCoder& coder, const ReadNames& readNames = {},
                   std::span<std::promise<void>> ready = {});
  /// The machine code and what follows from it. Wait for each library's symbols if necessary.
  void codeInstructions(SymbolCoder& coder, std::span<std::future<void>> symbols = {});
  /// Only to decompress, after codeSymbols().
  void putConstants(ByteView constants);
  /// All pointers and the tables that belong to them. Needs the constants.
  void codePointers(SymbolCoder& coder);

  /// Data that is not known after these stages.
  Bytes takeRest() const;
  void putRest(ByteView rest);

  void moveTo(const std::vector<File*>& files);

 private:
  struct Object {
    Bytes contents;
    Library library;
  };

  Bytes takeSections(const char* name) const;
  /// Returns the relocations of each file, in the order that they had before they were sorted.
  std::vector<LinkOrder> findOrders() const;

  std::vector<Object> objects_;
};

}  // namespace silpack::mozilla
