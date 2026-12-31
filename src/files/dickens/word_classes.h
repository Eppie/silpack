#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace silpack::dickens {

/// Sorts words into classes of words that occur in similar places, by the words that come
/// before and after them. `words` is the text as a series of word numbers below `vocabulary`.
/// The `singles` most common words get classes of their own, numbered from `classes` on.
/// The last two groups below those collect words seen twice and once, respectively.
/// The number of groups must be positive.
/// Returns the class of each word number.
std::vector<std::uint8_t> clusterWordsByExchange(const std::vector<std::uint32_t>& words,
                                                 std::size_t vocabulary, std::size_t classes,
                                                 std::size_t singles);

}  // namespace silpack::dickens
