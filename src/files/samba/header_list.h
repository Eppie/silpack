#pragma once

#include <cstddef>
#include <cstdint>

#include "core/array.h"
#include "core/bytes.h"
#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"

namespace silpack::samba {

// The headers of all files in a tar, taken apart.
struct HeaderList {
  struct Numbers {
    std::uint64_t mode = 0;
    std::uint64_t size = 0;
    std::uint64_t time = 0;  // when the file was last changed, in seconds since 1970
  };

  Bytes first;  // the whole first header; the others only differ in their names and numbers
  Bytes names;  // a line for each file, with its name in its folder, after a < for each folder that it is not
                // in anymore
  Array<Numbers> numbers;
};

HeaderList splitHeaders(ByteView headers);
/// Gives back the headers, if they are like those in `samba`.
Bytes joinHeaders(const HeaderList& list);

/// Codes the numbers, in either direction. `list` must have its names, and the right number
/// of numbers.
void codeNumbers(SymbolCoder& coder, HeaderList& list);

}  // namespace silpack::samba
