#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace silpack::reymont {

// A character name, or a word for something in a scene, tends to come in bursts.
// Look for previously seen spellings of the current word in the recent text.
class RecentWords {
 public:
  RecentWords() { probabilities_.fill(1.0f / 256); }

  void letter(std::uint8_t lower, bool capital) {
    if (!length_) capital_ = capital;
    std::erase_if(candidates_, [&](Candidate c) {
      return c.entry->word.size() <= length_ || static_cast<std::uint8_t>(c.entry->word[length_]) != lower;
    });
    ++length_;
    forecast();
  }

  void separator(const std::string& word, std::uint64_t hash, bool dialogue) {
    if (!length_) return;
    length_ = 0;
    const auto slot = static_cast<std::uint32_t>(hash >> 44);
    ++counts_[slot];
    recent_[position_] = {word, slot, capital_, dialogue};
    position_ = (position_ + 1) % recent_.size();
    candidates_.clear();
    for (std::size_t age = 0; age < recent_.size(); ++age) {
      const Entry& entry = recent_[(position_ + recent_.size() - age - 1) % recent_.size()];
      if (entry.word.empty()) break;
      const float weight =
          (entry.dialogue == dialogue ? 1.0f : 0.65f) /
          (std::sqrt(static_cast<float>(counts_[entry.slot])) * (16.0f + static_cast<float>(age)));
      candidates_.push_back({&entry, weight});
    }
    forecast();
  }
  std::span<const float> probabilities() const { return probabilities_; }

 private:
  struct Entry {
    std::string word;
    std::uint32_t slot = 0;
    bool capital = false;
    bool dialogue = false;
  };
  struct Candidate {
    const Entry* entry;
    float weight;
  };

  void forecast() {
    if (candidates_.empty()) {
      probabilities_.fill(1.0f / 256);
      return;
    }
    probabilities_.fill(0);
    float sum = 0;
    for (auto [entry, weight] : candidates_) {
      sum += weight;
      if (length_ == entry->word.size()) {
        probabilities_[' '] += weight * .72f;
        probabilities_[','] += weight * .18f;
        probabilities_['.'] += weight * .1f;
      } else {
        const auto byte = static_cast<std::uint8_t>(entry->word[length_]);
        if (length_) {
          probabilities_[byte] += weight;
        } else {
          const float capital = entry->capital ? .8f : .12f;
          probabilities_[byte & 0xdf] += weight * capital;
          probabilities_[byte] += weight * (1.0f - capital);
        }
      }
    }
    for (auto& c : probabilities_) c = c * (.99f / sum) + .01f / 256;
  }

  std::array<Entry, 512> recent_{};
  std::vector<Candidate> candidates_;
  std::vector<std::uint32_t> counts_ = std::vector<std::uint32_t>(1 << 20);
  std::array<float, 256> probabilities_{};
  std::size_t length_ = 0;
  std::size_t position_ = 0;
  bool capital_ = false;
};

}  // namespace silpack::reymont
