#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

#include "core/bytes.h"
#include "core/little_endian.h"
#include "files/mozilla/ecoff_layout.h"

namespace silpack::mozilla::glyphs {

// Font metrics occur in two layouts. Give the double precision metrics
// the same representation as the compact tables so exact runs can match.
// Put the character codes together after the metrics of each font.
constexpr std::size_t kDescriptor = 6;
constexpr std::size_t kWide = 72;
constexpr std::size_t kMetric = 12;  // 32-bit advance and four 16-bit box coordinates
constexpr std::size_t kPacked = kMetric + 1;
constexpr std::size_t kMinRows = 64;
constexpr std::size_t kMaxRows = 512;
constexpr std::array<std::size_t, 5> kFields{8, 40, 48, 56, 64};

inline Bytes expand(ByteView packed, std::size_t n) {
  Bytes expanded(kWide * n);
  for (std::size_t i = 0; i < n; ++i) {
    const auto code = packed[kMetric * n + i];
    writeLittleEndian(expanded, kWide * i, 4, code == 255 ? 0xffffffffu : code);
    for (std::size_t j = 0; j < kFields.size(); ++j) {
      const auto value =
          static_cast<std::int16_t>(readLittleEndian(packed, kMetric * i + (j ? 2 + 2 * j : 0), 2));
      writeLittleEndian(expanded, kWide * i + kFields[j], 8,
                        std::bit_cast<std::uint64_t>(static_cast<double>(value)));
    }
  }
  return expanded;
}

inline Bytes compact(ByteView wide, std::size_t n) {
  Bytes packed(kPacked * n);
  for (std::size_t i = 0; i < n; ++i) {
    packed[kMetric * n + i] = wide[kWide * i];
    for (std::size_t j = 0; j < kFields.size(); ++j) {
      const auto value = std::bit_cast<double>(readLittleEndian(wide, kWide * i + kFields[j], 8));
      if (!(value >= -32768 && value <= 32767)) return {};
      const auto integer = static_cast<std::int32_t>(value);
      writeLittleEndian(packed, kMetric * i + (j ? 2 + 2 * j : 0), j ? 2 : 4,
                        static_cast<std::uint32_t>(integer));
    }
  }
  // Includes padding, reserved words, fractional values and negative zero.
  if (!std::ranges::equal(expand(packed, n), wide)) return {};
  return packed;
}

inline void pack(Bytes& data) {
  Bytes out, descriptors;
  std::size_t next = 0;
  // A table usually starts at the space character, with its row count
  // two words before the first entry. Store offsets in the packed stream.
  for (std::size_t p = 16; p + kMinRows * kWide <= data.size() && descriptors.size() < 255 * kDescriptor;
       ++p) {
    if (data[p] != 32 || readLittleEndian(data, p, 8) != 32) continue;
    const auto n = readLittleEndian(data, p - 16, 8);
    if (n < kMinRows || n > kMaxRows || p + n * kWide > data.size()) continue;
    if (p > std::numeric_limits<std::uint32_t>::max()) break;
    auto packed = compact(ByteView(data).subspan(p, n * kWide), n);
    if (packed.empty()) continue;
    out.insert(out.end(), data.data() + next, data.data() + p);
    const auto at = descriptors.size();
    descriptors.resize(at + kDescriptor);
    writeLittleEndian(descriptors, at, 4, out.size());
    writeLittleEndian(descriptors, at + 4, 2, n);
    out.insert(out.end(), packed.begin(), packed.end());
    next = p + n * kWide;
    p = next - 1;
  }
  if (!descriptors.empty()) {
    out.insert(out.end(), data.data() + next, data.data() + data.size());
    out.insert(out.end(), descriptors.begin(), descriptors.end());
    data = std::move(out);
  }
  data.push_back(static_cast<std::uint8_t>(descriptors.size() / kDescriptor));
}

inline void restore(Bytes& data) {
  if (data.empty()) throw std::runtime_error("missing glyph table count");
  const std::size_t count = data.back();
  data.pop_back();
  if (!count) return;
  if (data.size() < count * kDescriptor) throw std::runtime_error("missing glyph table offsets");
  const auto end = data.size() - count * kDescriptor;
  std::size_t next = 0;
  Bytes out;
  for (auto pos = end; pos < data.size(); pos += kDescriptor) {
    const auto p = readLittleEndian(data, pos, 4);
    const auto n = readLittleEndian(data, pos + 4, 2);
    if (p < next || n < kMinRows || n > kMaxRows || p + n * kPacked > end)
      throw std::runtime_error("invalid glyph table extent");
    out.insert(out.end(), data.data() + next, data.data() + p);
    auto expanded = expand(ByteView(data).subspan(p, n * kPacked), n);
    out.insert(out.end(), expanded.begin(), expanded.end());
    next = p + n * kPacked;
  }
  out.insert(out.end(), data.data() + next, data.data() + end);
  data = std::move(out);
}

}  // namespace silpack::mozilla::glyphs
