#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

#include "core/model/sequence_network.h"

namespace silpack {

// A word-level network that forecasts text one byte at a time. Between the first
// letter of a word and its end, keep the cells still but switch output weights at
// each prefix. For example, after "to" the choices might include 'n', 'p', and a
// space for the word "to" itself. Train the shared cells from all these choices.
class PrefixNetwork {
 public:
  explicit PrefixNetwork(const SequenceNetwork::Options& options) : network_(options) { forecastStart(); }

  // For a letter, pass the hash of the word up to and including it, with an empty
  // token list. At a word boundary, pass the tokens for the recurrent step instead.
  void next(std::uint8_t byte, std::uint64_t hash, std::span<const std::uint32_t> tokens) {
    if (start_)
      network_.learn(byte);
    else if (prefix_)
      learnLetter(byte);

    start_ = !tokens.empty();
    if (start_) {
      network_.advance(tokens);
      forecastStart();
    } else {
      forecastLetter(hash);
    }
  }
  SequenceNetwork& network() { return network_; }
  void continueFrom(PrefixNetwork& other) {
    network_.continueFrom(other.network_);
    chances_ = other.chances_;
    prefixes_ = other.prefixes_;
    prefix_ = nullptr;
    for (const auto& [hash, prefix] : other.prefixes_) {
      if (&prefix == other.prefix_) prefix_ = &prefixes_.at(hash);
    }
    nextItem_ = other.nextItem_;
    start_ = other.start_;
  }
  std::span<const float> chances() const { return chances_; }

 private:
  struct Continuation {
    std::uint8_t byte;
    std::uint32_t item;
  };
  struct Prefix {
    std::vector<Continuation> known;
    std::uint32_t other = 0;
  };
  static constexpr std::uint32_t kMaxItems = 1 << 20;

  void forecastStart() {
    const auto chances = network_.forecast(output_);
    std::copy(chances.begin(), chances.end(), chances_.begin());
  }

  void learnLetter(std::uint8_t byte) {
    auto& known = prefix_->known;
    if (known.empty()) {
      // Don't allocate network weights for a prefix until it occurs a second time.
      known.push_back({byte, 0});
      return;
    }
    const auto found = std::ranges::find(known, byte, &Continuation::byte);
    network_.learnAmong(static_cast<std::size_t>(found - known.begin()));
    if (found == known.end() && nextItem_ < kMaxItems) known.push_back({byte, nextItem_++});
  }

  void forecastLetter(std::uint64_t hash) {
    const auto found = prefixes_.find(hash);
    if (found != prefixes_.end()) {
      prefix_ = &found->second;
    } else if (prefixes_.size() < kMaxItems) {
      prefix_ = &prefixes_[hash];
    } else {
      prefix_ = nullptr;
    }
    if (prefix_ && !prefix_->known.empty() && prefix_->other == 0) {
      if (nextItem_ + 1 < kMaxItems) {
        prefix_->other = nextItem_++;
        prefix_->known.front().item = nextItem_++;
      } else {
        prefix_ = nullptr;
      }
    }
    if (!prefix_ || prefix_->known.empty()) {
      chances_.fill(1.0f / 256);
      return;
    }

    // New continuations share one extra item until their first appearance.
    items_.clear();
    for (const auto& choice : prefix_->known) items_.push_back(choice.item);
    items_.push_back(prefix_->other);
    const auto chances = network_.forecastAmong(items_);
    chances_.fill(chances.back() / 256);
    for (std::size_t i = 0; i < prefix_->known.size(); ++i) chances_[prefix_->known[i].byte] += chances[i];
  }

  SequenceNetwork network_;
  std::size_t output_ = network_.addOutput(256);
  std::array<float, 256> chances_{};
  std::unordered_map<std::uint64_t, Prefix> prefixes_;
  std::vector<std::uint32_t> items_;
  Prefix* prefix_ = nullptr;
  std::uint32_t nextItem_ = 1;
  bool start_ = true;
};

}  // namespace silpack
