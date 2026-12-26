#pragma once

#include <cstdint>
#include <initializer_list>
#include <span>

#include "core/coding/arithmetic_coder.h"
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

  /// Codes a number below 2^bits that nothing is known about.
  std::uint32_t codeEvenly(std::uint32_t value, int bits) {
    std::uint32_t result = 0;
    for (int shift = bits - 1; shift >= 0; --shift) {
      const int bit = codeBit((value >> shift) & 1, kEven);
      result = result << 1 | static_cast<std::uint32_t>(bit);
    }
    return result;
  }

 private:
  static constexpr Probability kEven = Probability{1} << 31;

  virtual int codeBit(int bit, Probability p1) = 0;
};

class SymbolEncoder final : public SymbolCoder {
 public:
  explicit SymbolEncoder(ArithmeticEncoder& encoder) : encoder_(encoder) {}

 private:
  int codeBit(int bit, Probability p1) override {
    encoder_.encode(bit, p1);
    return bit;
  }
  ArithmeticEncoder& encoder_;
};

class SymbolDecoder final : public SymbolCoder {
 public:
  explicit SymbolDecoder(ArithmeticDecoder& decoder) : decoder_(decoder) {}

 private:
  int codeBit(int /*bit*/, Probability p1) override { return decoder_.decode(p1); }
  ArithmeticDecoder& decoder_;
};

}  // namespace silpack
