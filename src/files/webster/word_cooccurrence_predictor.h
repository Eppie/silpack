#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "files/webster/entry_state.h"

namespace silpack::webster {

// If a word was used in other definitions, their other words are likely too. Follow the
// spellings of these candidates in parallel as the letters of a new word arrive.
class WordCooccurrencePredictor {
 public:
  WordCooccurrencePredictor() { probabilities_.fill(1.0f / 256); }
  void next(std::uint8_t byte, const EntryState& state);
  /// Save the words from each completed block so other sections can learn their associations.
  void clearAdditions() {
    additions_.clear();
    collecting_ = true;
    newEntry_ = true;
  }
  void import(const WordCooccurrencePredictor& other);
  std::span<const float> probabilities() const { return probabilities_; }
  std::size_t support() const { return support_; }
  std::size_t favorite() const { return favorite_; }

 private:
  using Id = std::uint32_t;
  static constexpr std::size_t kNearby = 192;
  static constexpr std::size_t kAnchors = 10;
  struct Word {
    std::string spelling;
    std::uint32_t count = 0;
    std::uint32_t added = 0;
    std::array<Id, kNearby> nearby{};
    void link(Id id) { nearby[added++ % kNearby] = id; }
  };
  struct Candidate {
    Id id;
    float weight;
  };

  struct Addition {
    std::string spelling;
    bool head;
    bool newEntry;
  };
  std::vector<Addition> additions_;
  bool collecting_ = false;
  bool newEntry_ = true;

  void addWord();
  void associate(const std::string& spelling, bool head);
  void start();
  void forecast();
  void normalize(float sum, std::size_t count);

  std::unordered_map<std::uint64_t, Id> byHash_;
  std::vector<Word> words_;
  // Scoring a list uses only these two fields from each related word.
  // Keep them together instead of stepping over 192 links per lookup.
  struct Initial {
    float divisor;
    std::uint8_t letter;
  };
  std::vector<Initial> initials_;
  std::array<std::vector<Candidate>, 26> byInitial_;
  std::uint32_t total_ = 0;
  std::array<Id, kAnchors> anchors_{};
  std::size_t count_ = 0;
  Id head_ = 0;
  bool readingHead_ = false;
  std::string current_;
  std::array<float, 256> probabilities_{};
  std::vector<Candidate> active_;
  std::size_t support_ = 0;
  std::size_t favorite_ = 0;
};

}  // namespace silpack::webster
