#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "core/bytes.h"
#include "core/hash.h"
#include "files/webster/entry_state.h"
#include "files/webster/markup_codes.h"

namespace silpack::webster {

// An index of the headwords transmitted at the start of the archive. Store
// weights by grammatical form at every prefix. Each worker can use its own
// estimate of which forms are likely when scoring the next letter.
// The index is read-only and shared between all sections of the dictionary.
class Lexicon {
 public:
  enum Form : std::size_t { kOther, kNoun, kAdjective, kVerb, kAdverb, kPlural, kPast, kProgressive, kForms };
  using Weights = std::array<float, kForms>;
  struct Node {
    std::array<int, 26> next;
    Weights weight{};    // All words beginning with this prefix.
    Weights end{};       // Only words ending here.
    Form role = kForms;  // The most strongly supported form, if any.
    Node() { next.fill(-1); }
  };
  static std::uint8_t letter(std::uint8_t byte) {
    auto b = static_cast<std::uint8_t>(byte | 32);
    return b >= 'a' && b <= 'z' ? b : plainLetter(byte);
  }
  explicit Lexicon(ByteView headings) {
    std::string word;
    for (auto b : headings) {
      auto c = letter(b);
      if (c) {
        if (word.size() <= 64) word += static_cast<char>(c);
      } else if (!word.empty()) {
        if (word.size() <= 64) addForms(word);
        word.clear();
      }
    }
  }
  const Node& at(int index) const { return nodes_[static_cast<std::size_t>(index)]; }

 private:
  // Rough classes inferred entirely from spelling. The model learns which
  // classes tend to follow each word and appear in each kind of markup.
  static Form role(const std::string& w) {
    if (w.size() < 4) return kOther;
    if (w.ends_with("ly")) return kAdverb;
    if (w.ends_with("ness") || w.ends_with("tion") || w.ends_with("ity") || w.ends_with("ment") ||
        w.ends_with("ance") || w.ends_with("ence") || w.ends_with("er") || w.ends_with("ship") ||
        w.ends_with("ism") || w.ends_with("ist"))
      return kNoun;
    if (w.ends_with("ous") || w.ends_with("able") || w.ends_with("ive") || w.ends_with("ic") ||
        w.ends_with("al") || w.ends_with("ful") || w.ends_with("less"))
      return kAdjective;
    if (w.ends_with("ize") || w.ends_with("ify") || w.ends_with("ate")) return kVerb;
    if (w.ends_with("ed")) return kPast;
    if (w.ends_with("ing")) return kProgressive;
    return kOther;
  }
  void addForms(const std::string& word) {
    add(word, 1.f, role(word));
    if (word.size() <= 2) return;
    // Some inflections are headwords themselves. Give the possible forms of
    // other words smaller weights so references can still use them.
    add(word + "s", .25f, kPlural);
    add(word + "ly", .04f, kAdverb);
    add(word + "es", .05f, kPlural);
    auto stem = word;
    if (stem.back() == 'e') stem.pop_back();
    add(stem + "ed", .1f, kPast);
    add(stem + "ing", .12f, kProgressive);
    if (word.back() == 'y') add(word.substr(0, word.size() - 1) + "ies", .08f, kPlural);
  }
  void add(const std::string& word, float amount, Form category) {
    // Prefer shorter words when weighting the alternatives.
    for (std::size_t i = 0; i < word.size(); ++i) amount *= .78f;
    std::size_t node = 0;
    for (char c : word) {
      const auto code = static_cast<std::size_t>(c - 'a');
      auto next = nodes_[node].next[code];
      if (next < 0) {
        if (nodes_.size() >= 1u << 21) return;
        next = static_cast<int>(nodes_.size());
        nodes_[node].next[code] = next;
        nodes_.emplace_back();
      }
      node = static_cast<std::size_t>(next);
      nodes_[node].weight[category] += amount;
    }
    auto& terminal = nodes_[node];
    terminal.end[category] += amount;
    if (terminal.role == kForms || terminal.end[category] > terminal.end[terminal.role])
      terminal.role = category;
  }
  std::vector<Node> nodes_{1};
};

// Follow each word through the lexicon, starting with its first letter.
class LexiconForecast {
 public:
  LexiconForecast() { probabilities_.fill(1.f / 256); }
  void use(const Lexicon& words) { words_ = &words; }
  std::span<const float> probabilities() const { return probabilities_; }
  void next(std::uint8_t byte, const EntryState& state) {
    if (!words_) return;
    const auto c = Lexicon::letter(byte);
    if (!c) {
      if (node_ != 0) {
        // Wait for the word boundary before training on the complete form.
        const auto label = node_ < 0 ? Lexicon::kForms : words_->at(node_).role;
        if (label != Lexicon::kForms) {
          base_.add(label);
          for (auto key : keys_) hist_[key].add(label);
        }
        // Keep two forms, reserving zero for unknown words.
        constexpr std::size_t radix = Lexicon::kForms + 1;
        const auto digit = label == Lexicon::kForms ? 0 : label + 1;
        roles_ = (roles_ * radix + digit) % (radix * radix);
      }
      node_ = 0;
    } else if (node_ >= 0) {
      if (node_ == 0) start(state);
      node_ = words_->at(node_).next[c - 'a'];
    }
    if (node_ <= 0 || state.element() == Element::kHeadword) {
      probabilities_.fill(1.f / 256);
      return;
    }
    const auto& node = words_->at(node_);
    const auto score = [&](const Lexicon::Weights& weights) {
      float sum = 0;
      for (std::size_t i = 0; i < Lexicon::kForms; ++i) sum += weights[i] * prior_[i];
      return sum;
    };
    std::array<float, 27> w{};
    w[26] = score(node.end);
    for (std::size_t i = 0; i < 26; ++i)
      if (node.next[i] >= 0) w[i] = score(words_->at(node.next[i]).weight);
    float total = w[26];
    for (std::size_t i = 0; i < 26; ++i) total += w[i];
    if (total == 0) {
      probabilities_.fill(1.f / 256);
      return;
    }
    probabilities_.fill(.005f / 256);
    const float scale = .995f / total;
    for (std::size_t i = 0; i < 26; ++i) probabilities_['a' + i] += w[i] * scale;
    auto end = w[26] * scale;
    if (state.inlineElement() != Element::kNone) {
      probabilities_[closingTag(state.inlineElement())] += .7f * end;
      end *= .3f;
    }
    probabilities_[' '] += .7f * end;
    probabilities_[','] += .16f * end;
    probabilities_['.'] += .14f * end;
  }

 private:
  struct Counts {
    std::array<std::uint32_t, Lexicon::kForms> uses{};
    std::uint32_t total = 0;
    void add(Lexicon::Form label) {
      ++uses[label];
      ++total;
    }
  };
  Counts base_;
  std::vector<Counts> hist_{65536};
  Lexicon::Weights prior_{};
  std::array<std::size_t, 4> keys_{};
  std::size_t roles_ = 0;
  void start(const EntryState& s) {
    const auto& w = s.words();
    keys_ = {hashOf({w.previous(1), 1}) >> 48, hashOf({roles_, w.wordsSincePunctuation() > 0, 2}) >> 48,
             hashOf({s.place(), static_cast<unsigned>(s.inlineElement()), 3}) >> 48,
             hashOf({s.partOfSpeech(), s.place(), std::min<std::size_t>(w.wordsInSentence(), 5), 4}) >> 48};
    // Reweight by the odds of each form in this setting relative to
    // its overall frequency. Smooth rare contexts toward a neutral ratio.
    for (std::size_t i = 0; i < Lexicon::kForms; ++i) {
      const float base = (static_cast<float>(base_.uses[i]) + 10.f) /
                         (static_cast<float>(base_.total) + 10.f * Lexicon::kForms);
      const auto ratio = [&](std::size_t k) {
        const auto& freq = hist_[keys_[k]];
        return (static_cast<float>(freq.uses[i]) / base + 30.f) / (static_cast<float>(freq.total) + 30.f);
      };
      const auto lexical = ratio(0);
      float weight = std::sqrt((.4f * lexical + .6f * ratio(1)) * (.6f * ratio(2) + .4f * ratio(3)));
      weight = .35f * weight + .65f * std::sqrt(weight * lexical);
      // Cross-references mostly cite the uninflected headword.
      if (s.inlineElement() == Element::kReference && i >= Lexicon::kPlural) weight *= .15f;
      prior_[i] = std::clamp(weight, .04f, 20.f);
    }
  }
  const Lexicon* words_ = nullptr;
  std::array<float, 256> probabilities_;
  int node_ = 0;
};
}  // namespace silpack::webster
