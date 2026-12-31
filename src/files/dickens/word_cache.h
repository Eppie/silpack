#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

#include "files/dickens/word_codes.h"

namespace silpack::dickens {

// A word may be frequent only in one story, or be used mostly by one character.
// Score it against the other members of its class using the gaps between its
// occurrences, its spelling and the words that introduce it.
class WordCache {
 public:
  void forecast(std::size_t group, bool capital, std::span<const float> network);
  void learn(std::size_t item);
  void next(std::uint64_t identity, std::size_t group);
  void separator(std::uint8_t byte);
  void selectBlock(std::size_t block);
  std::span<const float> probabilities() const { return probabilities_; }

 private:
  // Keep a sample of a word's neighbors, including occasions on which it
  // followed them and occasions on which it came first.
  struct Link {
    unsigned group, item;
  };
  static constexpr unsigned kNeighbors = 160;
  static constexpr unsigned kAnchors = 12;
  std::array<Link, kAnchors> anchors_{};
  unsigned stored_ = 0;
  // Keep the links out of the word array. Scoring visits every word but
  // uses only the links from a few recently observed words.
  struct Neighbors {
    std::array<Link, kNeighbors> neighbors;
    unsigned associations = 0;
    void connect(Link other) { neighbors[associations++ % kNeighbors] = other; }
  };
  struct Word {
    unsigned thisBook = 0;
    unsigned inBook = 0;
    unsigned paragraphs = 0;
    unsigned longest = 0;
    unsigned ordinary = 0;
    unsigned names = 0;
    unsigned beginning = 0;
    unsigned first = 0;
    unsigned paragraph = 0;
    float story = 0;
    unsigned count = 0;
    unsigned capitals = 0;
    unsigned quoted = 0;
    unsigned last = 0;
    unsigned gap = 0;
    float recent = 0;
    float chapter = 0;
  };
  struct Group {
    std::vector<Word> words;
    std::vector<Neighbors> links;
    unsigned singletons = 0;
    unsigned total = 0;
  };
  struct Weight {
    float value = 0;
    float squares = 0;
  };
  struct Follower {
    unsigned time;
    unsigned item;
    unsigned count;
  };
  using List = std::vector<Follower>;
  static constexpr std::size_t kSources = 7;
  static constexpr std::size_t kCommon = 32;
  static constexpr std::size_t kInputs = kCommon + 2 * kSources;
  using Features = std::array<unsigned, kInputs>;
  std::array<Weight, 1 << 17> weights_{};
  std::array<Group, kClasses> groups_;
  std::unordered_map<std::uint64_t, List> followers_;
  std::array<std::uint64_t, kSources> keys_{};
  std::array<std::uint64_t, 4> history_{};
  std::size_t previousGroup_ = 0, group_ = 0;
  std::vector<float> affinity_;
  unsigned paragraph_ = 0;
  unsigned book_ = 0;
  unsigned breaks_ = 0;
  unsigned time_ = 0;
  bool quoted_ = false, capital_ = false, sentence_ = true;
  std::vector<Features> features_;
  std::vector<float> wordProbabilities_;
  std::array<float, 256> probabilities_{};
};
}  // namespace silpack::dickens
