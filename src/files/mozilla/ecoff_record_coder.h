#pragma once

#include <cstdint>
#include <span>
#include <unordered_map>

#include "core/bytes.h"
#include "core/symbols/context_mixing_symbol_model.h"
#include "core/symbols/symbol_coder.h"

namespace silpack::mozilla {

// Codes small tables of which every library has one, byte by byte. They are much like those of the
// library before.
class EcoffRecordCoder {
 public:
  explicit EcoffRecordCoder(SymbolCoder& coder);

  /// `about` says which table it is.
  void code(std::span<std::uint8_t> bytes, std::uint64_t about);

 private:
  SymbolCoder& coder_;
  ContextMixingSymbolModel model_;
  std::unordered_map<std::uint64_t, Bytes> previous_;  // by table
};

}  // namespace silpack::mozilla
