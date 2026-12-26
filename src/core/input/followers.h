#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace silpack {

// For every sequence of up to three bytes: the last four bytes that followed it.
class Followers {
 public:
  /// `lastBytes` are the bytes before `byte`.
  void next(std::uint64_t lastBytes, std::uint8_t byte) {
    push(afterOne_[lastBytes & 0xFF], byte);
    push(afterTwo_[lastBytes & 0xFFFF], byte);
    push(afterThree_[slotOfThree(lastBytes)], byte);
  }

  // What followed the last one, two or three of `lastBytes`; the latest is lowest.
  std::uint32_t afterOne(std::uint64_t lastBytes) const { return afterOne_[lastBytes & 0xFF]; }
  std::uint32_t afterTwo(std::uint64_t lastBytes) const { return afterTwo_[lastBytes & 0xFFFF]; }
  std::uint32_t afterThree(std::uint64_t lastBytes) const { return afterThree_[slotOfThree(lastBytes)]; }

 private:
  static constexpr int kSlotBits = 20;
  static std::size_t slotOfThree(std::uint64_t lastBytes) {
    return static_cast<std::uint32_t>((lastBytes & 0xFFFFFF) * 0x9E3779B1) >> (32 - kSlotBits);
  }
  static void push(std::uint32_t& bytes, std::uint8_t byte) { bytes = bytes << 8 | byte; }

  std::vector<std::uint32_t> afterOne_ = std::vector<std::uint32_t>(1 << 8);
  std::vector<std::uint32_t> afterTwo_ = std::vector<std::uint32_t>(1 << 16);
  std::vector<std::uint32_t> afterThree_ = std::vector<std::uint32_t>(1 << kSlotBits);
};

}  // namespace silpack
