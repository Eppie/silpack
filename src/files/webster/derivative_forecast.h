#pragma once

#include <algorithm>
#include <array>
#include <cmath>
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
#include "files/webster/lexicon.h"

namespace silpack::webster {

// A related spelling can start halfway through the headword. Consider deleting
// a prefix or replacing a suffix. Learn the replacements in earlier entries,
// and favor candidates that occur in the decoded vocabulary of headwords.
class DerivativeForecast {
 public:
  DerivativeForecast() { probabilities_.fill(1.f / 256); }
  void use(const Lexicon& words) { lexicon_ = &words; }
  std::span<const float> probabilities() const { return probabilities_; }

  void next(std::uint8_t byte, const EntryState& s) {
    if (byte == openingTag(Element::kHeadword)) {
      finish();
      head_.clear();
      candidates_.clear();
      active_.clear();
      probabilities_.fill(1.f / 256);
    }
    if (s.element() == Element::kHeadword) return;
    if (byte == closingTag(Element::kHeadword)) {
      if (s.headword().size() >= 3 && s.headword().size() <= 32) {
        head_ = s.headword();
        suggest();
      }
    }
    if (head_.empty()) return;
    const auto letter = static_cast<std::uint8_t>(byte | 32);
    if (letter >= 'a' && letter <= 'z') {
      const auto n = word_.size();
      if (n < 33) word_.push_back(static_cast<char>(letter));
      std::erase_if(active_, [&](std::size_t index) {
        const auto& w = candidates_[index].spelling;
        return w.size() <= n || w[n] != letter;
      });
    } else {
      finish();
      active_.clear();
      const auto& w = s.words();
      const auto where = static_cast<std::uint64_t>(s.place());
      // Compare the frequency of this edit in this setting to its rate over the whole file.
      contexts_ = {where, hashOf({byte, where, w.previous(1)}) >> 49,
                   hashOf({s.partOfSpeech(), where}) >> 51};
      std::array<float, kKinds> scales;
      for (std::size_t kind = 0; kind < kKinds; ++kind) {
        float scale = 1.f;
        for (std::size_t k = 0; k < contexts_.size(); ++k) {
          const auto& counts = counts_[offsets_[k] + contexts_[k]];
          const auto mean = (base_.hits[kind] + 2.f) / (base_.total + 40.f);
          const float expected = mean * counts.total;
          scale *= (counts.hits[kind] + 2.f) / (expected + 2.f);
        }
        scales[kind] = std::sqrt(std::min(1e6f, scale));
      }
      for (std::size_t i = 0; i < candidates_.size(); ++i) {
        auto& candidate = candidates_[i];
        candidate.weight = candidate.prior * scales[candidate.kind];
        active_.push_back(i);
      }
    }
    forecast(s);
  }

 private:
  enum Kind : std::size_t { kSame, kRemovePrefix, kShorter, kLonger, kChanged, kKinds };
  struct Candidate {
    std::string spelling;
    float prior;
    Kind kind;
    float weight = 0;
  };
  struct Change {
    std::string replacement;
    float count = 0;
  };
  struct Counts {
    float total = 0;
    std::array<float, kKinds> hits{};
    void add(Kind kind) {
      ++total;
      if (kind != kKinds) ++hits[kind];
    }
  };

  bool inLexicon(std::string_view word) const {
    int node = 0;
    for (auto c : word) {
      node = lexicon_->at(node).next[static_cast<std::size_t>(c - 'a')];
      if (node < 0) return false;
    }
    return lexicon_->at(node).role != Lexicon::kForms;
  }

  // The same stem can give several candidates. Their masses are combined letter by letter.
  void suggest() {
    candidates_.clear();
    candidates_.push_back({head_, 1.f, kSame});
    for (std::size_t n = 1; n + 3 <= head_.size() && n <= 12; ++n) {
      auto tail = head_.substr(n);
      const auto found = prefix_.find(hashText(std::string_view(head_).substr(0, n)));
      const float count = found == prefix_.end() ? 0.f : found->second;
      const float lexical = inLexicon(tail) ? 1.f : .05f;
      candidates_.push_back({tail, lexical * (count + 1.f) / (count + 12.f), kRemovePrefix});
    }
    for (std::size_t n = 0; n + 3 <= head_.size() && n <= 9; ++n) {
      const auto common = head_.size() - n;
      const auto stem = head_.substr(0, common);
      const auto old = std::string_view(head_).substr(common);
      const auto found = changes_.find(hashText(old));
      if (n > 0 && inLexicon(stem)) candidates_.push_back({stem, .025f, kShorter});
      if (found == changes_.end()) continue;
      const auto& options = found->second;
      float total = 0;
      for (const auto& c : options) total += c.count;
      for (const auto& c : options) {
        auto spelling = stem + c.replacement;
        const float lexical = inLexicon(spelling) ? 1.f : .12f;
        float score = lexical * (c.count / (total + 6.f));
        if (score < .001f) continue;
        Kind kind = n == 0 ? kLonger : c.replacement.empty() ? kShorter : kChanged;
        candidates_.push_back({std::move(spelling), score, kind});
      }
    }
    if (candidates_.size() > 64) {
      std::stable_sort(candidates_.begin(), candidates_.end(),
                       [](const auto& a, const auto& b) { return a.prior > b.prior; });
      candidates_.resize(64);
    }
  }
  // Record the exact change only after a separator proves where the word ended.
  void finish() {
    if (word_.empty()) return;
    Kind kind = kKinds;
    if (word_ == head_)
      kind = kSame;
    else if (word_.size() >= 3 && word_.size() <= 32) {
      const auto n = static_cast<std::size_t>(
          std::mismatch(word_.begin(), word_.end(), head_.begin(), head_.end()).first - word_.begin());
      if (n >= 3 && head_.size() - n <= 9 && word_.size() - n <= 10) {
        kind = n == head_.size() ? kLonger : n == word_.size() ? kShorter : kChanged;
        auto& options = changes_[hashText(std::string_view(head_).substr(n))];
        std::string_view tail = std::string_view(word_).substr(n);
        auto found = std::ranges::find(options, tail, &Change::replacement);
        if (found != options.end())
          ++found->count;
        else if (options.size() < 64)
          options.push_back({std::string(tail), 1.f});
      }
      if (head_.size() > word_.size() && head_.ends_with(word_)) {
        kind = kRemovePrefix;
        ++prefix_[hashText(std::string_view(head_).substr(0, head_.size() - word_.size()))];
      }
    }
    base_.add(kind);
    for (std::size_t k = 0; k < contexts_.size(); ++k) counts_[offsets_[k] + contexts_[k]].add(kind);
    word_.clear();
  }
  void forecast(const EntryState& state) {
    probabilities_.fill(.002f / 256);
    float total = .002f;
    const auto at = word_.size();
    for (auto i : active_) {
      const auto& c = candidates_[i];
      total += c.weight;
      if (at == c.spelling.size()) {
        const auto tag = state.inlineElement();
        const float end = tag == Element::kNone ? c.weight : c.weight * .2f;
        if (tag != Element::kNone) probabilities_[closingTag(tag)] += .8f * c.weight;
        probabilities_[' '] += .65f * end;
        probabilities_[','] += .12f * end;
        probabilities_['.'] += .15f * end;
        probabilities_[';'] += .08f * end;
      } else {
        auto letter = static_cast<std::uint8_t>(c.spelling[at]);
        const auto cap = at == 0 ? .15f * c.weight : 0.f;
        probabilities_[letter] += c.weight - cap;
        if (cap > 0) probabilities_[letter - 32u] += cap;
      }
    }
    for (auto& p : probabilities_) p /= total;
  }
  const Lexicon* lexicon_ = nullptr;
  std::string head_, word_;
  std::unordered_map<std::uint64_t, std::vector<Change>> changes_;
  std::unordered_map<std::uint64_t, float> prefix_;
  std::vector<Candidate> candidates_;
  std::vector<std::size_t> active_;
  std::array<std::size_t, 3> contexts_{};
  static constexpr std::array<std::size_t, 3> offsets_ = {0, 512, 512 + 32768};
  std::vector<Counts> counts_{512 + 32768 + 8192};
  Counts base_{};
  std::array<float, 256> probabilities_{};
};
}  // namespace silpack::webster
