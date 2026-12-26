#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "core/bytes.h"
#include "core/input/followers.h"

namespace silpack {

// The input up to the current position, and what can be said about it without knowing what
// kind of file it is.
class History {
 public:
  void next(std::uint8_t byte);

  const Bytes& bytes() const { return bytes_; }
  /// The last eight bytes; the latest is lowest.
  std::uint64_t lastBytes() const { return lastBytes_; }
  /// Hash of the last `count` bytes.
  std::uint64_t hashOfLast(std::size_t count) const { return hashOfEnd(bytes_, count); }
  static std::uint64_t hashOfEnd(const Bytes& bytes, std::size_t count);

  /// Bytes since the last line break, and the length of the line before.
  std::size_t column() const { return column_; }
  std::size_t previousColumn() const { return previousColumn_; }

  /// Hash of the current run of letters, digits and underscores: 0 is the one being read
  /// (or 0 between runs), 1 and 2 are the finished ones before it.
  std::uint64_t token(std::size_t age) const { return tokens_[age]; }

  const Followers& followers() const { return followers_; }

 private:
  void updateTokens(std::uint8_t byte);

  Bytes bytes_;
  std::uint64_t lastBytes_ = 0;
  std::size_t column_ = 0;
  std::size_t previousColumn_ = 0;
  std::array<std::uint64_t, 3> tokens_{};
  Followers followers_;
};

}  // namespace silpack
