#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

#include "core/hash.h"
#include "core/model/stretch_squash.h"
#include "core/symbols/context_mixing_symbol_model.h"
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
    Number raw = 0, methodNameHash = 0, classNameHash = 0, form = 0;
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
    void update(float error, float rate = 0.12f * 0.85f) {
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

  // Field positions in AlphaInstructionCoder::Unit.
  enum : Number { kFunction = 1, kFirstRegister = 2, kOperand = 4, kResult = 5, kHighByte = 6, kLowByte = 7 };

  // Aligned operations can use different physical registers and stack slots.
  // Follow those substitutions through the matched part, including any
  // operands already known in the current instruction.
  struct Renaming {
    Number reg[32]{};     // new register plus one, or zero if not yet paired
    Number offset[32]{};  // change in displacement for each old base register
    Number age[32]{};
    void record(Number from, Number to, Number distance) {
      if (from >= kReturnAddress || to >= kReturnAddress) return;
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
      if (oldRegister_ >= kReturnAddress || !rename_.reg[oldRegister_]) return;
      proposed_ = (rename_.reg[oldRegister_] - 1) << (operand ? 3 : 0);
      recency = std::min(3u, rename_.age[oldRegister_] / 4);
    } else {
      if (!baseFirst(op)) return;
      const auto base = field(other.raw, 16, 5);
      const Number moved = (other.raw + rename_.offset[base]) & 0xffff;
      if (field_ == kLowByte && (moved >> 8) != current_.fields[kHighByte]) return;
      proposed_ = field_ == kHighByte ? moved >> 8 : moved & 255;
      recency = base == kStackPointer;
    }
    // A confirmed correspondence also helps when it leaves the number unchanged.
    mapped_ = true;
    if (proposed_ == original) recency += 4;
    buckets_ = corrections_[field_ - kFirstRegister][std::min(3, score_ / 25)][recency];
  }

  // The same work can be scheduled in a different order. Follow a second
  // alignment, marking operations used early and keeping the others available.
  static constexpr Number kWindow = 6;
  Number cursor_ = 0, used_ = 0, delay_ = 0, misses_ = 0;
  int strength_ = 0;
  Renaming scheduledNames_;
  Number scheduled_ = 0, distance_ = 0;
  bool scheduling_ = false, scheduledBit_ = false;
  Bias scheduleBias_[kFields][2][4][4]{};
  Bias* adjustment_ = nullptr;

  void openSchedule() {
    // A clearly stronger match starts a new alignment. Seed its register
    // map with just the recent pairs, which are the least likely to be stale.
    if (!cursor_ || score_ >= strength_ + 7) {
      cursor_ = match_;
      used_ = delay_ = misses_ = 0;
      strength_ = score_;
      scheduledNames_ = {};
      for (Number i = std::min(12u, length_); cursor_ && i; --i)
        scheduledNames_.compare(history_[cursor_ - i].raw, history_[history_.size() - i].raw, i);
    } else if (!used_ && match_ == cursor_) {
      strength_ = score_;
    }
  }

  void closeSchedule() {
    if (!cursor_) return;
    Number best = kWindow;
    int score = 0;
    for (Number j = 0; j < kWindow && cursor_ + j < history_.size(); ++j) {
      if ((used_ >> j) & 1u) continue;
      const auto& old = history_[cursor_ + j];
      const int similarity = old.raw == current_.raw               ? 12
                             : old.form == current_.form           ? 8
                             : old.fields[0] == current_.fields[0] ? 4
                                                                   : 0;
      const int value = similarity - static_cast<int>(j);
      if (value > score) {
        score = value;
        best = j;
      }
    }
    if (best < kWindow) {
      scheduledNames_.compare(history_[cursor_ + best].raw, current_.raw, 0);
      used_ |= 1u << best;
      misses_ = 0;
      strength_ = std::min(120, strength_ + score - 7);
    } else {
      ++misses_;
      strength_ -= 8;
    }
    // Tolerate an insertion and a short delay before giving up on the
    // earliest missing operation. Advance over any already paired with it.
    if (used_ && !(used_ & 1u)) ++delay_;
    if (delay_ >= 3 || misses_ > 1) {
      used_ |= 1u;
      strength_ -= 5;
      misses_ = 0;
    }
    while (used_ & 1u) {
      used_ >>= 1;
      ++cursor_;
      delay_ = 0;
    }
    if (strength_ < 3 || cursor_ >= history_.size()) cursor_ = 0;
  }

  void chooseSchedule() {
    scheduling_ = false;
    if (!cursor_ || strength_ < 6 || field_ >= kFields) return;
    // Once the opcode and then its function are known, reconsider later
    // operations in the window. Only completed earlier words may be used.
    Number j = 0;
    for (; j < kWindow && cursor_ + j < history_.size(); ++j) {
      if ((used_ >> j) & 1u) continue;
      const auto& candidate = history_[cursor_ + j].fields;
      if (field_ && candidate[0] != current_.fields[0]) continue;
      if (field_ > kFunction && candidate[kFunction] != current_.fields[kFunction]) continue;
      break;
    }
    if (j == kWindow || cursor_ + j >= history_.size()) return;
    distance_ = j ? (j == 1 ? 2u : 3u) : static_cast<Number>(used_ != 0);
    const auto& source = history_[cursor_ + j];
    scheduled_ = source.fields[field_];
    if (field_ >= kFirstRegister && field_ <= kResult) {
      const bool operand = field_ == kOperand;
      const auto reg = scheduled_ >> (operand ? 3 : 0);
      if (reg < kReturnAddress && scheduledNames_.reg[reg] && !(operand && (source.raw & 4096)))
        scheduled_ = (scheduledNames_.reg[reg] - 1) << (operand ? 3 : 0);
    } else if (field_ >= kHighByte) {
      const auto base = field(source.raw, 16, 5);
      const auto moved = (source.raw + scheduledNames_.offset[base]) & 0xffff;
      if (field_ == kLowByte && current_.fields[kHighByte] != (moved >> 8)) return;
      scheduled_ = field_ == kHighByte ? moved >> 8 : moved & 255;
    }
    scheduling_ = cursor_ + j != match_ || source.fields[field_] != scheduled_;
  }

  float scheduleOdds() {
    if (!scheduling_) return 0;
    scheduledBit_ = (scheduled_ >> (left_ - 1)) & 1u;
    const auto p = scheduledBit_ ? raw_ : 1 - raw_;
    auto& group = scheduleBias_[field_][strength_ >= 28][distance_];
    adjustment_ = &group[p > .99f ? 3 : p > .8f ? 2 : p > .2f ? 1 : 0];
    return scheduledBit_ == majority_ ? -adjustment_->change : adjustment_->change;
  }

  void trainSchedule(bool one, float error) {
    if (!scheduling_) return;
    adjustment_->update(scheduledBit_ ? error : -error, 0.4f * 0.6f);
    scheduling_ = scheduledBit_ == one;
  }

  // Two alignments with the same score can differ in the number of exact
  // instructions, or in how narrowly one beat another. Track these differences
  // and whether a new register assignment explains the fields already seen.
  int secondScore_ = 0;
  Number second_ = 0, matchKind_ = 0, same_ = 0, forms_ = 0;
  Number right_ = 0, wrong_ = 0, changes_ = 0, originalMisses_ = 0;
  bool evaluating_ = false, hadMap_ = false;

  void describeMatch(Number previous, Number index) {
    right_ = wrong_ = changes_ = originalMisses_ = 0;
    if (!match_) return;
    Number same = 0, forms = 0;
    for (Number age = 1; age <= length_; ++age) {
      const Word& a = history_[match_ - age];
      const Word& b = history_[index - age];
      same += a.raw == b.raw;
      forms += a.form == b.form;
    }
    matchKind_ = 4u * (same == length_) + 2u * (forms == length_) + (previous + 1 == match_);
    same_ = std::min(7u, same * 8 / length_);
    forms_ = std::min(7u, forms * 8 / length_);
  }

  struct Confidence {
    float value = 0, squares = 4;
    void update(float error, float rate) {
      squares += error * error;
      value += rate * error / std::sqrt(squares);
    }
  };
  static constexpr std::size_t kClues = 19, kContexts = 16;
  struct Trust {
    Confidence hints[kClues][96]{};
    Confidence contexts[kContexts][512]{};
  };
  std::vector<Trust> trust_ = std::vector<Trust>(kFields);

  // Collect corrections in a fixed order and teach them with the same error.
  template <std::size_t N>
  struct Selection {
    std::array<Confidence*, N> weights{};
    template <std::size_t W>
    float sum(Confidence (&table)[N][W], const std::array<Number, N>& keys) {
      float total = 0;
      for (std::size_t i = 0; i < N; ++i) {
        weights[i] = &table[i][keys[i]];
        total += weights[i]->value;
      }
      return total;
    }
    void learn(float error, float rate) {
      for (auto* weight : weights) weight->update(error, rate);
    }
  };
  Selection<kClues> hints_;
  Selection<kContexts> contexts_;
  bool usingHint_ = false, towardsMinority_ = false;
  Number initialHints_ = 0, width_ = 0;
  float initialLoss_ = 0;
  static Number lossBin(float loss) {
    return static_cast<Number>(std::bit_width(static_cast<Number>(loss * 32)));
  }
  Number activeHints() const { return agrees_ + 2u * mapped_ + 4u * scheduling_; }

  float matchOdds() {
    usingHint_ = evaluating_ && (hadMap_ ? mapped_ : agrees_);
    if (!usingHint_) return 0;
    const auto& other = history_[match_];
    const auto old = static_cast<Number>(other.fields[field_]);
    const auto predicted = mapped_ ? proposed_ : old;
    const auto type = static_cast<Number>(predicted != old);
    const Number expected = mapped_ ? mappedBit_ : expected_;
    const auto probability = expected ? raw_ : 1.f - raw_;
    const auto bin = probability > .99f ? 3u : probability > .8f ? 2u : probability > .2f ? 1u : 0u;
    const auto position = static_cast<Number>(std::min(7, left_ - 1));
    const auto score = static_cast<Number>(score_);
    const auto saved = history_[second_].fields[field_];
    const auto alternative = second_ ? 1u + (saved == old) + 2u * (saved == predicted) : 0u;
    const auto agreement =
        scheduling_ ? 1u + (scheduled_ == predicted) + 2u * (scheduledBit_ == expected) : 0u;
    const float total = hints_.sum(
        trust_[field_].hints,
        {static_cast<Number>(std::bit_width(static_cast<Number>(history_.size()) - match_)), matchKind_,
         same_, forms_, std::min(5u, right_) + 6 * std::min(5u, wrong_),
         std::min(4u, changes_) + 5 * std::min(4u, wrong_), (old & 7) * 8 + (predicted & 7),
         std::min(63u, predicted / 4), expected * 32 + bin * 8 + position, type * 8 + position,
         type * 32 + std::min(3u, score / 25) * 8 + expected * 4 + bin, agreement * 8 + type * 4 + bin,
         alternative * 8 + type * 4 + bin, (secondScore_ + 4 >= score_) * 16u + alternative,
         std::min(4u, originalMisses_) * 5 + std::min(4u, wrong_), activeHints() + 8u * type + 16u * bin,
         std::min(15u, lossBin(other.loss)) * 4 + bin, std::min(15u, lossBin(current_.loss)) * 4 + bin,
         (current_.methodNameHash && current_.methodNameHash == other.methodNameHash) +
             2u * (current_.classNameHash && current_.classNameHash == other.classNameHash) +
             4u * (position < 3)});
    towardsMinority_ = expected != majority_;
    return towardsMinority_ ? total : -total;
  }

  // The instruction's operation is known when predicting an operand.
  // For the operation itself use only the preceding instruction.
  float contextOdds(Number bin, Number cost) {
    if (field_ >= kFields) return 0;
    const auto position = static_cast<Number>(std::min(7, left_ - 1));
    const Number op = (field_ ? current_.fields[0] : history_.back().fields[0]) & 63u;
    const auto bitCost = std::min(11u, lossBin(current_.loss - initialLoss_));
    const auto prefix = static_cast<Number>(current_.fields[field_]);
    const auto group = op >> 2;
    const auto bitIndex = width_ - static_cast<Number>(left_);
    return contexts_.sum(
        trust_[field_].contexts,
        {op * 8 + bin, op * 8 + position, op * 8 + activeHints(), op * 8 + std::min(7u, bitCost),
         op * 8 + std::min(7u, lossBin(initialLoss_)), op * 8 + std::min(7u, cost), op * 8 + (prefix & 7u),
         op * 8 + std::min(7u, static_cast<Number>(score_ / 8)), op * 8 + initialHints_,
         op * 8 + std::min(7u, lossBin(history_.back().loss)), op, group * 8 + bin, group * 8 + position,
         op * 8 + 2u * std::min(3u, bitIndex) + static_cast<Number>(majority_),
         bin * 16 + majority_ * 8u + position, bitCost * 8 + bin});
  }

  void trainTrust(float change) {
    if (field_ >= kFields) return;
    if (usingHint_) hints_.learn(towardsMinority_ ? change : -change, .03f);
    contexts_.learn(change, .022f);
    if (evaluating_ && left_ == 1) {
      const bool right = hadMap_ ? mapped_ : agrees_;
      right_ += right;
      wrong_ += !right;
      originalMisses_ += !agrees_;
      changes_ += hadMap_ && proposed_ != history_[match_].fields[field_];
    }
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
    if (current_.methodNameHash && current_.methodNameHash == other.methodNameHash) best += 10;
    if (current_.classNameHash && current_.classNameHash == other.classNameHash) best += 4;
    if ((index - position) % 4 == 0) best += 2;
    if (best > score_) {
      secondScore_ = score_;
      second_ = match_;
      score_ = best;
      match_ = position;
      length_ = length;
    } else if (position != match_ && best > secondScore_) {
      secondScore_ = best;
      second_ = position;
    }
  }

 public:
  explicit InstructionGuide(std::size_t fields) : weights_(fields) {}

  void start(Hash methodNameHash, Hash classNameHash) {
    current_ = {};
    prepared_ = false;
    current_.methodNameHash = static_cast<Number>(methodNameHash);
    current_.classNameHash = static_cast<Number>(classNameHash);
    const Number index = static_cast<Number>(history_.size());
    const auto raw = [&](Number n) { return history_[index - n].raw; };
    const auto form = [&](Number n) { return history_[index - n].form; };
    const Hash keys[] = {hashOf({0, raw(1), raw(2)}),
                         hashOf({1, form(1), form(2), form(3)}),
                         hashOf({2, form(1), form(2), form(3), form(4), form(5), form(6)}),
                         hashOf({3, raw(1), form(2), form(3)}),
                         hashOf({4, raw(1), methodNameHash}),
                         hashOf({5, form(1), form(2), methodNameHash}),
                         hashOf({6, raw(1), classNameHash}),
                         hashOf({7, form(1), form(2), form(3), classNameHash}),
                         hashOf({8, raw(2), raw(3), form(1)}),
                         hashOf({9, form(2), form(3), form(4), form(5), form(6), form(7)})};
    secondScore_ = 0;
    second_ = 0;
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
    describeMatch(previous, index);
    openSchedule();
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
    closeSchedule();
    history_.push_back(current_);
  }

  // The guide changes only the probabilities sent to the arithmetic coder.
  // Train the underlying field model exactly as before, including on implicit
  // bits when only one child of the prefix is possible.
  Number code(SymbolCoder& coder, ContextMixingSymbolModel& model, Number field, Number value,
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
    chooseSchedule();
    evaluating_ = agrees_;
    hadMap_ = mapped_;
    initialHints_ = activeHints();
    width_ = static_cast<Number>(bits);
    initialLoss_ = current_.loss;
  }

  // Correct the odds of the less likely bit based on the model's
  // confidence, the cost of earlier fields in this word, and the quality
  // of a match that agrees with this field so far.
  Number predict(Number probability) {
    raw_ = static_cast<float>(probability) * 0x1p-32f;
    majority_ = raw_ > 0.5f;
    const auto minority = majority_ ? 1 - raw_ : raw_;
    const int bin = std::min(5, std::countl_zero(std::min(probability, 0u - probability)) * 3 / 5);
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
    correction += scheduleOdds();
    correction += matchOdds();
    correction += contextOdds(static_cast<Number>(bin), static_cast<Number>(cost));
    const auto adjusted = squash(std::clamp(stretch(minority) + correction, -16.0f, 16.0f));
    probability_ = majority_ ? 1 - adjusted : adjusted;
    return static_cast<Number>(probability_ * 0x1p32f);
  }

  void update(int bit) {
    bool one = bit != 0;
    const float error = (one ? 1.0f : 0.0f) - probability_;
    trainSchedule(one, error);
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
      alternative_->update(mappedBit_ ? error : -error, 0.6f * 0.6f);
      mapped_ = mappedBit_ == one;
    }
    trainTrust(change);
    if (left_ == 1 && oldRegister_ < kReturnAddress)
      rename_.record(oldRegister_, current_.fields[field_] >> (field_ == kOperand ? 3 : 0), 0);
    current_.loss -= naturalLog(one ? raw_ : 1 - raw_);
    --left_;
  }
};
}  // namespace silpack::mozilla
