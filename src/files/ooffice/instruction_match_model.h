#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <vector>

#include "core/model/stretch_squash.h"
#include "core/symbols/field_coder.h"

namespace silpack::ooffice {

// Similar code can have the same operations with different registers, stack
// offsets and jump lengths. Align the last few instructions with an earlier
// sequence, learn the changes and suggest the next field in the new numbering.
class InstructionMatchModel {
  using Number = std::uint32_t;
  static constexpr unsigned kWindow = 48;
  static constexpr Number kHistory = 1u << 18;
  static constexpr Number kFields = 32;
  static constexpr Number kOpcode = 0, kOperand = 1, kRegister = 2;
  // Three choices near the previous alignment and at most four from
  // each of the nine history lookups.
  static constexpr Number kOptions = 3 + 9 * 4;
  struct Line {
    Number exact = 0, form = 0, known = 0;
    std::array<std::uint8_t, kFields> values{};
    // A field can occur several times in one instruction, as for an opcode
    // prefix or successive bytes of a displacement. Preserve early columns
    // beside the last value. Limit the extra storage for long tables.
    struct Earlier {
      std::uint8_t key, value;
    };
    std::array<Earlier, 8> earlier{};
    std::uint8_t used = 0;
    Number count(Number key) const {
      if (get(key) < 0) return 0;
      Number count = 1;
      for (Number j = 0; j < used; ++j) count += earlier[j].key == key;
      return count;
    }
    int cell(Number key, Number pos) const {
      for (Number j = 0; j < used; ++j)
        if (earlier[j].key == key) {
          if (!pos) return earlier[j].value;
          --pos;
        }
      return pos ? -1 : get(key);
    }
    void keep(Number key) {
      if (get(key) >= 0 && used < earlier.size())
        earlier[used++] = {static_cast<std::uint8_t>(key), values[key]};
    }
    int get(Number key) const { return known & (1u << key) ? values[key] : -1; }
  };
  struct Weight {
    float value = 0, squares = 4;
    void update(float error, float rate = .05f) {
      squares += error * error;
      value += rate * error / std::sqrt(squares);
    }
  };
  // Surprising early fields of an instruction sometimes signal that the
  // remaining forecasts are also less certain than on a typical instruction.
  class Reliability {
   public:
    void start() {
      average_ = .875f * average_ + .125f * total_;
      twoBack_ = last_;
      last_ = total_;
      total_ = 0;
      lastPeak_ = peak_;
      peak_ = 0;
      previousMisses_ = misses_;
      misses_ = 0;
    }
    void vote(Number value, int score) {
      // A four-point lead doubles this vote, with room for all votes
      // on the same bit and no overflow.
      votes[count++] = {value, 1u << std::min(20, score / 4)};
    }
    void field() {
      count = prefix = 0;
      previous_ = consumed_;
      consumed_ = 0;
      before_ = total_;
    }
    void done(Number key, Number result) {
      previousKey_ = key;
      if (key == kOpcode) opcode_ = result;
    }
    int code(SymbolCoder& coder, Number key, Number position, Number column, BitProbability32 p, int bit) {
      const auto high = static_cast<Number>(p >= (1u << 31));
      const float probability = std::min(1.f - 1e-7f, static_cast<float>(high ? p : 0u - p) * 0x1p-32f);
      const float strength = stretch(probability);
      auto level = [](float cost) { return std::min(15u, static_cast<Number>(cost * 1.8f)); };
      auto cap = [](Number value) { return std::min(15u, value); };
      const Number scale = cap(static_cast<Number>(strength * 2));
      // Only a candidate consistent with the bits decoded so far can vote.
      Number mass[2]{};
      for (Number j = 0; j < count; j++) {
        const auto& v = votes[j];
        if (v.value >> (position + 1) == prefix) mass[(v.value >> position) & 1u] += v.mass;
      }
      const Number a = static_cast<Number>(std::bit_width(mass[high]));
      const Number b = static_cast<Number>(std::bit_width(mass[1 - high]));
      const Number relative =
          static_cast<Number>(std::clamp(8 + static_cast<int>(a) - static_cast<int>(b), 0, 15));
      const Number flag = (!a && !b) ? 0u : a == b ? 1u : a > b ? 2u : 3u;
      // These are corrections to the stronger side of the bit prediction.
      // Track the cost already paid for nearby fields, position within a
      // repeated field and support for this bit among surviving alternatives.
      const Number terms[] = {level(consumed_),
                              level(previous_),
                              level(total_),
                              level(last_),
                              level(twoBack_),
                              level(average_),
                              level(peak_),
                              level(lastPeak_),
                              cap(misses_),
                              cap(previousMisses_),
                              cap(position),
                              high,
                              cap(previousKey_),
                              cap(opcode_ >> 4),
                              scale,
                              level(before_),
                              cap(column),
                              std::min(3u, column) * 16 + scale,
                              scale * 2 + high,
                              level(consumed_) * 4 + std::min(3u, column),
                              std::min(3u, column) * 16 + cap(position),
                              scale * 4 + std::min(3u, previousMisses_),
                              cap(position) * 4 + std::min(3u, misses_),
                              std::min(3u, column) * 16 + level(previous_),
                              cap(a),
                              cap(b),
                              relative,
                              flag * 16 + scale,
                              relative * 4 + std::min(3u, scale / 3),
                              flag * 16 + cap(position),
                              std::min(7u, a / 2) * 8 + std::min(7u, b / 2),
                              flag * 16 + level(consumed_)};
      static_assert(std::size(terms) == kUsed);
      float correction = 0;
      auto& table = weights_[key];
      for (Number i = 0; i < kUsed; ++i) correction += table[i][terms[i]].value;
      const float prediction = squash(std::clamp(strength + correction, -16.f, 16.f));
      const auto q = static_cast<Number>(prediction * 0x1p32f);
      const int actual = coder.codeBit(bit, high ? q : 0u - q);
      prefix = prefix * 2 + static_cast<Number>(actual);
      const bool right = static_cast<Number>(actual) == high;
      const float delta = (right ? 1.f : 0.f) - prediction;
      for (Number i = 0; i < kUsed; ++i) {
        table[i][terms[i]].update(delta, .015f);
      }
      const float loss = -naturalLog(right ? probability : 1.f - probability);
      consumed_ += loss;
      total_ += loss;
      peak_ = std::max(peak_, loss);
      misses_ += !right;
      return actual;
    }

   private:
    struct Vote {
      Number value, mass;
    };
    std::array<Vote, kOptions> votes{};
    Number count = 0, prefix = 0;
    static constexpr Number kUsed = 32;
    Weight weights_[kFields][kUsed][64]{};
    Number previousKey_ = 0, opcode_ = 0, misses_ = 0, previousMisses_ = 0;
    float total_ = 0, last_ = 0, twoBack_ = 0, average_ = 0, peak_ = 0, lastPeak_ = 0;
    float previous_ = 0, consumed_ = 0, before_ = 0;
  };
  Reliability confidence_;

  using Matches = std::array<Number, 4>;

  // INC, DEC, PUSH, POP and MOV can include a register in the opcode.
  static int operation(int byte) {
    return (byte >= 64 && byte < 96) || (byte >= 176 && byte < 192) ? byte & ~7 : byte;
  }
  const Line& at(Number index) const { return history_[index % kHistory]; }
  struct Option {
    Number pos;
    int score;
  };
  std::array<Option, kOptions> choices_{};
  Number used_ = 0;
  void offer(Number other) {
    if (other < kWindow || other >= index_ || index_ - other >= kHistory - kWindow) return;
    for (Number i = 0; i < used_; i++)
      if (choices_[i].pos == other) return;
    int quality = 0, best = 0;
    for (Number ago = 1; ago <= kWindow; ++ago) {
      const auto &a = at(other - ago), &b = at(index_ - ago);
      quality += a.exact == b.exact ? 5 : a.form == b.form ? 3 : -7;
      best = std::max(best, quality);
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
    if (best > 0 && used_ < choices_.size()) choices_[used_++] = {other, best};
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
    confidence_.start();
    history_[index_ % kHistory] = current_;
    ++index_;
    current_ = {};
    compatible_ = true;
    Number previous = match_;
    correct_ = wrong_ = changed_ = 0;
    score_ = runnerUp_ = 0;
    used_ = 0;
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
    const Number col = current_.count(key);
    const bool repeated = model.bits() == 8 && match_ && (col > 0 || at(match_).count(key) > 1);
    const int old = match_ ? (repeated ? at(match_).cell(key, col) : at(match_).get(key)) : -1;
    int guess = old;
    if (old >= 0) {
      if (key == kRegister || key == kOperand || (key == kOpcode && old != operation(old))) {
        const auto reg = reg_[static_cast<unsigned>(old) & 7];
        if (reg >= 0) guess = (old & ~7) | reg;
      } else if (key > kRegister && model.bits() == 8 && name != "sib") {
        if (repeated) {
          int d = 0;
          for (Number i = 1; i <= length_; i++) {
            const auto &a = at(match_ - i), &b = at(index_ - i);
            const int before = a.cell(key, col), now = b.cell(key, col);
            if (before >= 0 && now >= 0 && operation(a.get(kOpcode)) == operation(b.get(kOpcode))) {
              d = now - before;
              break;
            }
          }
          guess = (old + d) & 255;
        } else
          guess = (old + delta_[key]) & 255;
      }
    }
    // Give each distinct alternative a vote weighted by its alignment.
    // Earlier fields of this same instruction can confirm or disprove it.
    confidence_.field();
    for (Number j = 0; j < used_; ++j) {
      const auto& option = choices_[j];
      const auto& a = at(option.pos);
      int v = a.cell(key, col);
      if (v < 0 || v >= (1 << model.bits())) continue;
      int z = option.score;
      for (Number mask = current_.known; mask; mask &= mask - 1) {
        const auto k = static_cast<Number>(std::countr_zero(mask));
        z += current_.get(k) == a.get(k) ? 7 : -8;
      }
      if (z > 0) confidence_.vote(static_cast<Number>(v), z);
    }
    auto encode = [&](int i, BitProbability32 p) {
      return confidence_.code(coder, key, static_cast<Number>(i), col, p, (value >> i) & 1);
    };
    Number result = 0;
    if (guess < 0 || guess >= (1 << model.bits())) {
      for (int i = model.bits() - 1; i >= 0; --i) {
        const int bit = encode(i, model.p1());
        model.update(bit);
        result = result * 2 + static_cast<Number>(bit);
      }
    } else {
      // Pool evidence over several properties of the match. Update the same
      // estimates in the encoder and decoder after each bit. Information
      // about the current instruction includes only fields already read.
      auto& table = weights_[key];
      const Number type = compatible_ ? (guess == old ? 0u : 1u) : 2u;
      const auto score = static_cast<Number>(score_);
      const auto predicted = static_cast<Number>(guess);
      std::array<Number, kHints> hints = {std::min(15u, score / 4),
                                          recent_,
                                          static_cast<Number>(std::min(12, score_ - runnerUp_)),
                                          static_cast<Number>(std::bit_width(index_ - match_)),
                                          kind_,
                                          same_,
                                          forms_,
                                          std::min(5u, correct_) + 6 * std::min(5u, wrong_),
                                          std::min(4u, changed_) + 5 * std::min(4u, wrong_),
                                          (static_cast<Number>(old) & 7) * 8 + (predicted & 7),
                                          std::min(63u, predicted / 4)};
      // Keep the unmodified value alongside a translated register or
      // offset. Either may still agree when the other one has failed.
      bool agrees = true, original = true;
      for (int i = model.bits() - 1; i >= 0; --i) {
        BitProbability32 p = model.p1();
        int bit;
        if (agrees || original) {
          const Number alternate = static_cast<Number>(old >> i) & 1;
          const Number state = (original ? 0u : 1u) + (agrees ? 0u : 2u);
          const Number choice = agrees ? static_cast<Number>(guess) : static_cast<Number>(old);
          const auto expected = choice >> i & 1;
          const float probability = static_cast<float>(expected ? p : 0u - p) * 0x1p-32f;
          const auto bin = probability > .99f ? 3u : probability > .8f ? 2u : probability > .2f ? 1u : 0u;
          const auto position = static_cast<Number>(std::min(i, 7));
          hints[11] = expected * 32 + bin * 8 + position;
          hints[12] = type * 8 + position;
          hints[13] = type * 32 + std::min(3u, score / 25) * 8 + expected * 4 + bin;
          const auto conflict = state ? state + 1 : static_cast<Number>(alternate != expected);
          hints[14] = type * 32 + conflict * 8 + position;
          hints[15] = type * 32 + conflict * 8 + expected * 4 + bin;
          hints[16] = conflict * 16 + std::min(15u, score / 4);
          hints[17] = conflict * 16 + std::min(15u, correct_ + 4u * wrong_);
          const float strength = stretch(std::clamp(probability, 1e-7f, 1.f - 1e-7f));
          const Number level = std::min(15u, static_cast<Number>(std::abs(strength) * 2));
          hints[18] = level + (probability >= .5f ? 16 : 0) + type * 32;
          hints[19] = std::min(15u, score / 4) * 6 + std::min(5u, correct_ + 3u * wrong_);
          hints[20] = kind_ * 12 + bin * 3 + type;
          hints[21] =
              std::min(15u, score / 4) * 6 + std::min(5u, static_cast<Number>(score_ - runnerUp_) / 2);
          hints[22] = std::min(7u, col) * 12 + bin * 3 + type;
          hints[23] = std::min(5u, correct_ + 3u * wrong_) * 16 + position * 2 + expected;
          float correction = 0;
          for (Number j = 0; j < kHints; ++j) correction += table[j][hints[j]].value;
          const float adjusted = squash(std::clamp(strength + correction, -16.f, 16.f));
          const auto q = static_cast<Number>(adjusted * 0x1p32f);
          bit = encode(i, expected ? q : 0u - q);
          const bool right = static_cast<Number>(bit) == expected;
          agrees = agrees && right;
          original = original && (static_cast<Number>(bit) == alternate);
          const float error = (right ? 1.f : 0.f) - adjusted;
          for (Number j = 0; j < kHints; ++j) table[j][hints[j]].update(error);
        } else {
          bit = encode(i, p);
        }
        model.update(bit);
        result = result * 2 + static_cast<Number>(bit);
      }
      correct_ += result == predicted;
      wrong_ += result != predicted;
      changed_ += guess != old;
    }
    confidence_.done(key, result);
    const int op = operation(static_cast<int>(result));
    if (key == kOpcode && op != operation(old)) compatible_ = false;
    current_.keep(key);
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
  static constexpr Number kHints = 24;
  Weight weights_[kFields][kHints][96]{};
};
}  // namespace silpack::ooffice
