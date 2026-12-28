#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <span>

#include "files/ooffice/code_listing.h"

namespace silpack::ooffice {

// A forward jump can name the instruction it reaches before its byte
// address is known. Only the encoder has the listing. Both sides fill in the
// displacement, of 1 or 4 bytes, when they reach that instruction.
class ForwardBranches {
 public:
  static constexpr std::int32_t kByteDistance = 127;  // escape, followed by the original displacement

  static std::int32_t instructionCount(const CodeListing& listing, std::uint32_t next, std::uint32_t target) {
    using Kind = CodeListing::Item::Kind;
    if (target <= next) return kByteDistance;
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

  void remember(std::uint32_t instruction, std::uint32_t next, unsigned width) {
    pending_.emplace(instruction, Patch{next, width});
  }

  void resolve(std::uint32_t instruction, std::uint32_t position, std::span<std::uint8_t> image) {
    while (!pending_.empty() && pending_.begin()->first == instruction) {
      const auto [next, width] = pending_.begin()->second;
      for (unsigned i = 0; i < width; ++i)
        image[next - width + i] = static_cast<std::uint8_t>((position - next) >> (8 * i));
      pending_.erase(pending_.begin());
    }
  }

 private:
  struct Patch {
    std::uint32_t next;
    unsigned width;
  };
  std::multimap<std::uint32_t, Patch> pending_;
};

}  // namespace silpack::ooffice
