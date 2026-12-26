#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <unordered_map>
#include <vector>

#include "core/bytes.h"
#include "files/ooffice/code_listing.h"

namespace silpack::ooffice {

// Finds out how many bytes of arguments every call removes from the stack, which is up to the
// function that is called. Many of those are not in this program. But a function has to return with
// the stack as it was, and all jumps to a place have to agree on the depth of the stack.
// Each such fact is an equation about the calls on the way. Solving the easy ones first makes
// others easy. Where they contradict each other, the majority wins.
//
// Only the compressor does this. It passes on the results.
class StackAnalysis {
 public:
  StackAnalysis(ByteView image, std::uint32_t base, const CodeListing& listing);

  /// For a function by its address, or for an indirect call by the position of the call. As for
  /// Machine::execute(), or FunctionTable::kUnknown.
  int popped(std::uint32_t place) const;

 private:
  // The depth of the stack: a number, minus whatever some calls remove.
  struct Depth {
    std::int32_t known = 0;
    std::vector<std::uint32_t> calls;
    bool isLost = false;
  };

  void readReturns(ByteView image, const CodeListing& listing);
  void walk(ByteView image, std::uint32_t base, const CodeListing& listing);
  void simplify(Depth& depth) const;
  /// Learns from two depths that have to be the same.
  void equate(const Depth& a, const Depth& b);
  void vote(std::uint32_t place, std::int32_t total, int times);
  void countVotes(int needed);

  std::unordered_map<std::uint32_t, int> popped_;
  std::unordered_map<std::uint32_t, int> certain_;  // from the functions themselves
  std::unordered_map<std::uint32_t, std::map<int, int>> votes_;
};

}  // namespace silpack::ooffice
