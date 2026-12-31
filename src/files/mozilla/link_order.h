#pragma once

#include <cstdint>
#include <span>

#include "core/array.h"

namespace silpack::mozilla {

// A place in a library that the loader has to adjust.
struct Relocation {
  std::uint64_t relocationAddress = 0;
  std::uint32_t symbolIndex = 0;  // what the place refers to
  std::uint32_t type = 0;
  std::uint32_t unused = 0;         // whatever happened to be in memory
  std::uint32_t sectionNumber = 0;  // the number of the section that the place is in
  std::uint64_t value = 0;          // what is there now
};

/// Sorts by symbol, exactly like the linker did. It used the quicksort of early UNIX systems,
/// which leaves places with the same symbol in an order that looks random but is not.
void sortLikeLinker(std::span<Relocation> relocations);

// A guess at the order in which the linker encountered the records. Their
// addresses ascend within each section. Even an imperfect guess gives a way to
// restore the exact input by permuting only records for the same symbol.
struct LinkOrder {
  Array<Relocation> records;
  // The index in records of each entry before sortLikeLinker.
  Array<std::uint32_t> positions;
};

// Section numbers read from the object header. Zero means absent.
struct LinkSections {
  std::uint32_t unwind = 0;
  std::uint32_t smallData = 0;
};

/// The input must be sorted by symbol.
LinkOrder findLinkOrder(std::span<const Relocation> sorted, LinkSections sections = {});

}  // namespace silpack::mozilla
