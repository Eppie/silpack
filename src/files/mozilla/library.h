#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "core/bytes.h"
#include "files/mozilla/code_coder.h"
#include "files/mozilla/link_order.h"
#include "files/mozilla/object_file.h"

namespace silpack::mozilla {

/// Numbers names in the order in which they turn up.
class NameNumbers {
 public:
  std::uint32_t of(std::string_view name) {
    return numbers_.try_emplace(std::string(name), static_cast<std::uint32_t>(numbers_.size())).first->second;
  }

 private:
  std::unordered_map<std::string, std::uint32_t> numbers_;
};

// A name that a library offers to others, or needs from them.
struct Symbol {
  std::uint32_t name = 0;   // a number that is the same for the same name in all libraries
  std::uint64_t value = 0;  // usually an address
  std::uint32_t size = 0;
  std::uint32_t kind = 0;
  std::uint32_t section = 0;  // a special number, or 0 if the symbol is not in this library

  bool isProcedure() const { return section == 0xFF01 && (kind == 0x12 || kind == 0x22); }
};

// What the tables of a program or library say. It can be read in steps, as the tables become
// known. All tables are in the byte order of the processor, lowest byte first.
struct Library {
  static constexpr std::size_t kSymbolSize = 24;
  static constexpr std::size_t kRelocationSize = 16;
  static constexpr std::size_t kProcedureSize = 8;

  ObjectLayout layout;
  std::vector<Symbol> symbols;
  std::vector<std::string_view> names;    // of the symbols, inside the contents
  std::vector<std::uint64_t> procedures;  // where those in .text start, in order

  // The global offset table has two parts: the first one is for what the code uses, the second one
  // for what only data refers to. Each part has some slots without a symbol, and then a row of
  // symbols.
  struct SlotRow {
    std::size_t firstSlot = 0;
    std::size_t firstSymbol = 0;
  };
  std::vector<SlotRow> slotRows;

  /// Reads everything but the procedures. Returns whether all of it makes sense.
  bool readSymbols(ByteView contents, NameNumbers& numbers);
  void readProcedures(ByteView contents);
  std::vector<Relocation> readRelocations(ByteView contents) const;
  /// Returns the number of the symbol that a slot is for, or nothing.
  std::optional<std::size_t> symbolOfSlot(std::size_t slot) const;

  // Two sections follow from the others.

  /// The hash table over all names.
  Bytes makeHashSection() const;
  /// For each symbol: a hash of its name, and its first relocation.
  Bytes makeSymbolHashSection(ByteView relocations) const;
};

/// The contents of a section, or nothing if there is none with that name.
ByteView sectionBytes(ByteView contents, const ObjectLayout& layout, std::string_view name);

/// Everything about the code of a library. `numbers` is for the names of slots only.
CodeSection readCode(ByteView contents, const Library& library, NameNumbers& numbers);

}  // namespace silpack::mozilla
