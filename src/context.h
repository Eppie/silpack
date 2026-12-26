#pragma once

#include <cstdint>

namespace xmlpack {

// Decides what a prediction is based on, by boiling everything seen so far down to one
// number. Positions with the same number are treated as the same situation and share
// statistics.
class Context {
 public:
  virtual ~Context() = default;

  /// Takes in the byte just completed and returns the context for the next one.
  virtual std::uint64_t next(std::uint8_t byte) = 0;
};

}  // namespace xmlpack
