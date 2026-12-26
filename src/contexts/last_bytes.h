#pragma once

#include <cstdint>
#include <optional>

#include "context.h"

namespace xmlpack {

/// The last `count` bytes, whatever they are. `count` must be in [1, 8].
class LastBytes final : public Context {
 public:
  explicit LastBytes(int count) : mask_(~std::uint64_t{0} >> (64 - 8 * count)) {}

  std::optional<std::uint64_t> next(std::uint8_t byte) override {
    recent_ = (recent_ << 8) | byte;
    return recent_ & mask_;
  }

 private:
  std::uint64_t mask_;
  std::uint64_t recent_ = 0;  // most recent byte in the low bits
};

}  // namespace xmlpack
