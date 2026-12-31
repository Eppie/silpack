#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <vector>

#include "core/coding/bit_predictor.h"
#include "core/model/stretch_squash.h"
#include "files/dickens/word_codes.h"

namespace silpack::dickens {

// A speech, a speaker's attribution and the narration around them can
// use quite different words. Learn residual shifts in the final forecast
// from paragraph and clause positions, punctuation and recent word classes.
class DialogueCorrection {
 public:
  void beginByte() {
    const unsigned last = recent_ & 255;
    role_ = where_ == kText ? (last == ' ' ? 7 : last == kCapital ? 8 : last >= kCodeStart ? 9 : 0) : where_;
    partial_ = 1;
    unsigned index = 0;
    const auto cue = [&](unsigned a, unsigned b = 0, unsigned c = 0) {
      keys_[index] = hash(mix(mix(mix(index + 1, a), b), c));
      ++index;
    };
    const unsigned kind = role_ == kNumber || role_ == kLow             ? 1
                          : role_ == kSpelling                          ? 2
                          : role_ == kAfterSingle || last >= kCodeStart ? 3
                                                                        : 4;
    const unsigned cls = classes_ & 255, prior = (classes_ >> 8) & 255;
    cue(role_);
    cue(role_, last);
    cue(kind, recent_ & 65535);
    cue(role_, cls);
    cue(kind, cls, prior);
    cue(role_, capitals_ & 3);

    cue(role_, mark_, distance(sentence_));
    cue(kind, mark_, distance(clause_));
    cue(role_, gap_);
    cue(kind, gap_, cls);
    cue(kind, lastGap_, cls);
    cue(role_, mark_, cls);
    cue(kind, distance(sentence_), cls);
    cue(role_, distance(sentence_), distance(clause_));

    // Track the first few words after a closing quote separately.
    const unsigned speech = quoted_ * 8 + (report_ ? std::min(reportWords_ + 1, 5u) : 0);
    cue(role_, speech);
    cue(role_, speech, distance(quoteAge_));
    cue(role_, speech, cls);
    cue(role_, speech, mark_);
    cue(role_, speech, last);
    cue(role_, paragraphType_, distance(paragraph_));
    cue(role_, previousType_, paragraphType_);
    cue(kind, speech, first_);
    cue(role_, speech, distance(sinceName_));
    cue(kind, previousMark_, mark_);
    cue(kind, punctuation_, cls);
  }

  BitProbability32 predict(BitProbability32 base) {
    used_ = rows_ = 0;
    // Retain the word cache's ranking of items after the first bit.
    if (role_ == kLow || (role_ == kNumber && partial_ > 1)) return base;
    const float p = static_cast<float>(static_cast<double>(base) / 4294967296.);
    if (p <= .0005f || p >= .9995f) return base;
    const float odds = stretch(p);
    const float sign = odds > 0 ? 1.f : -1.f;
    const unsigned strength = std::min(7u, static_cast<unsigned>(std::abs(odds)));
    float adjustment = 0;
    const auto add = [&](unsigned key, float value) {
      const unsigned slot = hash(key) & (kSize - 1);
      terms_[used_++] = {slot, value};
      adjustment += weights_[slot].value * value;
    };
    for (unsigned i = 0; i < kCues; ++i) {
      const unsigned key = keys_[i] * 997u;
      add(key + partial_, 1);
      add(key + 256 + strength, sign);
      // Near a word start, ask how often each branch has occurred in
      // this setting, and whether the last instance was recent.
      if (role_ != 7 && role_ != 8 && role_ != 0) continue;
      auto& row = counts_[hash(key + partial_) & (kSize - 1)];
      seen_[rows_++] = &row;
      if (!row.total) continue;
      const unsigned level = std::min<unsigned>(15, static_cast<unsigned>(std::bit_width(row.total)));
      const unsigned group = i * 1024;
      const float vote = static_cast<float>(2. * row.ones - row.total) / static_cast<float>(row.total + 1);
      const float previous = row.bit ? 1.f : -1.f;
      const unsigned age = std::min<unsigned>(20, static_cast<unsigned>(std::bit_width(time_ - row.time)));
      add(group + level, vote);
      add(group + 32 + strength, vote);
      add(group + 64 + age, previous);
      add(group + 96 + level, previous);
    }
    prediction_ = squash(std::clamp(odds + adjustment, -15.f, 15.f));
    return static_cast<BitProbability32>(static_cast<double>(prediction_) * 4294967296.);
  }

  void learn(int bit) {
    const auto value = static_cast<unsigned>(bit);
    partial_ = partial_ * 2 + value;
    ++time_;
    for (unsigned i = 0; i < used_; ++i) {
      const auto [slot, scale] = terms_[i];
      auto& w = weights_[slot];
      const float error = scale * (static_cast<float>(bit) - prediction_);
      w.square += error * error;
      w.value += .006f * error / std::sqrt(w.square);
    }
    for (unsigned i = 0; i < rows_; ++i) {
      auto& row = *seen_[i];
      ++row.total;
      row.ones += value;
      if (row.total >= 65536) {
        row.total /= 2;
        row.ones /= 2;
      }
      row.time = time_;
      row.bit = value;
    }
  }

  void endByte(std::uint8_t byte) {
    const unsigned last = recent_ & 255;
    recent_ = recent_ * 256 + byte;
    // A single-member class needs no index. Otherwise expect either a
    // fresh spelling, a one-byte index, or the high byte of a longer one.
    switch (where_) {
      case kEscaped: where_ = kText; return;
      case kSpelling:
        if (isLetter(byte)) return;
        break;
      case kAfterSingle:
        if (isLetter(byte)) {
          where_ = kSpelling;
          return;
        }
        break;
      case kLow: where_ = kText; return;
      case kNumber: where_ = isLetter(byte) ? kSpelling : byte >= 192 ? kLow : kText; return;
      case kText: break;
    }
    where_ = kText;
    if (byte == kEscape) {
      where_ = kEscaped;
      return;
    }
    if (byte >= kCodeStart) {
      where_ = byte < kCodeStart + kClasses ? kNumber : kAfterSingle;
      classes_ = classes_ * 256 + byte;
      if (!clause_) first_ = byte;
      if (!paragraph_) paragraphType_ = quoted_ ? 1 : last == kCapital ? 2 : 3;
      ++sentence_;
      ++clause_;
      ++paragraph_;
      ++quoteAge_;
      if (last == kCapital && sentence_ > 1)
        sinceName_ = 0;
      else
        ++sinceName_;
      capitals_ = capitals_ * 2 + (last == kCapital);
      if (report_ && ++reportWords_ > 5) report_ = false;
      lastGap_ = gap_;
      gap_ = 0;
    } else if (byte == '"') {
      quoted_ ^= 1;
      quoteAge_ = 0;
      report_ = last == ',' || last == '!' || last == '?';
      if (report_) reportWords_ = 0;
    } else if (byte == '\n') {
      if (paragraph_) previousType_ = paragraphType_;
      paragraphType_ = paragraph_ = quoted_ = quoteAge_ = 0;
      report_ = false;
    }
    if (byte < kCodeStart && byte != kCapital) gap_ = (gap_ * 37 + byte) & 65535;
    const bool end = byte == '.' || byte == '?' || byte == '!' || byte == '\n';
    if (end) sentence_ = 0;
    if (end || byte == ',' || byte == ';' || byte == ':' || byte == '-') {
      clause_ = 0;
      previousMark_ = mark_;
      mark_ = byte;
      punctuation_ = (punctuation_ * 13 + (byte & 15)) & 255;
    }
  }

 private:
  enum Where : unsigned { kText, kNumber, kLow, kSpelling, kAfterSingle, kEscaped };
  Where where_ = kText;
  unsigned recent_ = 0, classes_ = 0, gap_ = 0, lastGap_ = 0, capitals_ = 0;
  unsigned sentence_ = 0, clause_ = 0, paragraph_ = 0, mark_ = 0, quoteAge_ = 0, quoted_ = 0;
  unsigned first_ = 0, reportWords_ = 0, paragraphType_ = 0, previousType_ = 0;
  unsigned punctuation_ = 0, previousMark_ = 0, sinceName_ = 0;
  bool report_ = false;
  struct Weight {
    float value = 0, square = 1;
  };
  struct Counts {
    unsigned total = 0, ones = 0, time = 0, bit = 0;
  };
  struct Term {
    unsigned slot;
    float scale;
  };
  static constexpr unsigned kSize = 1u << 21;
  static constexpr unsigned kCues = 25;
  std::vector<Weight> weights_{kSize};
  std::vector<Counts> counts_{kSize};
  std::array<Term, kCues * 6> terms_{};
  std::array<Counts*, kCues> seen_{};
  std::array<unsigned, kCues> keys_{};
  unsigned used_ = 0, rows_ = 0, partial_ = 1, time_ = 0, role_ = 0;
  float prediction_ = 0;
  static unsigned hash(unsigned v) {
    v ^= v >> 16;
    v *= 0x7feb352du;
    v ^= v >> 15;
    v *= 0x846ca68bu;
    return v ^ (v >> 16);
  }
  static unsigned mix(unsigned a, unsigned b) { return a * 131071u + b; }
  static unsigned distance(unsigned x) {
    return x < 4 ? x : std::min(11u, static_cast<unsigned>(std::bit_width(x)) + 1);
  }
};
}  // namespace silpack::dickens
