#include "core/symbols/number_model.h"

#include <algorithm>
#include <bit>
#include <limits>
#include <stdexcept>
#include <utility>

#include "core/hash.h"

namespace silpack {

std::int64_t NumberModel::code(SymbolCoder& coder, std::int64_t value, std::uint64_t context1,
                               std::uint64_t context2) {
  if (value == std::numeric_limits<std::int64_t>::min())
    throw std::out_of_range("number too large to encode");
  const auto magnitude = static_cast<std::uint64_t>(value < 0 ? -value : value);
  const auto length = static_cast<std::uint32_t>(std::bit_width(magnitude));
  const std::uint32_t size =
      coder.code(size_, length * 2 + (value < 0), {context1, context2, hashOf({context1, context2})});

  if (size == 1) throw std::runtime_error("negative zero in number stream");

  // The top bit is always 1. The rest follows in groups of up to 8 bits, highest first.
  std::uint64_t result = size / 2 > 0 ? 1 : 0;
  int left = static_cast<int>(size / 2) - 1;
  while (left > 0) {
    const int count = left % 8 == 0 ? 8 : left % 8;
    left -= count;
    const auto group = static_cast<std::uint32_t>(magnitude >> left & ((1u << count) - 1));
    const auto digit = coder.code(digits_, group, {hashOf({size, result}), hashOf({size, result, context1})});
    if (digit >= (1u << count)) throw std::runtime_error("invalid number prefix");
    result = (result << count) | digit;
  }
  return size % 2 ? -static_cast<std::int64_t>(result) : static_cast<std::int64_t>(result);
}

std::size_t NumberModel::codeBounded(SymbolCoder& coder, std::size_t value, std::size_t maximum,
                                     std::uint64_t context1, std::uint64_t context2) {
  if (!std::in_range<std::int64_t>(value)) throw std::length_error("number too large to encode");
  const auto result = code(coder, static_cast<std::int64_t>(value), context1, context2);
  if (result < 0 || std::cmp_greater(result, maximum)) throw std::runtime_error("number outside allowed range");
  return static_cast<std::size_t>(result);
}

}  // namespace silpack
