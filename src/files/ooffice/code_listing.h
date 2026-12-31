#pragma once

#include <cstdint>
#include <unordered_map>
#include <unordered_set>

#include "core/array.h"
#include "core/x86/instruction.h"

namespace silpack::ooffice {

// What a dry run over the code finds. Only the compressor has this.
struct CodeListing {
  struct Item {
    enum class Kind : std::uint8_t { kInstruction, kPadding, kTable };
    Kind kind = Kind::kInstruction;
    x86::Instruction instruction;  // of the others, only the position counts
    bool startsFunction = false;
  };

  Array<Item> items;
  std::unordered_set<std::uint32_t> functions;  // where they start

  struct Table {
    std::uint32_t size = 0;
    bool isAtEnd = false;  // whether the function seemed to be complete before it
  };
  std::unordered_map<std::uint32_t, Table> tables;  // by position
};

}  // namespace silpack::ooffice
