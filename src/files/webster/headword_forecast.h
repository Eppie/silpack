#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/hash.h"
#include "files/webster/entry_state.h"

namespace silpack::webster {

// Look for spellings in alphabetical order after the previous headword.
// Other strong candidates are related forms that tend to come in
// succession, as in "dry", "dryer", "dryness". In a text with definitions,
// so are cross-references. The stream of headwords has none.
class HeadwordForecast {
 public:
  HeadwordForecast() { chances_.fill(1.0f / 256); }
  std::span<const float> chances() const { return chances_; }
  void next(std::uint8_t byte, const EntryState& state) {
    if (byte == closingTag(Element::kHeadword)) {
      observePair(previous_, state.headword());
      previous_ = state.headword();
      chances_.fill(1.0f / 256);
    }
    if (!reading_.empty() && !state.words().length()) {
      auto& mention = known_[reading_];
      ++mention.count;
      if (reference_) ++mention.references;
      reading_.clear();
    }
    if (state.element() == Element::kHeadword) {
      if (byte == openingTag(Element::kHeadword)) start();
      predict(state.headword(), state.headwordLength() == 0);
    } else if (state.words().length()) {
      reading_ = state.words().letters();
      reference_ = state.inlineElement() == Element::kReference;
    }
  }

 private:
  struct Mention {
    std::uint32_t count = 0, references = 0;
  };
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
    chances_.fill(0.0f);
    float total = 0;
    auto offer = [&](std::string_view spelling, float weight) {
      auto next = spelling.size() == prefix.size()
                      ? closingTag(Element::kHeadword)
                      : static_cast<std::uint8_t>(spelling[prefix.size()] & (first ? 0xDF : 0xFF));
      chances_[next] += weight;
      total += weight;
    };
    for (const auto& word : candidates_) {
      if (word.spelling.starts_with(prefix)) offer(word.spelling, word.score);
    }
    auto at = prefix > previous_ ? known_.lower_bound(prefix) : known_.upper_bound(previous_);
    for (std::size_t i = 0; i < 24 && at != known_.end() && at->first.starts_with(prefix); ++i, ++at) {
      const float count = static_cast<float>(at->second.count);
      const float reference = at->second.references ? 5.f : 1.f;
      float weight = reference * std::sqrt(std::min(16.0f, count)) / (static_cast<float>(i) + 1);
      offer(at->first, .08f * weight);
    }
    if (previous_.starts_with(prefix) && previous_.size() > prefix.size()) {
      const char lower = previous_[prefix.size()];
      for (char c = 'a'; c <= 'z'; ++c) {
        if (c >= lower) {
          auto next = static_cast<std::uint8_t>(c & (first ? 0xdf : 0xff));
          float weight = c == lower ? .9f : 0.01f;
          chances_[next] += weight;
          total += weight;
        }
      }
    }
    if (total == 0.0f) {
      chances_.fill(1.0f / 256);
      return;
    }
    for (auto& p : chances_) p = .02f / 256 + p * (.98f / total);
  }
  std::string previous_;
  std::string reading_;
  bool reference_ = false;
  std::map<std::string, Mention, std::less<>> known_;
  std::unordered_map<std::uint64_t, Changes> changes_;
  std::vector<Candidate> candidates_;
  std::array<float, 256> chances_{};
};
}  // namespace silpack::webster
