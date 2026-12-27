#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include "core/bytes.h"
#include "core/hash.h"

namespace silpack::samba {

// Match code across changes of identifier. For example, after seeing
// "p = make(); test(p)" and then "q = make(); test(", expect q.
class TokenMatch {
 public:
  void next(const Bytes& bytes) {
    present_ = false;
    if (bytes.size() > std::numeric_limits<std::uint32_t>::max()) return;
    const auto byte = bytes.back();
    const std::size_t position = bytes.size() - 1;
    const bool digit = byte >= '0' && byte <= '9';
    const bool letter = (byte | 32) >= 'a' && (byte | 32) <= 'z';
    if (letter || digit || byte == '_') {
      if (name_ == 0) {
        start_ = position;
        samePrefix_ = true;
      }
      name_ = hashOf({name_, byte});
      if (!matched_ || !samePrefix_) return;
      const Token& token = tokens_[replacement_];
      const auto at = token.start + (position - start_);
      if (at >= token.end || bytes[at] != byte) {
        samePrefix_ = false;
        return;
      }
      // After the replacement identifier use the original separator.
      expected_ = at + 1 == token.end ? tokens_[matched_].end : at + 1;
      present_ = expected_ < bytes.size();
      return;
    }
    if (name_ != 0) {
      const auto first = bytes[start_];
      const std::uint32_t kind = first >= '0' && first <= '9'   ? kNumber
                                 : first >= 'A' && first <= 'Z' ? kCapital
                                                                : kName;
      select({static_cast<std::uint32_t>(start_), static_cast<std::uint32_t>(position),
              static_cast<std::uint32_t>(name_), kind});
      name_ = 0;
    }
    if (byte > ' ') {
      select({static_cast<std::uint32_t>(position), static_cast<std::uint32_t>(position + 1), byte, byte});
    }
    if (!matched_) return;
    const auto gap = bytes.size() - tokens_.back().end;
    const auto at = tokens_[matched_ - 1].end + gap;
    expected_ = at < tokens_[matched_].start ? at : tokens_[replacement_].start;
    present_ = expected_ < bytes.size();
  }

  bool hasGuess() const { return present_; }
  std::uint8_t guess(const Bytes& bytes) const { return bytes[expected_]; }
  std::size_t quality() const { return quality_; }
  std::size_t relation() const { return relation_; }

 private:
  // Punctuation stands for itself. Each kind fits in nine bits.
  static constexpr std::uint32_t kNumber = 256;
  static constexpr std::uint32_t kCapital = 257;
  static constexpr std::uint32_t kName = 258;
  static constexpr std::size_t kSlots = 1 << 18;
  static constexpr std::size_t kChoices = 4;
  static constexpr std::size_t kReach = 64;
  static constexpr std::size_t kMinimum = 5;
  struct Token {
    std::uint32_t start, end, name, kind;
  };

  void select(Token token) {
    tokens_.push_back(token);
    shape_ = (shape_ << 9 | token.kind) & ((std::uint64_t{1} << (9 * kMinimum)) - 1);
    const auto size = tokens_.size();
    if (size < kMinimum) return;
    if (slots_.empty()) slots_.resize(kSlots);
    auto& options = slots_[hashOf({shape_}) & (kSlots - 1)];
    std::size_t winner = 0, score = 0, depth = 0;
    // Try the recent occurrences and the continuation of the last match.
    for (std::size_t i = 0; i <= kChoices; ++i) {
      const std::size_t old = i == kChoices ? matched_ + 1 : options[i];
      if (old < kMinimum || old >= size) continue;
      std::size_t length = 0, points = 0;
      while (length < old && length < kReach) {
        const auto& a = tokens_[size - length - 1];
        const auto& b = tokens_[old - length - 1];
        if (a.kind != b.kind) break;
        ++length;
        ++points;
        if (a.kind >= kNumber && a.name == b.name) points += 3;
      }
      if (length >= kMinimum && points > score) {
        winner = old;
        score = points;
        depth = length;
      }
    }
    std::shift_right(options.begin(), options.end(), 1);
    options[0] = static_cast<std::uint32_t>(size);
    matched_ = replacement_ = winner;
    relation_ = 0;
    if (winner == 0) return;
    quality_ = std::min<std::size_t>(score / 8, 6);
    const auto& next = tokens_[winner];
    if (next.kind < kNumber) return;
    for (std::size_t i = 1; i <= depth; ++i) {
      if (next.name == tokens_[winner - i].name) {
        replacement_ = size - i;
        relation_ = tokens_[replacement_].name == next.name ? 1 : 2;
        break;
      }
    }
  }

  std::vector<std::array<std::uint32_t, kChoices>> slots_;
  std::vector<Token> tokens_;
  std::uint64_t shape_ = 0;
  std::uint64_t name_ = 0;
  std::size_t start_ = 0;
  std::size_t matched_ = 0;
  std::size_t replacement_ = 0;
  std::size_t quality_ = 0;
  std::size_t relation_ = 0;  // literal, same name, or changed name
  std::size_t expected_ = 0;
  bool present_ = false;
  bool samePrefix_ = false;
};

}  // namespace silpack::samba
