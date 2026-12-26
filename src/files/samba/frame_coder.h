#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/bytes.h"
#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"

namespace silpack::samba {

// Codes the frames of GIF files (see Gif), in either direction. They mostly consist of a
// palette. In almost all files, that is a list of the shades of gray that the picture uses,
// in the order of the hash table that they were collected in, followed by leftovers from
// whatever the memory was used for before.
class FrameCoder {
 public:
  explicit FrameCoder(SymbolCoder& coder) : coder_(coder) {}
  void code(Bytes& frame);

 private:
  void codeBytes(std::span<std::uint8_t> bytes, std::uint64_t part);
  void codePalette(std::span<std::uint8_t> palette);

  SymbolCoder& coder_;
  NumberModel sizes_;
  SymbolModel bytes_{{.bits = 8, .contexts = 3, .tableBits = 14}};
  SymbolModel isUsed_{{.bits = 1, .contexts = 6, .tableBits = 14}};
  SymbolModel leftovers_{{.bits = 8, .contexts = 4, .tableBits = 14}};
  std::array<std::array<std::uint8_t, 256>, 2> lastBytes_{};  // of earlier frames, by part
  std::array<std::uint8_t, 256> wasUsed_{};                   // by shade: a bit for each earlier palette, the last one lowest
  Bytes lastLeftovers_;                                       // the latest at each place
};

}  // namespace silpack::samba
