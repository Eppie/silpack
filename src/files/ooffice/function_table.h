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

  // How a function came up first.
  enum class Use : std::uint8_t {
    kCall,
    kImport,   // it is called, but only jumps to a function of another program
    kAddress,  // its address is stored somewhere
  };
  static constexpr std::size_t kUses = 3;

  struct Function {
    std::uint32_t address = 0;
    bool isPlaced = false;      // whether the address is known
    bool isReferenced = false;  // whether anything has called it
    Use use = Use::kCall;
    std::uint32_t number = 0;        // to name it by; below 2^16
    int popped = kUnknown;           // see Machine::execute()
    bool usesObject = false;         // whether it seems to expect an object in ecx
    std::uint32_t references = 0;    // how many calls there were
    std::uint32_t firstCaller = 0;   // where the function starts that called it first
    bool isGivenObject = false;      // whether that call had something in ecx
    std::vector<Reference> waiting;  // to be filled in once the address is known
  };

  Function& operator[](Id id) { return functions_[id]; }
  const Function& operator[](Id id) const { return functions_[id]; }
  std::size_t size() const { return functions_.size(); }
  /// The function with a number, or nothing. The lowest numbers are free for other uses. Those of
  /// imports start with a 1 bit, because it is easy to predict whether one is called.
  std::optional<Id> named(std::uint32_t number) const;
  static constexpr std::uint32_t kFirstNumber = 8;
  static constexpr std::uint32_t kFirstImport = 1 << 15;
  /// Whether the numbers have run out.
  bool isFull() const { return names_[0].size() >= kMostNames || names_[1].size() >= kMostNames; }

  /// The function at an address. The decompressor does not know those waited for.
  std::optional<Id> find(std::uint32_t address) const {
    const auto found = ids_.find(address);
    return found == ids_.end() ? std::nullopt : std::optional(found->second);
  }

  /// Adds a function that has been reached, or whose address is known for another reason.
  /// If it is not `isListed`, it does not show up among those that were never referenced.
  Id add(std::uint32_t address, bool isListed = true);
  /// Adds a function that is further ahead. Only the compressor knows the address.
  Id addAhead(std::optional<std::uint32_t> address, Use use);
  /// Settles the address of a function that was waited for.
  void place(Id id, std::uint32_t address);
  /// Notes a call to it.
  void reference(Id id);

  /// Waited for, latest last.
  const std::vector<Id>& ahead(Use use) const { return ahead_[static_cast<std::size_t>(use)]; }
  /// Reached but never referenced, latest last.
  const std::vector<Id>& unreferenced() const { return unreferenced_; }

 private:
  static constexpr std::size_t kMostNames = kFirstImport - kFirstNumber;

  Id append(Function function);

  std::vector<Function> functions_;
  std::array<std::vector<Id>, 2> names_;  // by number: imports are apart
  std::unordered_map<std::uint32_t, Id> ids_;
  std::array<std::vector<Id>, kUses> ahead_;
  std::vector<Id> unreferenced_;
};

}  // namespace silpack::ooffice
