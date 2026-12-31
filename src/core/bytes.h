#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "core/array.h"

namespace silpack {

using Bytes = Array<std::uint8_t>;
using ByteView = std::span<const std::uint8_t>;

// Borrow all bytes, including embedded NULs. The input must outlive the view.
inline std::string_view asText(ByteView bytes) {
  return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

inline void appendText(Bytes& bytes, std::string_view text) {
  bytes.insert(bytes.end(), text.begin(), text.end());
}

}  // namespace silpack
