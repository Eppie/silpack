#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/model/sequence_network.h"

namespace silpack::dickens {

// Forecasts the next byte of text coded by encodeWords(), with a network that reads a word at
// a time, and each byte between words. Before a word, it forecasts the class; after the class,
// which of its words it is, or that it is a new one. Inside the letters of a new word it knows
// nothing. The mixers learn how far to trust it.
class WordForecast {
 public:
  WordForecast();

  void next(std::uint8_t byte);
  /// The chance of each value of the next byte.
  std::span<const float> chances() const { return chances_; }
  /// The most likely next byte, and how sure the forecast is of it, from 0 to 7.
  std::uint8_t favorite() const { return favorite_; }
  std::size_t sureness() const { return sureness_; }

 private:
  // Where the reader of the codes is.
  enum class Place { kText, kEscaped, kAfterClass, kSpelling, kSecondNumber };

  void read(std::uint8_t byte);
  void startWord(std::size_t wordClass);
  void chooseItem(std::size_t item);
  void finishWord(std::uint8_t byte);
  void advance(std::span<const std::uint32_t> tokens);
  void forecastClass();
  void forecastItems();
  void forecastBlock(std::size_t block);

  SequenceNetwork network_;
  std::size_t classOutput_;
  std::vector<float> classChances_;  // what the network expects of the next class
  std::vector<float> chances_;
  std::uint8_t favorite_ = 0;
  std::size_t sureness_ = 0;

  Place place_ = Place::kText;
  bool wordEnded_ = false;  // a word ended just before this byte
  std::size_t wordClass_ = 0;
  std::uint64_t wordHash_ = 0;
  std::uint32_t item_ = 0;  // of the word, if it has one
  std::uint8_t lastByte_ = 0;

  // How often a class came after each pair of bytes, to know how likely a word is to start.
  struct Count {
    float classes = 0.0f;
    float all = 0.0f;
  };
  std::vector<Count> classCounts_;
  std::size_t countSlot_ = 0;
  bool countPending_ = false;

  // The items of the words of each learned class, and the chances of the last forecast among
  // them; the last one is a new word.
  std::array<std::vector<std::uint32_t>, 64> members_;
  std::vector<std::uint32_t> items_;
  std::vector<float> itemChances_;
  std::uint32_t nextItem_ = 0;
};

}  // namespace silpack::dickens
