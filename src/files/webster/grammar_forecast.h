#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/hash.h"
#include "files/webster/entry_state.h"
#include "files/webster/word_roles.h"

namespace silpack::webster {

// Estimate the role of the next word, then give extra weight to spellings that
// occurred in this role. A prefix shares counts across all its continuations.
class GrammarForecast {
 public:
  GrammarForecast() {
    probabilities_.fill(1.0f / 256);
    ratios_.fill(1);
  }
  std::span<const float> probabilities() const { return probabilities_; }
  void next(std::uint8_t byte, const EntryState& s, const WordRoles& roles) {
    const auto lower = static_cast<std::uint8_t>(byte | 32);
    if (lower >= 'a' && lower <= 'z') {
      if (word_.empty()) start_ = current_;
      word_ += static_cast<char>(byte);
      prefix_ = hashOf({prefix_, lower});
    } else {
      if (!word_.empty()) {
        remember(roles.role(1), byte);
        word_.clear();
        prefix_ = 0;
      }
      predictRole(byte, s, roles);
    }
    predictLetter();
  }

 private:
  static constexpr std::size_t kRoles = WordRoles::kRoles;
  struct Distribution {
    std::array<std::uint32_t, kRoles> count{};
    std::uint32_t total = 0;
    void add(std::size_t role) {
      ++total;
      ++count[role];
    }
    float mean(std::size_t role, float prior, float strength) const {
      return (static_cast<float>(count[role]) + strength * prior) / (static_cast<float>(total) + strength);
    }
  };
  struct Counts {
    std::uint8_t role = 0;
    std::uint32_t count = 0;
  };
  struct Outcome {
    std::uint8_t byte = 0;
    std::vector<Counts> roles;
  };
  struct Event {
    std::size_t previous = 0;
    std::size_t pair = 0;
    std::size_t word = 0;
    std::size_t setting = 0;
    std::size_t punctuation = 0;
  };

  void remember(std::size_t role, std::uint8_t last) {
    all_.add(role);
    previous_[start_.previous].add(role);
    pair_[start_.pair].add(role);
    preceding_[start_.word].add(role);
    setting_[start_.setting].add(role);
    punctuation_[start_.punctuation].add(role);
    std::uint64_t prefix = 0;
    for (std::size_t i = 0; i <= word_.size(); ++i) {
      const auto next = i == word_.size() ? last : static_cast<std::uint8_t>(word_[i]);
      if (nodes_.size() < (1u << 20) || nodes_.contains(prefix)) {
        auto& outcomes = nodes_[prefix];
        auto found = std::ranges::find(outcomes, next, &Outcome::byte);
        if (found == outcomes.end()) {
          outcomes.push_back({next, {}});
          found = outcomes.end() - 1;
        }
        auto& roles = found->roles;
        auto c = std::ranges::find(roles, role, &Counts::role);
        if (c == roles.end())
          roles.push_back({static_cast<std::uint8_t>(role), 1});
        else
          ++c->count;
      }
      prefix = hashOf({prefix, static_cast<std::uint8_t>(next | 32)});
    }
  }

  void predictRole(std::uint8_t byte, const EntryState& s, const WordRoles& roles) {
    current_ = {roles.role(1), roles.recent(2), s.words().previous(1) >> 48,
                hashOf({s.place(), s.words().wordsInSentence() == 0}) >> 52,
                hashOf({byte, roles.role(1)}) >> 52};
    const auto& a = previous_[current_.previous];
    const auto& b = pair_[current_.pair];
    const auto& c = preceding_[current_.word];
    const auto& d = setting_[current_.setting];
    const auto& e = punctuation_[current_.punctuation];
    for (std::size_t r = 0; r < kRoles; ++r) {
      float base = all_.mean(r, 1.0f / kRoles, 128);
      float bigram = a.mean(r, base, 24);
      float trigram = b.mean(r, bigram, 18);
      float lexical = c.mean(r, bigram, 18);
      float place = d.mean(r, base, 48);
      float sign = e.mean(r, bigram, 32);
      float prior = (trigram + lexical + sign) / 3;
      ratios_[r] = (prior / base) * std::sqrt(place / base);
    }
  }

  // Reweight observed letters by how much more likely their roles are than
  // usual in this setting.
  void predictLetter() {
    auto found = nodes_.find(prefix_);
    if (found == nodes_.end()) {
      probabilities_.fill(1.0f / 256);
      return;
    }
    probabilities_.fill(0);
    float sum = 0;
    for (const auto& outcome : found->second) {
      float p = 0;
      for (const auto& count : outcome.roles) p += ratios_[count.role] * static_cast<float>(count.count);
      sum += p;
      probabilities_[outcome.byte] = p;
    }
    for (auto& p : probabilities_) p = .01f / 256 + p * (.99f / sum);
  }

  // Remember the linguistic setting at the beginning of a word, but train
  // these paths only at its end, when the word role is known.
  Event start_{}, current_{};
  Distribution all_{};
  std::vector<Distribution> previous_{kRoles}, pair_{256 * kRoles};
  std::vector<Distribution> preceding_{65536}, setting_{4096}, punctuation_{4096};
  std::array<float, kRoles> ratios_{};
  std::unordered_map<std::uint64_t, std::vector<Outcome>> nodes_;
  std::string word_;
  std::uint64_t prefix_ = 0;
  std::array<float, 256> probabilities_{};
};
}  // namespace silpack::webster
