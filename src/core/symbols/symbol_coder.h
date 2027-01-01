#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <span>
#include <stdexcept>

#include "core/bytes.h"
#include "core/coding/arithmetic_coder.h"
#include "core/fail.h"
#include "core/progress.h"
#include "core/symbols/symbol_model.h"

namespace silpack {

// Codes a series of symbols, in either direction. This lets one function describe a
// format for both the compressor and the decompressor:
//
//   atom.element = coder.code(elementModel, atom.element, {previousElement});
//
// The compressor writes the value and gets it back. The decompressor passes whatever it
// has, which is ignored, and gets the real value.
class SymbolCoder {
 public:
  virtual ~SymbolCoder() = default;
  /// Upper bound on allocations requested by a decoded length.
  virtual std::size_t limit() const { return std::numeric_limits<std::size_t>::max(); }

  std::uint32_t code(SymbolModel& model, std::uint32_t value, std::initializer_list<std::uint64_t> contexts) {
    model.begin(contexts);
    return codeWith(model, value);
  }

  /// The same for any model that has begun the next symbol already.
  template <typename Model>
  std::uint32_t codeWith(Model& model, std::uint32_t value) {
    std::uint32_t result = 0;
    for (int shift = model.bits() - 1; shift >= 0; --shift) {
      const int bit = codeBit((value >> shift) & 1, model.p1());
      model.update(bit);
      result = result << 1 | static_cast<std::uint32_t>(bit);
    }
    return result;
  }

  /// The same when some values are known to be impossible. `possible` says for each start of
  /// a value, as its bits after a leading 1, whether anything possible starts that way. Bits
  /// that this decides are not coded.
  template <typename Model>
  std::uint32_t codePossible(Model& model, std::uint32_t value, std::span<const bool> possible) {
    std::uint32_t result = 1;
    for (int shift = model.bits() - 1; shift >= 0; --shift) {
      int bit = possible[result * 2 + 1] ? 1 : 0;
      if (bit && possible[result * 2]) bit = codeBit((value >> shift) & 1, model.p1());
      model.update(bit);
      result = result << 1 | static_cast<std::uint32_t>(bit);
    }
    return result - (1u << model.bits());
  }

  /// Codes one of several choices that each have a weight: the higher, the more likely.
  /// `sums` has one more element than there are choices, and starts with 0. After it comes
  /// the weight of the first choice, then that of the first two, and so on.
  std::size_t codeWeighted(std::span<const double> sums, std::size_t choice) {
    std::size_t begin = 0;
    std::size_t end = sums.size() - 1;
    while (end - begin > 1) {
      const std::size_t middle = begin + (end - begin) / 2;
      const double p1 = (sums[end] - sums[middle]) / (sums[end] - sums[begin]);
      const int bit = codeBit(choice >= middle,
                              static_cast<BitProbability32>(std::clamp(p1, 1e-7, 1.0 - 1e-7) * 4294967296.0));
      (bit ? begin : end) = middle;
    }
    return begin;
  }

  /// Codes a number below 2^bits that nothing is known about.
  std::uint32_t codeEvenly(std::uint32_t value, int bits) {
    std::uint32_t result = 0;
    for (int shift = bits - 1; shift >= 0; --shift) {
      const int bit = codeBit((value >> shift) & 1, kEven);
      result = result << 1 | static_cast<std::uint32_t>(bit);
    }
    return result;
  }

  /// Codes a single bit, given the probability that it is 1.
  virtual int codeBit(int bit, BitProbability32 p1) = 0;

 private:
  static constexpr BitProbability32 kEven = BitProbability32{1} << 31;
};

class SymbolEncoder final : public SymbolCoder {
 public:
  explicit SymbolEncoder(ArithmeticEncoder& encoder) : encoder_(encoder) {}

  /// Store an already compressed stream with a 32-bit length prefix.
  void writeStream(ByteView bytes) {
    if (bytes.size() > std::numeric_limits<std::uint32_t>::max())
      fail<std::length_error>("embedded stream too large");
    codeEvenly(static_cast<std::uint32_t>(bytes.size()), 32);
    for (const auto byte : bytes) codeEvenly(byte, 8);
    progress::addCoded(-static_cast<std::int64_t>(bytes.size()));
  }

  int codeBit(int bit, BitProbability32 p1) override {
    encoder_.encode(bit, p1);
    return bit;
  }

 private:
  ArithmeticEncoder& encoder_;
};

class SymbolDecoder final : public SymbolCoder {
 public:
  explicit SymbolDecoder(ArithmeticDecoder& decoder) : decoder_(decoder) {}

  std::size_t limit() const override { return decoder_.limit(); }

  Bytes readStream() {
    const auto size = decoder_.checkedSize(codeEvenly(0, 32));
    // Each literal uses eight equiprobable bits. Up to eight bytes can
    // already be in the decoder's register.
    if (size > decoder_.unread() + 8) fail("truncated literal stream");
    Bytes bytes(size);
    for (auto& byte : bytes) byte = static_cast<std::uint8_t>(codeEvenly(0, 8));
    progress::addCoded(-static_cast<std::int64_t>(bytes.size()));
    return bytes;
  }

  int codeBit(int /*bit*/, BitProbability32 p1) override { return decoder_.decode(p1); }

 private:
  ArithmeticDecoder& decoder_;
};

}  // namespace silpack
