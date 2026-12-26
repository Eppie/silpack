#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "core/bytes.h"

namespace silpack::osdb {

inline constexpr std::size_t kRows = 100000;
inline constexpr std::size_t kColumns = 9;
inline constexpr std::size_t kTexts = 100;  // how many different names there are, and addresses

// The table `hundred` of the Open Source Database Benchmark, as a MySQL data file.
//
// Its contents look random, but a program made them. Each column is a list of evenly spaced
// numbers, or of texts made from such numbers, that was then shuffled. Both the texts and the
// shuffles come from the "minimal standard" random number generator, x = 16807 * x mod 2^31 - 1.
// So the whole table follows from where the generator was when it shuffled each column, and from
// the lengths of the addresses.
struct Recipe {
  std::array<std::uint32_t, kColumns> states{};  // the first number of each shuffle
  std::array<std::uint8_t, kTexts> addressLengths{};
};

/// Works out the recipe of a table, or nothing if the input is not exactly such a table.
std::optional<Recipe> findRecipe(ByteView input);

Bytes makeTable(const Recipe& recipe);

}  // namespace silpack::osdb
