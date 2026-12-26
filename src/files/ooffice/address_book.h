#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/bytes.h"
#include "files/ooffice/pe_image.h"

namespace silpack::ooffice {

// Knows what is stored outside the code, and which of it the code has mentioned. The compiler
// put things there about in the order in which the code mentions them, so what is mentioned for the
// first time is likely to be one of the next few things after the last such one.
class AddressBook {
 public:
  // Something that the code may mention next.
  struct Entry {
    std::uint32_t address = 0;   // with the image base
    std::uint32_t region = 0;    // which part of the program it is in
    std::int32_t step = 0;       // how many things away from the last one: 1 is the next
    std::uint32_t distance = 0;  // the same in bytes
    std::uint32_t content = 0;   // the first bytes there
    std::uint32_t lastStep = 0;  // how far it was from the last new thing to the one before
    bool isMentioned = false;
  };

  /// `outline` is the image, with any number that looks like an address in the place of pointers.
  AddressBook(const PeImage& layout, ByteView outline);

  /// Finds likely addresses for an instruction of a certain kind.
  void findNext(std::uint64_t kind);
  const std::vector<Entry>& next() const { return next_; }

  /// Notes that an instruction of that kind mentions an address, or any other number.
  void mention(std::uint32_t address, std::uint64_t kind);

  /// All addresses outside the code that the code has mentioned.
  const std::unordered_set<std::uint32_t>& mentioned() const { return mentioned_; }

 private:
  // A part of the program, by addresses without the image base.
  struct Region {
    std::uint32_t start = 0;
    std::uint32_t end = 0;
    bool isStored = false;              // or else all zeros in the beginning, and not in the file
    std::vector<std::uint32_t> things;  // where they seem to start
    std::uint32_t last = 0;             // the last one that was mentioned for the first time
    std::uint32_t lastStep = 0;
  };

  void addAround(std::uint32_t region, std::uint32_t last, bool isSameKind);
  bool startsSomething(const Region& region, std::uint32_t address) const;

  const PeImage& layout_;
  ByteView outline_;
  std::vector<Region> regions_;
  std::unordered_set<std::uint32_t> mentioned_;
  std::unordered_map<std::uint64_t, std::uint32_t> lastOfKind_;
  std::vector<Entry> next_;
};

}  // namespace silpack::ooffice
