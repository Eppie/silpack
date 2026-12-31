#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>

#include "core/bytes.h"

namespace silpack::osdb {

inline constexpr std::size_t kRows = 100000;
inline constexpr std::size_t kColumns = 9;
inline constexpr std::size_t kTexts = 100;  // how many different names there are, and addresses
inline constexpr std::size_t kMaxAddress = 80;
inline constexpr std::string_view kFirstAddress = "SILICON VALLEY";

// The table `hundred` of the Open Source Database Benchmark, as a MySQL data file.
//
// Its contents look random, but a program made them. Each column is a list of evenly spaced
// numbers, or of texts made from such numbers, that was then shuffled. Both the texts and the
// shuffles come from the "minimal standard" random number generator, x = 16807 * x mod 2^31 - 1.
// So the whole table follows from where the generator was when it shuffled each column, and from
// the lengths of the addresses.
struct TableParameters {
  std::array<std::uint32_t, kColumns> states{};  // the first number of each shuffle
  std::array<std::uint8_t, kTexts> addressLengths{};
};

/// Infers the parameters of a table, or nothing if the input is not exactly such a table.
std::optional<TableParameters> findTableParameters(ByteView input);

Bytes makeTable(const TableParameters& parameters,
                std::size_t limit = std::numeric_limits<std::size_t>::max());

}  // namespace silpack::osdb
