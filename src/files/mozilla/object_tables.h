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

// The tables with which the loader ties a library to others: symbols, and the slots of the
// global offset table.
class ObjectTables {
 public:
  static constexpr std::size_t kSymbolSize = 24;
  static constexpr std::size_t kRelocationSize = 16;

  /// Returns nothing if anything in the tables points outside of them.
  static std::optional<ObjectTables> read(ByteView contents, const ObjectLayout& layout);

  std::size_t symbolCount() const { return names_.size(); }

  // Two sections follow from the others.

  /// The hash table over all names.
  Bytes makeHashSection(std::size_t size) const;
  /// For each symbol: a hash of its name, and its first relocation.
  Bytes makeSymbolHashSection(ByteView relocations, std::size_t size) const;

  std::vector<GlobalSlot> slots(ByteView offsetTable, NameNumbers& numbers) const;

 private:
  std::vector<std::string_view> names_;  // of the symbols
  std::vector<std::uint32_t> hashes_;    // of the names
  std::size_t localSlots_ = 0;           // slots without a symbol, which come first
  std::size_t firstInTable_ = 0;         // the first symbol with a slot. All those after it have one too.
};

}  // namespace silpack::mozilla
