#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/lcg32.h"
#include "core/model/word_prefix_predictor.h"

namespace silpack::reymont {

// The recurrent state advances once per word. Train again on earlier
// passages with a separate state, including all their spelling choices.
class WordReview {
 public:
  explicit WordReview(const GruPredictor::Options& options) : model_(options), window_(options.bpttWindow) {}

  void next(std::uint8_t byte, std::uint64_t hash, std::span<const std::uint32_t> tokens) {
    model_.learn(byte);
    if (!examples_.empty()) examples_.back().letters.push_back({byte, hash});
    if (!tokens.empty()) {
      if (!examples_.empty() && examples_.size() % window_ == 0) review();
      examples_.emplace_back().tokens.assign(tokens.begin(), tokens.end());
    }
    model_.forecast(hash, tokens);
  }

  std::span<const float> probabilities() const { return model_.probabilities(); }

 private:
  struct Letter {
    std::uint8_t byte;
    std::uint64_t prefix;
  };
  struct Example {
    std::vector<std::uint32_t> tokens;
    std::vector<Letter> letters;
  };

  void review() {
    model_.network().swapHiddenState(state_);
    for (int pass = 0; pass < 2; ++pass) {
      random_ = nextLcg32(random_);
      const auto positions = examples_.size() - window_ + 1;
      const auto first = (static_cast<std::uint64_t>(random_) * positions) >> 32;
      for (const auto& word : std::span(examples_).subspan(first, window_)) {
        model_.forecast(0, word.tokens);
        model_.learn(word.letters.front().byte);
        for (std::size_t i = 1; i < word.letters.size(); ++i) {
          model_.forecast(word.letters[i - 1].prefix, {});
          model_.learn(word.letters[i].byte);
        }
      }
    }
    model_.network().swapHiddenState(state_);
  }

  WordPrefixPredictor model_;
  std::size_t window_;
  std::uint32_t random_ = 4043;
  std::vector<Example> examples_;
  AlignedVector<float> state_;
};

}  // namespace silpack::reymont
