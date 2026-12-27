#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "core/bytes.h"
#include "files/webster/entry_state.h"
#include "files/webster/markup_codes.h"

namespace silpack::webster {

// An index of the headwords transmitted at the start of the archive. Store
// weights at every prefix so one lookup gives all its possible continuations.
// The index is read-only and shared between all sections of the dictionary.
class Lexicon {
 public:
  struct Node {
    std::array<int, 26> next;
    std::array<float, 27> weight{};  // a through z, then end of word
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
  void addForms(const std::string& word) {
    add(word, 1.f);
    if (word.size() <= 2) return;
    // Some inflections are headwords themselves. Give the possible forms of
    // other words smaller weights so references can still use them.
    add(word + "s", .25f);
    add(word + "ly", .04f);
    add(word + "es", .05f);
    auto stem = word;
    if (stem.back() == 'e') stem.pop_back();
    add(stem + "ed", .1f);
    add(stem + "ing", .12f);
    if (word.back() == 'y') add(word.substr(0, word.size() - 1) + "ies", .08f);
  }
  void add(const std::string& word, float amount) {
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
      nodes_[node].weight[code] += amount;
      node = static_cast<std::size_t>(next);
    }
    nodes_[node].weight[26] += amount;
  }
  std::vector<Node> nodes_{1};
};

// Follow each word through the lexicon, starting with its first letter.
class LexiconForecast {
 public:
  LexiconForecast() { chances_.fill(1.f / 256); }
  void use(const Lexicon& words) { words_ = &words; }
  std::span<const float> chances() const { return chances_; }
  void next(std::uint8_t byte, const EntryState& state) {
    if (!words_) return;
    const auto c = Lexicon::letter(byte);
    if (!c) {
      node_ = 0;
    } else if (node_ >= 0) {
      node_ = words_->at(node_).next[c - 'a'];
    }
    if (node_ <= 0 || state.element() == Element::kHeadword) {
      chances_.fill(1.f / 256);
      return;
    }
    const auto& w = words_->at(node_).weight;
    float total = w[26];
    for (std::size_t i = 0; i < 26; ++i) total += w[i];
    if (total == 0) {
      chances_.fill(1.f / 256);
      return;
    }
    chances_.fill(.005f / 256);
    const float scale = .995f / total;
    for (std::size_t i = 0; i < 26; ++i) chances_['a' + i] += w[i] * scale;
    auto end = w[26] * scale;
    if (state.inlineElement() != Element::kNone) {
      chances_[closingTag(state.inlineElement())] += .7f * end;
      end *= .3f;
    }
    chances_[' '] += .7f * end;
    chances_[','] += .16f * end;
    chances_['.'] += .14f * end;
  }

 private:
  const Lexicon* words_ = nullptr;
  std::array<float, 256> chances_;
  int node_ = 0;
};
}  // namespace silpack::webster
