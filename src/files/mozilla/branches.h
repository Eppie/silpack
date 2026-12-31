#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "core/array.h"
#include "core/map.h"
#include "core/symbols/context_mixing_symbol_model.h"

namespace silpack::mozilla {

struct CodeSection;

// Direct calls use a library-local procedure number. A call can introduce
// a procedure before its address is known and use that number again.
class CallTargets {
 public:
  static constexpr std::uint32_t kNew = 0, kUncalled = 1, kFirstRank = 2, kElsewhere = 255;

  struct Call {
    std::uint64_t start;   // encoder's address for a procedure still to come
    std::uint32_t choice;  // special code or rank among recently called procedures
    std::uint32_t age;     // for kUncalled, counted from the latest
    std::uint32_t entry;   // in pairs of instructions, relative to the start
  };

  void beginLibrary();
  std::size_t previous() const { return called_.empty() ? 0 : called_.front(); }
  std::size_t called() const { return called_.size(); }
  std::size_t uncalled() const { return uncalled_.size(); }
  std::size_t coming() const { return coming_.size(); }

  Call describe(std::span<const std::uint64_t> procedures, std::uint64_t address,
                std::uint32_t distance) const;
  Hint hint(std::size_t guess, std::uint64_t situation) const;
  // Select by the decoded choice and move this procedure to the front.
  std::size_t select(const Call& call, std::span<const std::uint64_t> situations);
  std::uint32_t previousEntry(std::size_t number) const { return callees_[number].entry; }
  // Remember the entry used and return its displacement. For a forward
  // call, beginProcedure supplies the rest of the displacement later.
  std::uint32_t recordCall(std::size_t number, std::uint32_t entry, std::uint64_t address, std::size_t index);

  // The choice at a procedure boundary is one-based, newest first. Zero
  // introduces a procedure without any earlier calls.
  std::uint32_t choiceAt(std::uint64_t address) const;
  bool beginProcedure(std::uint32_t choice, std::uint64_t address, CodeSection& section);

 private:
  static constexpr std::uint32_t kMaxRank = kElsewhere - kFirstRank - 1;
  // A procedure that code in the same library may call directly.
  struct Callee {
    std::uint64_t address = 0;
    std::uint32_t entry = 0;   // previous entry code plus one, or zero before any call
    bool isComing = false;     // then the address is not known yet
    Array<std::size_t> calls;  // those that have to be completed when it is
  };

  // Procedures are numbered in the order in which they turn up. Number 0 is not used.
  Array<Callee> callees_;
  Array<std::size_t> called_;                        // those called before, the latest first
  Array<std::size_t> uncalled_;                      // those not called yet, in order
  Array<std::size_t> coming_;                        // those that calls refer to, but that have not come up
  HashMap<std::uint64_t, std::size_t> calleeAfter_;  // by situation
};

}  // namespace silpack::mozilla
