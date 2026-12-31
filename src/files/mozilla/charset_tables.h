#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

#include "core/array.h"
#include "core/bytes.h"
#include "core/symbols/symbol_coder.h"

namespace silpack::mozilla {

// A table that converts between Unicode and another character set. It has a list of ranges of
// characters. Each range either maps to a range of the same size, or to a list of values.
struct CharsetTable {
  std::size_t before = 0;  // how many other bytes come between the previous table and this one
  Bytes bytes;
};

/// Removes all such tables from a series of bytes.
Array<CharsetTable> takeCharsetTables(Bytes& bytes);

/// Inverse of takeCharsetTables().
void putCharsetTables(Bytes& bytes, const Array<CharsetTable>& tables);

/// The flat, two-byte-to-Unicode lookup tables implied by the compressed maps.
/// Train the constants model on them so that only differences cost space.
Bytes reverseGrids(const Array<CharsetTable>& tables);

/// Encode frequency ranks by character order and the GBK extension by its base table.
/// Both transforms are undone before the data is put back in the libraries.
void prepareData(Bytes& data);
void restoreData(Bytes& data);

// Codes tables in either direction. Most of them come in pairs that are inverse to each other, so
// that the second one follows from the first.
class CharsetCoder {
 public:
  explicit CharsetCoder(SymbolCoder& coder);
  ~CharsetCoder();

  void code(Array<CharsetTable>& tables);

 private:
  struct Models;

  SymbolCoder& coder_;
  std::unique_ptr<Models> models_;
};

}  // namespace silpack::mozilla
