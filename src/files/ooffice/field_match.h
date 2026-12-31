#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/model/logistic.h"
#include "core/symbols/field_coder.h"

namespace silpack::ooffice {

// Similar code can have the same operations with different registers, stack
// offsets and jump lengths. Align the last few instructions with an earlier
// sequence, learn the changes and suggest the next field in the new numbering.
class FieldMatch {
  using Number = std::uint32_t;
  static constexpr unsigned kWindow = 48;
  static constexpr Number kHistory = 1u << 18;
  static constexpr Number kFields = 32;
  static constexpr Number kOpcode = 0, kOperand = 1, kRegister = 2;
  struct Line {
    Number exact = 0, form = 0, known = 0;
    std::array<std::uint8_t, kFields> values{};
    int get(Number key) const { return known & (1u << key) ? values[key] : -1; }
  };
  struct Weight {
    float value = 0, squares = 1;
    void update(float error) {
      squares += error * error;
      value += .6f * error / std::sqrt(squares);
    }
  };
  using Matches = std::array<Number, 4>;

  // INC, DEC, PUSH, POP and MOV can include a register in the opcode.
  static int operation(int byte) {
    return (byte >= 64 && byte < 96) || (byte >= 176 && byte < 192) ? byte & ~7 : byte;
  }
  const Line& at(Number index) const { return history_[index % kHistory]; }
  void offer(Number other) {
    if (other < kWindow || other >= index_ || index_ - other >= kHistory - kWindow) return;
    int quality = 0;
    for (Number ago = 1; ago <= kWindow; ++ago) {
      const auto &a = at(other - ago), &b = at(index_ - ago);
      quality += a.exact == b.exact ? 5 : a.form == b.form ? 3 : -7;
      if (quality > score_) {
        score_ = quality;
        match_ = other;
        length_ = ago;
      }
      if (quality < -12) break;
    }
  }
  void compare() {
    reg_.fill(-1);
    delta_.fill(0);
    for (Number i = length_; i; --i) {
      const auto &a = at(match_ - i), &b = at(index_ - i);
      const auto op = a.get(kOpcode);
      if (operation(op) != operation(b.get(kOpcode))) continue;
      const auto map = [&](Number key) {
        const int old = a.get(key), now = b.get(key);
        if (old >= 0 && now >= 0) reg_[static_cast<unsigned>(old) & 7] = now & 7;
      };
      if (operation(op) != op) map(kOpcode);
      map(kOperand);
      map(kRegister);
      for (Number mask = a.known & b.known; mask; mask &= mask - 1) {
        const auto key = static_cast<unsigned>(std::countr_zero(mask));
        delta_[key] = b.values[key] - a.values[key];
      }
    }
  }

 public:
  void start() {
    history_[index_ % kHistory] = current_;
    ++index_;
    current_ = {};
    compatible_ = true;
    Number previous = match_;
    score_ = 0;
    match_ = 0;
    if (previous) {
      offer(previous + 1);
      offer(previous);
      offer(previous + 2);
    }
    // Exact values, field shapes, or just the operations.
    for (Number mode = 0; mode < 3; ++mode) {
      Number key = mode;
      for (Number i = 1; i <= 7; ++i) {
        const auto& a = at(index_ - i);
        key = key * 0x9e3779b9u ^ (mode == 0   ? a.exact
                                   : mode == 1 ? a.form
                                               : static_cast<Number>(operation(a.get(kOpcode))));
        if (i == 2 || i == 4 || i == 7) {
          auto& positions = table_[(key * 0x5bd1e995u) >> 13];
          for (auto position : positions) offer(position);
          std::shift_right(positions.begin(), positions.end(), 1);
          positions[0] = index_;
        }
      }
    }
    if (match_) compare();
  }

  Number code(SymbolCoder& coder, FieldModel& model, Number value, std::size_t field) {
    const auto name = model.name();
    const Number key = name == "opcode"     ? kOpcode
                       : name == "register" ? kRegister
                       : name == "operand"  ? kOperand
                                            : 3 + static_cast<Number>(field);
    if (key >= kFields) return coder.codeWith(model, value);
    const int old = match_ ? at(match_).get(key) : -1;
    int guess = old;
    if (old >= 0) {
      if (key == kRegister || key == kOperand || (key == kOpcode && old != operation(old))) {
        const auto reg = reg_[static_cast<unsigned>(old) & 7];
        if (reg >= 0) guess = (old & ~7) | reg;
      } else if (key > kRegister && model.bits() == 8 && name != "sib") {
        guess = (old + delta_[key]) & 255;
      }
    }
    Number result = 0;
    if (guess < 0 || guess >= (1 << model.bits())) {
      result = coder.codeWith(model, value);
    } else {
      auto& bias = weights_[key][compatible_ ? (guess == old ? 0 : 1) : 2][std::min(3, score_ / 25)];
      bool agrees = true;
      for (int i = model.bits() - 1; i >= 0; --i) {
        Probability p = model.p1();
        int bit;
        if (agrees) {
          const auto expected = static_cast<Number>(guess >> i) & 1;
          const float chance = static_cast<float>(expected ? p : 0u - p) * 0x1p-32f;
          auto& w = bias[expected][chance > .99f ? 3 : chance > .8f ? 2 : chance > .2f ? 1 : 0];
          const float adjusted =
              logistic(std::clamp(logit(std::clamp(chance, 1e-7f, 1.f - 1e-7f)) + w.value, -16.f, 16.f));
          const auto q = static_cast<Number>(adjusted * 0x1p32f);
          bit = coder.codeBit((value >> i) & 1, expected ? q : 0u - q);
          agrees = static_cast<Number>(bit) == expected;
          w.update((agrees ? 1.f : 0.f) - adjusted);
        } else {
          bit = coder.codeBit((value >> i) & 1, p);
        }
        model.update(bit);
        result = result * 2 + static_cast<Number>(bit);
      }
    }
    const int op = operation(static_cast<int>(result));
    if (key == kOpcode && op != operation(old)) compatible_ = false;
    current_.known |= 1u << key;
    current_.values[key] = static_cast<std::uint8_t>(result);
    current_.exact = current_.exact * 1317 + key * 327 + result;
    current_.form = current_.form * 101 + key * 117 +
                    (key == kOpcode    ? static_cast<Number>(op)
                     : key == kOperand ? result & 24
                                       : 0);
    return result;
  }

 private:
  Number index_ = kWindow, match_ = 0, length_ = 0;
  int score_ = 0;
  bool compatible_ = true;
  Line current_;
  std::vector<Line> history_ = std::vector<Line>(kHistory);
  std::vector<Matches> table_ = std::vector<Matches>(1 << 19);
  std::array<int, 8> reg_{};
  std::array<int, kFields> delta_{};
  Weight weights_[kFields][3][4][2][4]{};
};
}  // namespace silpack::ooffice
