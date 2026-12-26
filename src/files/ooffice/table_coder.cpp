#include "files/ooffice/table_coder.h"

#include <algorithm>

#include "core/hash.h"

namespace silpack::ooffice {

using std::uint64_t;
using Guess = FieldModel::Guess;

TableCoder::TableCoder(FieldCoder& coder)
    : coder_(coder),
      size_({.name = "table size", .sets = {2}, .tableBits = 14}),
      case_({.name = "table case", .sets = {4}, .tableBits = 16}),
      index_({.name = "table index", .sets = {1}, .tableBits = 16}) {}

std::uint32_t TableCoder::codeSize(std::uint32_t size, std::uint32_t expected) {
  std::uint32_t result = 0;
  for (int i = 1; i >= 0; --i) {
    const uint64_t s = hashOf({result, static_cast<uint64_t>(i)});
    Guess guess;
    if (i == 1 || expected >> 8 == result) guess = {static_cast<int>(expected >> (8 * i) & 0xFF), 0};
    result = result << 8 | coder_.code(size_, size >> (8 * i) & 0xFF,
                                       {.contexts = {s, hashOf({s, expected})},
                                        .guesses = {guess},
                                        .sets = {static_cast<std::size_t>(i)}});
  }
  return result;
}

std::uint32_t TableCoder::codeCase(std::uint32_t offset, std::uint32_t function) {
  std::uint32_t result = 0;
  for (int i = 2; i >= 0; --i) {
    const uint64_t s = hashOf({result, static_cast<uint64_t>(i)});
    const auto guess = [&](std::uint32_t value) -> Guess {
      if (value >> (8 * i + 8) != result) return {};
      return {static_cast<int>(value >> (8 * i) & 0xFF), 0};
    };
    result = result << 8 | coder_.code(case_, offset >> (8 * i) & 0xFF,
                                       {.contexts = {s, hashOf({s, last_}), hashOf({s, last_, beforeLast_}),
                                                     hashOf({s, last_ - beforeLast_}), hashOf({s, function}),
                                                     hashOf({s, count_ == 0}), hashOf({s, last_ >> 8}),
                                                     hashOf({s, function, last_})},
                                        .guesses = {guess(last_), guess(beforeLast_)},
                                        .sets = {static_cast<std::size_t>(i)}});
  }
  beforeLast_ = last_;
  last_ = result;
  ++count_;
  return result;
}

std::uint8_t TableCoder::codeIndex(std::uint8_t index) {
  Guess guess;
  if (count_ > 0) guess = {static_cast<int>(std::min(most_ + 1, 255u)), last_ == most_};
  const std::uint32_t result =
      coder_.code(index_, index,
                  {.contexts = {last_, hashOf({last_, beforeLast_}), hashOf({last_, most_}),
                                hashOf({last_ == most_, most_}), hashOf({most_, last_, beforeLast_})},
                   .guesses = {guess},
                   .sets = {0}});
  beforeLast_ = last_;
  last_ = result;
  most_ = std::max(most_, result);
  ++count_;
  return static_cast<std::uint8_t>(result);
}

}  // namespace silpack::ooffice
