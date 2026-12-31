#pragma once

#include <array>
#include <bit>
#include <cstdint>
#include <limits>

#include "core/input/english_words.h"
#include "core/map.h"

namespace silpack::webster {

// Group words used in similar ways. Each group learns a distribution of the roles to
// its left and right. A word accumulates evidence for membership of each group, and
// can change groups when its neighbors are known. Frequent words get roles of their own.
class WordRoles {
 public:
  static constexpr std::size_t kRoles = 128;

  void add(const EnglishWords& words) {
    auto [found, isNew] = words_.try_emplace(words.previous(1));
    Word& word = found->second;
    if (isNew) word.role = words.ending(1) >> 59;
    if (++word.count == 64 && next_ < kRoles) word.role = next_++;
    if (previous_ && previous_->role < kGroups) {
      // Now that both neighbors are known, update the word between them.
      const std::size_t left = role(2), right = word.role;
      Word& middle = *previous_;
      auto best = std::numeric_limits<std::int64_t>::min();
      const std::size_t oldRole = middle.role;
      for (std::size_t i = 0; i < kGroups; ++i) {
        const auto& group = groups_[i];
        const int score = logCount(group.left[left] + 1) + logCount(group.right[right] + 1) -
                          2 * logCount(group.count + kRoles);
        middle.score[i] += score;
        if (middle.score[i] > best || (middle.score[i] == best && i == oldRole)) {
          best = middle.score[i];
          middle.role = i;
        }
      }
      auto& group = groups_[middle.role];
      ++group.left[left];
      ++group.right[right];
      ++group.count;
    }
    previous_ = &word;
    latest_ = (latest_ << 8) | word.role;
  }

  void continueFrom(const WordRoles& other) {
    groups_ = other.groups_;
    words_ = other.words_;
    previous_ = nullptr;
    other.words_.forEach([&](const auto& item) {
      const auto& [hash, word] = item;
      if (&word == other.previous_) previous_ = &words_.at(hash);
    });
    next_ = other.next_;
    latest_ = other.latest_;
  }

  std::uint64_t role(int age) const { return (latest_ >> (8 * (age - 1))) & 255; }
  std::uint64_t recent(int count) const { return latest_ & ((std::uint64_t{1} << (8 * count)) - 1); }

 private:
  static constexpr std::size_t kGroups = 32;
  // An integer approximation of 16 log2(n), for comparing likelihoods only.
  static int logCount(std::uint64_t n) {
    const int bits = static_cast<int>(std::bit_width(n));
    return 16 * bits + static_cast<int>((n << 5) >> bits);
  }
  struct Group {
    std::array<std::uint32_t, kRoles> left{};
    std::array<std::uint32_t, kRoles> right{};
    std::uint32_t count = 0;
  };
  struct Word {
    std::array<std::int64_t, kGroups> score{};
    std::uint32_t count = 0;
    std::size_t role = 0;
  };
  std::array<Group, kGroups> groups_{};
  HashMap<std::uint64_t, Word> words_;
  Word* previous_ = nullptr;
  std::size_t next_ = kGroups;
  std::uint64_t latest_ = 0;
};

}  // namespace silpack::webster
