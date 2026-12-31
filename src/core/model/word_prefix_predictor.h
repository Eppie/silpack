#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/array.h"
#include "core/map.h"
#include "core/model/gru_predictor.h"

namespace silpack {

// A word-level network that forecasts text one byte at a time. Between the first
// letter of a word and its end, keep the cells still but switch output weights at
// each prefix. For example, after "to" the choices might include 'n', 'p', and a
// space for the word "to" itself. Train the shared cells from all these choices.
class WordPrefixPredictor {
 public:
  explicit WordPrefixPredictor(const GruPredictor::Options& options) : network_(options) { forecastStart(); }

  // For a letter, pass the hash of the word up to and including it, with an empty
  // token list. At a word boundary, pass the tokens for the recurrent step instead.
  void next(std::uint8_t byte, std::uint64_t hash, std::span<const std::uint32_t> tokens) {
    learn(byte);
    forecast(hash, tokens);
  }

  // Separating the two operations lets a caller review complete words
  // after learning the previous one and before forecasting the next.
  void learn(std::uint8_t byte) {
    if (start_)
      network_.learn(byte);
    else if (sharing_)
      learnShared(byte);
    else if (prefix_)
      learnLetter(byte);
  }
  void forecast(std::uint64_t hash, std::span<const std::uint32_t> tokens) {
    start_ = !tokens.empty();
    if (start_) {
      network_.advance(tokens);
      forecastStart();
    } else {
      forecastLetter(hash);
    }
  }
  GruPredictor& network() { return network_; }
  void continueFrom(WordPrefixPredictor& other) {
    network_.continueFrom(other.network_);
    probabilities_ = other.probabilities_;
    prefixes_ = other.prefixes_;
    prefix_ = nullptr;
    other.prefixes_.forEach([&](const auto& item) {
      const auto& [hash, prefix] = item;
      if (&prefix == other.prefix_) prefix_ = &prefixes_.at(hash);
    });
    nextItem_ = other.nextItem_;
    start_ = other.start_;
    hash_ = other.hash_;
    choices_ = other.choices_;
  }
  // Workers begin from the same vocabulary. During each block, defer new
  // choices so they can be numbered identically on all workers at its end.
  void beginBlock() {
    sharing_ = true;
    additions_.clear();
    network_.prepareSharing(nextItem_);
  }

  // Include our own block too, in the same order as every other worker.
  void import(const WordPrefixPredictor& other) {
    for (const auto& [hash, byte] : other.additions_) {
      if (prefixes_.size() >= kMaxItems && !prefixes_.contains(hash)) continue;
      auto& prefix = prefixes_[hash];
      if (prefix.known.empty()) {
        prefix.known.push_back({byte, 0});
        continue;
      }
      if (!assignItems(prefix)) continue;
      if (nextItem_ < kMaxItems &&
          std::ranges::find(prefix.known, byte, &Continuation::byte) == prefix.known.end())
        prefix.known.push_back({byte, nextItem_++});
    }
  }

  std::span<const float> probabilities() const { return probabilities_; }

 private:
  struct Continuation {
    std::uint8_t byte;
    std::uint32_t item;
  };
  struct Prefix {
    Array<Continuation> known;
    std::uint32_t other = 0;
  };
  static constexpr std::uint32_t kMaxItems = 1 << 20;

  void forecastStart() {
    const auto probabilities = network_.forecast(outputHead_);
    std::copy(probabilities.begin(), probabilities.end(), probabilities_.begin());
  }

  void learnLetter(std::uint8_t byte) {
    auto& known = prefix_->known;
    if (known.empty()) {
      // Don't allocate network weights for a prefix until it occurs a second time.
      known.push_back({byte, 0});
      return;
    }
    const auto found = std::ranges::find(known, byte, &Continuation::byte);
    network_.updateCandidates(static_cast<std::size_t>(found - known.begin()));
    if (found == known.end() && nextItem_ < kMaxItems) known.push_back({byte, nextItem_++});
  }

  // Item zero marks a continuation seen only once.
  bool assignItems(Prefix& prefix) {
    if (prefix.other) return true;
    if (nextItem_ + 1 >= kMaxItems) return false;
    prefix.other = nextItem_++;
    prefix.known.front().item = nextItem_++;
    return true;
  }

  void learnShared(std::uint8_t byte) {
    // A block may have ended between forecasting this letter and learning
    // it. Only choices present at forecast time contributed to its score.
    if (choices_) {
      const auto known = std::span(prefix_->known).first(choices_);
      const auto found = std::ranges::find(known, byte, &Continuation::byte);
      network_.updateCandidates(static_cast<std::size_t>(found - known.begin()));
      if (found != known.end()) return;
    }
    additions_.push_back({hash_, byte});
  }

  void forecastLetter(std::uint64_t hash) {
    hash_ = hash;
    choices_ = 0;
    const auto found = prefixes_.find(hash);
    if (found != prefixes_.end()) {
      prefix_ = &found->second;
    } else if (!sharing_ && prefixes_.size() < kMaxItems) {
      prefix_ = &prefixes_[hash];
    } else {
      prefix_ = nullptr;
    }
    if (prefix_ && !prefix_->known.empty() && prefix_->other == 0) {
      if (sharing_ || !assignItems(*prefix_)) prefix_ = nullptr;
    }
    if (!prefix_ || prefix_->known.empty()) {
      probabilities_.fill(1.0f / 256);
      return;
    }

    // New continuations share one extra item until their first appearance.
    choices_ = prefix_->known.size();
    items_.clear();
    for (const auto& choice : prefix_->known) items_.push_back(choice.item);
    items_.push_back(prefix_->other);
    const auto probabilities = network_.predictCandidates(items_);
    probabilities_.fill(probabilities.back() / 256);
    for (std::size_t i = 0; i < prefix_->known.size(); ++i)
      probabilities_[prefix_->known[i].byte] += probabilities[i];
  }

  GruPredictor network_;
  std::size_t outputHead_ = network_.addOutputHead(256);
  std::array<float, 256> probabilities_{};
  HashMap<std::uint64_t, Prefix> prefixes_;
  Array<std::uint32_t> items_;
  Prefix* prefix_ = nullptr;
  std::uint32_t nextItem_ = 1;
  bool start_ = true;
  struct Addition {
    std::uint64_t hash;
    std::uint8_t byte;
  };
  Array<Addition> additions_;
  std::uint64_t hash_ = 0;
  std::size_t choices_ = 0;
  bool sharing_ = false;
};

}  // namespace silpack
