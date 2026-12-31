#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/model/replay_network.h"
#include "files/dickens/word_cache.h"

namespace silpack::dickens {

// Forecasts the next byte of text coded by encodeWords(), with a network that reads a word at
// a time, and each byte between words. Between words, it forecasts the next byte, which may
// be the class of the next word; after a class, which of its words it is, or that it is a new
// one. Inside the letters of a new word it knows nothing. The mixers learn how far to trust it.
class WordForecast {
 public:
  explicit WordForecast(bool extra = false);
  std::span<const float> cache() const { return cache_.probabilities(); }

  void next(std::uint8_t byte);
  /// What the next coded byte represents, known before any of its bits arrive.
  std::size_t role() const {
    if (place_ == Place::kAfterClass) return wordClass_ < kClasses ? 5 : 8;
    if (place_ == Place::kSecondNumber) return 6;
    if (place_ == Place::kSpelling) return 7;
    if (lastByte_ == ' ') return 1;
    if (lastByte_ == kCapital) return 2;
    return lastByte_ >= kCodeStart ? 3 : 4;
  }
  /// The chance of each value of the next byte.
  std::span<const float> probabilities() const { return probabilities_; }
  /// The most likely next byte, and how sure the forecast is of it, from 0 to 7.
  std::uint8_t favorite() const { return favorite_; }
  std::size_t sureness() const { return sureness_; }

 private:
  // Where the reader of the codes is.
  enum class Place { kText, kEscaped, kAfterClass, kSpelling, kSecondNumber };

  void read(std::uint8_t byte);
  void readText(std::uint8_t byte);
  void startWord(std::size_t wordClass);
  void chooseItem(std::size_t item, bool spelling = false);
  void finishWord();
  void advance(std::span<const std::uint32_t> tokens);
  void forecastItems();
  void forecastBlock(std::size_t block);

  // New spellings are sparse, so learn the letter sequence separately.
  ReplayNetwork<4> spelling_{{.tokenCount = 512,
                              .hiddenSize = 128,
                              .bpttWindow = 64,
                              .recurrentLearningRate = 0.003f,
                              .outputLearningRate = 0.05f},
                             3};
  unsigned letters_ = 0;
  bool capital_ = false;
  WordCache cache_;
  // The second reader reviews more passages at a slower output rate. Only
  // the first reader needs the word cache and spelling model.
  bool extra_;
  ReplayNetwork<4> network_;
  std::vector<float> byteProbabilities_;  // what the network expects between words
  std::vector<float> probabilities_;
  std::uint8_t favorite_ = 0;
  std::size_t sureness_ = 0;

  Place place_ = Place::kText;
  bool wordFinished_ = false;  // the network has read the current word already
  std::size_t wordClass_ = 0;
  std::uint64_t wordHash_ = 0;
  std::uint32_t item_ = 0;  // of the word, if it has one
  std::uint8_t lastByte_ = 0;

  // The items of the words of each learned class, and the chances of the last forecast among
  // them; the last one is a new word.
  std::array<std::vector<std::uint32_t>, 64> members_;
  std::vector<std::uint32_t> items_;
  std::vector<float> candidateProbabilities_;
  std::uint32_t nextItem_ = 0;
};

}  // namespace silpack::dickens
