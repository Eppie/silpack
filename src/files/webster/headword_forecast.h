#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/hash.h"
#include "files/webster/entry_state.h"

namespace silpack::webster {

// Forecasts the spelling of the next headword in alphabetical order. Strong candidates are
// related forms, which tend to come in succession, as in "dry", "dryer", "dryness".
class HeadwordForecast {
 public:
  HeadwordForecast() { probabilities_.fill(1.0f / 256); }
  std::span<const float> probabilities() const { return probabilities_; }
  void next(std::uint8_t byte, const EntryState& state) {
    if (byte == closingTag(Element::kHeadword)) {
      observePair(previous_, state.headword());
      previous_ = state.headword();
      probabilities_.fill(1.0f / 256);
    }
    if (state.element() == Element::kHeadword) {
      if (byte == openingTag(Element::kHeadword)) start();
      predict(state.headword(), state.headwordLength() == 0);
    }
  }

 private:
  struct Replacement {
    std::string tail;
    std::uint32_t count = 0;
  };
  struct Changes {
    std::vector<Replacement> options;
    std::uint32_t total = 0;
  };
  struct Candidate {
    std::string spelling;
    float score;
  };

  void observePair(std::string_view before, std::string_view after) {
    auto shared = static_cast<std::size_t>(
        std::mismatch(before.begin(), before.end(), after.begin(), after.end()).first - before.begin());
    if (shared < 3 || before.size() - shared > 5 || after.size() - shared > 10) return;
    for (std::size_t stem = shared; stem >= std::max<std::size_t>(shared - 3, 2); --stem) {
      auto old = before.substr(stem);
      auto& changes = changes_[hashText(old)];
      ++changes.total;
      const auto replacement = after.substr(stem);
      auto& options = changes.options;
      auto found = std::ranges::find(options, replacement, &Replacement::tail);
      if (found == options.end()) {
        if (options.size() < 128) options.push_back({std::string(replacement), 1});
      } else
        ++found->count;
    }
  }

  void start() {
    candidates_.clear();
    for (std::size_t n = 0; n <= std::min<std::size_t>(previous_.size(), 8); ++n) {
      auto base = previous_.size() - n;
      auto found = changes_.find(hashText(std::string_view(previous_).substr(base)));
      if (found == changes_.end()) continue;
      const auto& choices = found->second;
      float weight =
          std::min(4.0f, static_cast<float>(1u << n)) / (36.0f + static_cast<float>(choices.total));
      for (const auto& r : choices.options) {
        if (r.count < 2) continue;
        auto spelling = previous_.substr(0, base) + r.tail;
        if (spelling > previous_)
          candidates_.push_back({std::move(spelling), weight * static_cast<float>(r.count)});
      }
    }
    candidates_.push_back({previous_, .5f});
  }

  void predict(std::string_view prefix, bool first) {
    probabilities_.fill(0.0f);
    float total = 0;
    auto offer = [&](std::string_view spelling, float weight) {
      auto next = spelling.size() == prefix.size()
                      ? closingTag(Element::kHeadword)
                      : static_cast<std::uint8_t>(spelling[prefix.size()] & (first ? 0xDF : 0xFF));
      probabilities_[next] += weight;
      total += weight;
    };
    for (const auto& word : candidates_) {
      if (word.spelling.starts_with(prefix)) offer(word.spelling, word.score);
    }
    if (previous_.starts_with(prefix) && previous_.size() > prefix.size()) {
      const char lower = previous_[prefix.size()];
      for (char c = 'a'; c <= 'z'; ++c) {
        if (c >= lower) {
          auto next = static_cast<std::uint8_t>(c & (first ? 0xdf : 0xff));
          float weight = c == lower ? .9f : 0.01f;
          probabilities_[next] += weight;
          total += weight;
        }
      }
    }
    if (total == 0.0f) {
      probabilities_.fill(1.0f / 256);
      return;
    }
    for (auto& p : probabilities_) p = .02f / 256 + p * (.98f / total);
  }
  std::string previous_;
  std::unordered_map<std::uint64_t, Changes> changes_;
  std::vector<Candidate> candidates_;
  std::array<float, 256> probabilities_{};
};
}  // namespace silpack::webster
