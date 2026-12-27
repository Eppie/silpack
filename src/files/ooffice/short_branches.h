#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <span>

#include "files/ooffice/code_listing.h"

namespace silpack::ooffice {

// A short forward jump can name the instruction it reaches before its byte
// address is known. Only the encoder has the listing. Both sides fill in the
// displacement byte when they reach that instruction.
class ShortBranches {
 public:
  static constexpr std::int32_t kByteDistance = 127;  // escape, followed by the original byte

  static std::int32_t instructionCount(const CodeListing& listing, std::uint32_t next, std::uint32_t target) {
    using Kind = CodeListing::Item::Kind;
    const auto& items = listing.items;
    const auto first = std::lower_bound(items.begin(), items.end(), next, [](const auto& entry, auto pos) {
      return entry.instruction.position < pos;
    });
    if (first == items.end() || first->instruction.position != next) return kByteDistance;
    for (auto i = first; i != items.end() && i->kind == Kind::kInstruction; ++i) {
      if (i->instruction.position == target) return static_cast<std::int32_t>(i - first);
      if (i->instruction.position > target) break;
    }
    return kByteDistance;
  }

  void remember(std::uint32_t instruction, std::uint32_t next) { pending_.emplace(instruction, next); }

  void resolve(std::uint32_t instruction, std::uint32_t position, std::span<std::uint8_t> image) {
    while (!pending_.empty() && pending_.begin()->first == instruction) {
      const auto next = pending_.begin()->second;
      image[next - 1] = static_cast<std::uint8_t>(position - next);
      pending_.erase(pending_.begin());
    }
  }

 private:
  std::multimap<std::uint32_t, std::uint32_t> pending_;
};

}  // namespace silpack::ooffice
