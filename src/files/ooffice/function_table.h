#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace silpack::ooffice {

// The functions that have come up so far, numbered in order of appearance. A function can be
// called before it is reached. Its address is not coded then: the call only says that this is
// a new function further ahead. When a function starts later on, the coder says whether it is one
// of those that were waited for, which takes much less than an address.
class FunctionTable {
 public:
  using Id = std::uint32_t;

  static constexpr int kUnknown = -2;

  // A field in the program that holds the address of a function, or the distance to it.
  struct Reference {
    std::uint32_t position = 0;
    bool isDistance = false;
  };

  struct Function {
    std::uint32_t address = 0;
    bool isPlaced = false;           // whether the address is known
    bool isReferenced = false;       // whether anything has called it
    bool isImport = false;           // whether it only jumps to a function of another program
    int popped = kUnknown;           // see Machine::execute()
    std::vector<Reference> waiting;  // to be filled in once the address is known
  };

  Function& operator[](Id id) { return functions_[id]; }
  const Function& operator[](Id id) const { return functions_[id]; }
  std::size_t size() const { return functions_.size(); }
  /// There is no room for more than this.
  static constexpr std::size_t kMaxFunctions = 65000;
  bool isFull() const { return functions_.size() >= kMaxFunctions; }

  /// The function at an address. The decompressor does not know those waited for.
  std::optional<Id> find(std::uint32_t address) const {
    const auto found = ids_.find(address);
    return found == ids_.end() ? std::nullopt : std::optional(found->second);
  }

  /// Adds a function that has been reached, or whose address is known for another reason.
  Id add(std::uint32_t address);
  /// Adds a function that is further ahead. Only the compressor knows the address.
  Id addAhead(std::optional<std::uint32_t> address, bool isImport);
  /// Settles the address of a function that was waited for.
  void place(Id id, std::uint32_t address);
  /// Notes a call to it.
  void reference(Id id);

  /// Waited for, latest last.
  const std::vector<Id>& ahead(bool isImport) const { return ahead_[isImport]; }
  /// Reached but never referenced, latest last.
  const std::vector<Id>& unreferenced() const { return unreferenced_; }

 private:
  std::vector<Function> functions_;
  std::unordered_map<std::uint32_t, Id> ids_;
  std::array<std::vector<Id>, 2> ahead_;
  std::vector<Id> unreferenced_;
};

}  // namespace silpack::ooffice
