#pragma once

#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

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

  std::vector<Item> items;
  std::unordered_set<std::uint32_t> functions;              // where they start
  std::unordered_map<std::uint32_t, std::uint32_t> tables;  // of jumps: position and number of entries
};

}  // namespace silpack::ooffice
