#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

#include "core/hash.h"
#include "core/model/logistic.h"
#include "core/symbols/blended_symbol_model.h"
#include "core/symbols/symbol_coder.h"
#include "files/mozilla/alpha.h"

namespace silpack::mozilla {

// Similar procedures often have the same operations with different register
// assignments. Choose a likely continuation from several histories, allowing
// a mismatch, then learn how much evidence it adds to the usual field model.
class InstructionGuide {
  using Number = std::uint32_t;
  using Hash = std::uint64_t;
  static constexpr Number kCompared = 48;
  static constexpr int kFields = 8;  // opcode through low byte
  struct Word {
    Number raw = 0, method = 0, owner = 0, form = 0;
    std::array<std::uint8_t, kFields> fields{};
    float loss = 0;
  };
  static constexpr int kBits = 20;
  using List = std::array<Number, 4>;
  std::vector<List> table_ = std::vector<List>(1 << kBits);
  std::vector<Word> history_ = std::vector<Word>(kCompared);
  Word current_;
  Number match_ = 0;
  int score_ = 0;

  struct Bias {
    float change = 0, squares = 1;
    void update(float error, float rate = 0.12f) {
      squares += error * error;
      change += rate * error / std::sqrt(squares);
    }
  };
  struct Weights {
    Bias general[6]{};
    Bias surprise[12][6]{};
    Bias hint[16][4]{};
  };
  std::vector<Weights> weights_;
  Bias *general_ = nullptr, *surprise_ = nullptr, *hint_ = nullptr;
  bool agrees_ = false;
  int left_ = 0;
  Number field_ = 0;
  float probability_ = 0;
  float raw_ = 0;
  bool majority_ = false, expected_ = false;

  // Field positions in CodeCoder::Unit.
  enum : Number { kFunction = 1, kFirstRegister = 2, kOperand = 4, kResult = 5, kHighByte = 6, kLowByte = 7 };

  // Aligned operations can use different physical registers and stack slots.
  // Follow those substitutions through the matched part, including any
  // operands already known in the current instruction.
  struct Renaming {
    Number reg[32]{};     // new register plus one, or zero if not yet paired
    Number offset[32]{};  // change in displacement for each old base register
    Number age[32]{};
    void record(Number from, Number to, Number distance) {
      if (from >= kReturn || to >= kReturn) return;
      reg[from] = to + 1;
      age[from] = distance;
    }
    void compare(Number from, Number to, Number distance) {
      const auto op = from >> 26;
      if (op != to >> 26) return;
      // For arithmetic and jumps, require the same function.
      if (isInteger(op) && ((from ^ to) & 0x1fe0)) return;
      if (op == kJump && ((from ^ to) & 0xc000)) return;
      record(field(from, 21, 5), field(to, 21, 5), distance);
      const Number base = field(from, 16, 5);
      if (op < kFirstBranch && !(isInteger(op) && (from & 4096))) record(base, field(to, 16, 5), distance);
      if (isInteger(op)) record(from & 31, to & 31, distance);
      if (baseFirst(op)) offset[base] = (to - from) & 0xffff;
    }
  };
  Renaming rename_;
  Number length_ = 0, oldRegister_ = kZero, proposed_ = 0;
  bool prepared_ = false, mapped_ = false, mappedBit_ = false;
  Bias corrections_[kFields - kFirstRegister][4][8][4]{};
  Bias* buckets_ = nullptr;
  Bias* alternative_ = nullptr;

  void suggest() {
    const auto& other = history_[match_];
    const auto op = other.raw >> 26;
    if (isInteger(op) && other.fields[kFunction] != current_.fields[kFunction]) return;
    if (!prepared_) {
      rename_ = {};
      for (Number i = length_; i; --i)
        rename_.compare(history_[match_ - i].raw, history_[history_.size() - i].raw, i);
      prepared_ = true;
    }
    const Number original = other.fields[field_];
    Number recency;
    if (field_ <= kResult) {
      // A non-literal operand has three unused bits after its register.
      const bool operand = field_ == kOperand;
      if (operand && ((other.raw & 4096) || (original & 7))) return;
      oldRegister_ = operand ? original >> 3 : original;
      if (oldRegister_ >= kReturn || !rename_.reg[oldRegister_]) return;
      proposed_ = (rename_.reg[oldRegister_] - 1) << (operand ? 3 : 0);
      recency = std::min(3u, rename_.age[oldRegister_] / 4);
    } else {
      if (!baseFirst(op)) return;
      const auto base = field(other.raw, 16, 5);
      const Number moved = (other.raw + rename_.offset[base]) & 0xffff;
      if (field_ == kLowByte && (moved >> 8) != current_.fields[kHighByte]) return;
      proposed_ = field_ == kHighByte ? moved >> 8 : moved & 255;
      recency = base == kStack;
    }
    // A confirmed correspondence also helps when it leaves the number unchanged.
    mapped_ = true;
    if (proposed_ == original) recency += 4;
    buckets_ = corrections_[field_ - kFirstRegister][std::min(3, score_ / 25)][recency];
  }

  void offer(Number position, Number index) {
    if (position < kCompared || position >= index) return;
    int value = 0, best = 0;
    Number length = 0;
    for (Number i = 1; i <= kCompared; ++i) {
      const auto& a = history_[index - i];
      const auto& b = history_[position - i];
      value += a.raw == b.raw ? 5 : a.form == b.form ? 3 : -7;
      if (value > best) {
        best = value;
        length = i;
      }
      if (value + 11 < best) break;
    }
    if (!best) return;
    const auto& other = history_[position];
    if (current_.method && current_.method == other.method) best += 10;
    if (current_.owner && current_.owner == other.owner) best += 4;
    if ((index - position) % 4 == 0) best += 2;
    if (best > score_) {
      score_ = best;
      match_ = position;
      length_ = length;
    }
  }

 public:
  explicit InstructionGuide(std::size_t fields) : weights_(fields) {}

  void start(Hash method, Hash owner) {
    current_ = {};
    prepared_ = false;
    current_.method = static_cast<Number>(method);
    current_.owner = static_cast<Number>(owner);
    const Number index = static_cast<Number>(history_.size());
    const auto raw = [&](Number n) { return history_[index - n].raw; };
    const auto form = [&](Number n) { return history_[index - n].form; };
    const Hash keys[] = {hashOf({0, raw(1), raw(2)}),
                         hashOf({1, form(1), form(2), form(3)}),
                         hashOf({2, form(1), form(2), form(3), form(4), form(5), form(6)}),
                         hashOf({3, raw(1), form(2), form(3)}),
                         hashOf({4, raw(1), method}),
                         hashOf({5, form(1), form(2), method}),
                         hashOf({6, raw(1), owner}),
                         hashOf({7, form(1), form(2), form(3), owner}),
                         hashOf({8, raw(2), raw(3), form(1)}),
                         hashOf({9, form(2), form(3), form(4), form(5), form(6), form(7)})};
    score_ = 0;
    const Number previous = match_;
    match_ = 0;
    for (const auto key : keys) __builtin_prefetch(&table_[key >> (64 - kBits)], 1);
    if (previous) {
      offer(previous + 1, index);
      offer(previous + 2, index);
      offer(previous, index);
    }
    for (const auto key : keys) {
      auto& row = table_[key >> (64 - kBits)];
      for (const auto pos : row) offer(pos, index);
      std::shift_right(row.begin(), row.end(), 1);
      row[0] = index;
    }
  }

  void finish(Number word) {
    const auto op = word >> 26, a = word >> 21 & 31;
    // A deferred branch does not yet know its displacement.
    current_.raw = op >= 48 ? word & 0xffe00000 : word;
    const auto b = current_.raw >> 16 & 31;
    if (op >= 16 && op <= 19)
      current_.form = (op << 8) | (word >> 5 & 255);
    else
      current_.form = (op << 8) | ((a >= 26 ? a - 25 : 0) << 3) | (b >= 26 ? b - 25 : 0);
    history_.push_back(current_);
  }

  // The guide changes only the probabilities sent to the arithmetic coder.
  // Train the underlying field model exactly as before, including on implicit
  // bits when only one child of the prefix is possible.
  Number code(SymbolCoder& coder, BlendedSymbolModel& model, Number field, Number value,
              std::span<const bool> possible = {}) {
    begin(field, model.bits());
    Number result = 1;
    for (int shift = model.bits() - 1; shift >= 0; --shift) {
      int bit;
      if (possible.empty() || (possible[result * 2] && possible[result * 2 + 1])) {
        bit = coder.codeBit((value >> shift) & 1, predict(model.p1()));
        update(bit);
      } else {
        bit = possible[result * 2 + 1] ? 1 : 0;
      }
      model.update(bit);
      result = result * 2 + static_cast<Number>(bit);
    }
    return result - (1u << model.bits());
  }

 private:
  void begin(Number field, int bits) {
    field_ = field;
    left_ = bits;
    mapped_ = false;
    oldRegister_ = kZero;
    agrees_ = match_ && field < kFields && (!field || history_[match_].fields[0] == current_.fields[0]);
    if (agrees_ && field >= kFirstRegister) suggest();
  }

  // Correct the odds of the less likely bit based on the model's
  // confidence, the cost of earlier fields in this word, and the quality
  // of a match that agrees with this field so far.
  Number predict(Number chance) {
    raw_ = static_cast<float>(chance) * 0x1p-32f;
    majority_ = raw_ > 0.5f;
    const auto minority = majority_ ? 1 - raw_ : raw_;
    const int bin = std::min(5, std::countl_zero(std::min(chance, 0u - chance)) * 3 / 5);
    const auto cost = std::min(11, static_cast<int>(std::bit_width(static_cast<Number>(current_.loss * 32))));
    Weights& w = weights_[field_];
    general_ = &w.general[bin];
    surprise_ = &w.surprise[cost][bin];
    float correction = general_->change + surprise_->change;
    if (agrees_) {
      const auto& next = history_[match_];
      expected_ = (next.fields[field_] >> (left_ - 1)) & 1;
      const auto group = std::min(7, score_ / 16) + (next.loss > 2.0f ? 8 : 0);
      hint_ = &w.hint[group][2 * (expected_ == majority_) + (minority < 0.15f)];
      correction += hint_->change;
    }
    if (mapped_) {
      mappedBit_ = (proposed_ >> (left_ - 1)) & 1;
      const auto p = mappedBit_ ? raw_ : 1 - raw_;
      alternative_ = &buckets_[p > .99f ? 3 : p > .8f ? 2 : p > .2f ? 1 : 0];
      correction += mappedBit_ == majority_ ? -alternative_->change : alternative_->change;
    }
    const auto adjusted = logistic(std::clamp(logit(minority) + correction, -16.0f, 16.0f));
    probability_ = majority_ ? 1 - adjusted : adjusted;
    return static_cast<Number>(probability_ * 0x1p32f);
  }

  void update(int bit) {
    bool one = bit != 0;
    const float error = (one ? 1.0f : 0.0f) - probability_;
    const float change = majority_ ? -error : error;
    general_->update(change * 0.35f);
    surprise_->update(change * 0.5f);
    if (agrees_) {
      hint_->update(change);
      agrees_ = one == expected_;
    }
    if (field_ < kFields)
      current_.fields[field_] = static_cast<std::uint8_t>((current_.fields[field_] << 1) | bit);
    if (mapped_) {
      // Each combination occurs less often than the original match clues.
      alternative_->update(mappedBit_ ? error : -error, 0.6f);
      mapped_ = mappedBit_ == one;
    }
    if (left_ == 1 && oldRegister_ < kReturn)
      rename_.record(oldRegister_, current_.fields[field_] >> (field_ == kOperand ? 3 : 0), 0);
    current_.loss -= naturalLog(one ? raw_ : 1 - raw_);
    --left_;
  }
};
}  // namespace silpack::mozilla
