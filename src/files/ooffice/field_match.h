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
    float value = 0, squares = 4;
    void update(float error) {
      squares += error * error;
      value += .05f * error / std::sqrt(squares);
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
        if (other != match_) runnerUp_ = score_;
        score_ = quality;
        match_ = other;
        length_ = ago;
      } else if (other != match_) {
        runnerUp_ = std::max(runnerUp_, quality);
      }
      if (quality < -12) break;
    }
  }
  void compare(Number previous) {
    Number same = 0, forms = 0;
    recent_ = 0;
    reg_.fill(-1);
    delta_.fill(0);
    for (Number i = length_; i; --i) {
      const auto &a = at(match_ - i), &b = at(index_ - i);
      same += a.exact == b.exact;
      forms += a.form == b.form;
      if (i <= 3) recent_ = 3 * recent_ + (a.exact == b.exact) + (a.form == b.form);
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
    // A continuing match of unchanged instructions is stronger evidence
    // than an isolated match of similar operations with the same score.
    kind_ = 4u * (same == length_) + 2u * (forms == length_) + (previous + 1 == match_);
    same_ = std::min(7u, same * 8 / length_);
    forms_ = std::min(7u, forms * 8 / length_);
  }

 public:
  void start() {
    history_[index_ % kHistory] = current_;
    ++index_;
    current_ = {};
    compatible_ = true;
    Number previous = match_;
    correct_ = wrong_ = changed_ = 0;
    score_ = runnerUp_ = 0;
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
    if (match_) compare(previous);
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
      // Pool evidence over several properties of the match. Update the same
      // estimates in the encoder and decoder after each bit. Information
      // about the current instruction includes only fields already read.
      auto& table = weights_[key];
      const Number type = compatible_ ? (guess == old ? 0u : 1u) : 2u;
      const auto score = static_cast<Number>(score_);
      const auto predicted = static_cast<Number>(guess);
      std::array<Number, kHints> hints = {
          std::min(15u, score / 4), recent_, static_cast<Number>(std::min(12, score_ - runnerUp_)),
          static_cast<Number>(std::bit_width(index_ - match_)), kind_, same_, forms_,
          std::min(5u, correct_) + 6 * std::min(5u, wrong_),
          std::min(4u, changed_) + 5 * std::min(4u, wrong_),
          (static_cast<Number>(old) & 7) * 8 + (predicted & 7), std::min(63u, predicted / 4)};
      bool agrees = true;
      for (int i = model.bits() - 1; i >= 0; --i) {
        Probability p = model.p1();
        int bit;
        if (agrees) {
          const auto expected = static_cast<Number>(guess >> i) & 1;
          const float chance = static_cast<float>(expected ? p : 0u - p) * 0x1p-32f;
          const auto bin = chance > .99f ? 3u : chance > .8f ? 2u : chance > .2f ? 1u : 0u;
          const auto position = static_cast<Number>(std::min(i, 7));
          hints[11] = expected * 32 + bin * 8 + position;
          hints[12] = type * 8 + position;
          hints[13] = type * 32 + std::min(3u, score / 25) * 8 + expected * 4 + bin;
          float correction = 0;
          for (Number j = 0; j < kHints; ++j) correction += table[j][hints[j]].value;
          const float adjusted =
              logistic(std::clamp(logit(std::clamp(chance, 1e-7f, 1.f - 1e-7f)) + correction, -16.f, 16.f));
          const auto q = static_cast<Number>(adjusted * 0x1p32f);
          bit = coder.codeBit((value >> i) & 1, expected ? q : 0u - q);
          agrees = static_cast<Number>(bit) == expected;
          const float error = (agrees ? 1.f : 0.f) - adjusted;
          for (Number j = 0; j < kHints; ++j) table[j][hints[j]].update(error);
        } else {
          bit = coder.codeBit((value >> i) & 1, p);
        }
        model.update(bit);
        result = result * 2 + static_cast<Number>(bit);
      }
      correct_ += result == predicted;
      wrong_ += result != predicted;
      changed_ += guess != old;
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
  int score_ = 0, runnerUp_ = 0;
  Number recent_ = 0, kind_ = 0, same_ = 0, forms_ = 0;
  Number correct_ = 0, wrong_ = 0, changed_ = 0;
  bool compatible_ = true;
  Line current_;
  std::vector<Line> history_ = std::vector<Line>(kHistory);
  std::vector<Matches> table_ = std::vector<Matches>(1 << 19);
  std::array<int, 8> reg_{};
  std::array<int, kFields> delta_{};
  static constexpr Number kHints = 14;
  Weight weights_[kFields][kHints][96]{};
};
}  // namespace silpack::ooffice
