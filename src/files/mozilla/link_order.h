#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace silpack::mozilla {

// A place in a library that the loader has to adjust.
struct Relocation {
  std::uint64_t place = 0;
  std::uint32_t symbol = 0;  // what the place refers to
  std::uint32_t type = 0;
  std::uint32_t unused = 0;   // whatever happened to be in memory
  std::uint32_t section = 0;  // the number of the section that the place is in
  std::uint64_t value = 0;    // what is there now
};

/// Sorts by symbol, exactly like the linker did. It used the quicksort of early UNIX systems,
/// which leaves places with the same symbol in an order that looks random but is not.
void sortLikeLinker(std::span<Relocation> relocations);

/// Finds an order that sortLikeLinker turns into `sorted`, which must be sorted by symbol. The
/// linker went through its input files one by one, and through the sections of each. So there is an
/// order in which the places ascend within each section. This looks for it, and comes close if it
/// does not find it. The result is always correct, but it takes less space if it is regular.
std::vector<Relocation> findLinkOrder(std::span<const Relocation> sorted);

}  // namespace silpack::mozilla
