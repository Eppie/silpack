#include "files/dickens/word_forecast.h"

#include <algorithm>
#include <stdexcept>

#include "core/hash.h"
#include "files/dickens/word_codes.h"

namespace silpack::dickens {
namespace {

// The tokens the network reads: after a word, its class, its hash and its item; then each
// byte before the next word.
constexpr std::uint32_t kCodes = 128;  // classes of either kind
constexpr std::uint32_t kWordTokens = 1 << 14;
constexpr std::uint32_t kItemTokens = 1 << 16;
constexpr std::uint32_t kHashTokensStart = kCodes;
constexpr std::uint32_t kItemTokensStart = kHashTokensStart + kWordTokens;
constexpr std::uint32_t kByteTokensStart = kItemTokensStart + kItemTokens;
constexpr std::uint32_t kTokens = kByteTokensStart + 256;

constexpr SequenceNetwork::Options kNetwork = {
    .tokens = kTokens, .cells = 192, .horizon = 128, .outputRate = 0.04f};

constexpr float kLeastChance = 1e-5f;    // of any byte
constexpr float kCapitalLetters = 0.1f;  // how much less likely than small ones to start a new word

}  // namespace

WordForecast::WordForecast(bool extra)
    : extra_(extra),
      network_(extra ? SequenceNetwork::Options{.tokens = kTokens + 4096,
                                                .cells = 224,
                                                .horizon = 80,
                                                .rate = 0.003f,
                                                .outputRate = 0.014f}
                     : kNetwork,
               2, extra ? 1600000 : 384000),
      chances_(256, 1.0f / 256),
      item_(kItemTokens),
      // Item numbers below kClasses stand for a new word of that class.
      nextItem_(kClasses) {
  const std::span<const float> chances = network_.chances();
  byteChances_.assign(chances.begin(), chances.end());
}

void WordForecast::next(std::uint8_t byte) {
  if (!extra_ && letters_) {
    spelling_.learn(byte);
    if (!isLetter(byte)) letters_ = 0;
  }
  read(byte);
  lastByte_ = byte;

  if (place_ == Place::kAfterClass && wordClass_ < kClasses) {
    forecastItems();
  } else if (place_ == Place::kSecondNumber) {
    forecastBlock(byte - 0xC0u);
    if (!extra_) cache_.selectBlock(byte - 0xC0u);
  } else if (place_ == Place::kSpelling) {
    if (!extra_ && isLetter(byte)) {
      const std::array<std::uint32_t, 4> tokens = {byte, 256u + static_cast<std::uint32_t>(wordClass_),
                                                   384u + std::min(letters_, 10u), 400u + capital_};
      spelling_.advance(tokens);
      const auto chances = spelling_.chances();
      std::copy(chances.begin(), chances.end(), chances_.begin());
      ++letters_;
    } else {
      std::fill(chances_.begin(), chances_.end(), 1.0f / 256);
    }
  } else {
    for (std::size_t b = 0; b < 256; ++b) chances_[b] = byteChances_[b] + kLeastChance;
  }
  const auto best = std::max_element(chances_.begin(), chances_.end());
  favorite_ = static_cast<std::uint8_t>(best - chances_.begin());
  sureness_ = std::min<std::size_t>(static_cast<std::size_t>(*best * 8.0f), 7);
}

void WordForecast::read(std::uint8_t byte) {
  switch (place_) {
    case Place::kEscaped: place_ = Place::kText; return;
    case Place::kSpelling:
      if (isLetter(byte)) {
        wordHash_ = hashOf({wordHash_, byte});
        return;
      }
      place_ = Place::kText;
      if (!wordFinished_) finishWord();
      readText(byte);
      return;
    case Place::kAfterClass:
      if (isLetter(byte)) {
        // A new word, or the first time of a single one.
        if (wordClass_ < kClasses) chooseItem(items_.size() - 1, true);
        wordHash_ = hashOf({wordHash_, byte});
        place_ = Place::kSpelling;
        return;
      }
      place_ = Place::kText;
      if (wordClass_ >= kClasses) {
        readText(byte);
        return;
      }
      if (byte < kCodeStart) throw std::runtime_error("invalid Dickens word number");
      wordHash_ = hashOf({wordHash_, byte});
      if (byte < 0xC0) {
        chooseItem(byte - kCodeStart);
        finishWord();
      } else {
        place_ = Place::kSecondNumber;
      }
      return;
    case Place::kSecondNumber:
      if (byte < kCodeStart) throw std::runtime_error("invalid Dickens word number");
      wordHash_ = hashOf({wordHash_, byte});
      chooseItem(kShortNumbers + (lastByte_ - 0xC0u) * 128 + (byte - kCodeStart));
      place_ = Place::kText;
      finishWord();
      return;
    case Place::kText: readText(byte); return;
  }
}

void WordForecast::readText(std::uint8_t byte) {
  network_.learn(byte);
  if (byte == kEscape) {
    place_ = Place::kEscaped;
  } else if (byte >= kCodeStart) {
    startWord(byte - kCodeStart);
    return;
  }
  if (!extra_) cache_.separator(byte);
  const std::array<std::uint32_t, 1> tokens = {kByteTokensStart + byte};
  advance(tokens);
}

void WordForecast::startWord(std::size_t wordClass) {
  wordClass_ = wordClass;
  capital_ = lastByte_ == kCapital;
  wordHash_ = hashOf({wordClass, 0x57});
  place_ = Place::kAfterClass;
  wordFinished_ = false;
  if (wordClass == kLiteralClass) {
    // This class contains only literal spellings, never an item number.
    item_ = kItemTokens;
    place_ = Place::kSpelling;
    return;
  }
  if (wordClass < kClasses) {
    items_ = members_[wordClass];
    items_.push_back(static_cast<std::uint32_t>(wordClass));
    const std::span<const float> chances = network_.forecastAmong(items_);
    itemChances_.assign(chances.begin(), chances.end());
    if (!extra_) cache_.forecast(wordClass, lastByte_ == kCapital, itemChances_);
  } else {
    // A single word: the network reads it now, though letters follow the first time.
    finishWord();
  }
}

void WordForecast::chooseItem(std::size_t item, bool spelling) {
  // This model reads the stream before decodeWords. Never let the cache
  // learn an item that would require a first number byte beyond 0xFF.
  if (spelling ? item >= kMaxMembers : item >= members_[wordClass_].size())
    throw std::runtime_error("invalid Dickens word index");
  network_.learnAmong(item);
  if (!extra_) cache_.learn(item);
  if (!spelling) {
    item_ = items_[item];
  } else {
    item_ = nextItem_;
    members_[wordClass_].push_back(nextItem_++);
  }
}

void WordForecast::finishWord() {
  if (!extra_) cache_.next(hashOf({wordClass_, item_}), wordClass_);
  std::array<std::uint32_t, 3> tokens = {
      static_cast<std::uint32_t>(wordClass_),
      kHashTokensStart + static_cast<std::uint32_t>(wordHash_ % kWordTokens), kItemTokensStart + item_};
  if (extra_) {
    const std::array<std::uint32_t, 4> richer = {
        tokens[0], tokens[2], kTokens + static_cast<std::uint32_t>(lastByte_ * 8 + wordClass_ % 8),
        kTokens + 2048 + static_cast<std::uint32_t>((wordHash_ >> 27) % 2048)};
    advance(std::span(richer).first(item_ < kItemTokens ? 4 : 1));
  } else
    advance(std::span(tokens).first(item_ < kItemTokens ? 3 : 2));
  item_ = kItemTokens;
  wordFinished_ = true;
}

void WordForecast::advance(std::span<const std::uint32_t> tokens) {
  network_.advance(tokens);
  const std::span<const float> chances = network_.chances();
  byteChances_.assign(chances.begin(), chances.end());
}

void WordForecast::forecastItems() {
  std::fill(chances_.begin(), chances_.end(), kLeastChance);
  const std::size_t known = items_.size() - 1;
  for (std::size_t i = 0; i < known; ++i) {
    const std::size_t byte = i < kShortNumbers ? kCodeStart + i : 0xC0 + (i - kShortNumbers) / 128;
    chances_[byte] += itemChances_[i];
  }
  const float newWord = itemChances_[known] / (26 * (1.0f + kCapitalLetters));
  for (std::size_t letter = 0; letter < 26; ++letter) {
    chances_['a' + letter] += newWord;
    chances_['A' + letter] += newWord * kCapitalLetters;
  }
}

void WordForecast::forecastBlock(std::size_t block) {
  std::fill(chances_.begin(), chances_.end(), kLeastChance);
  const std::size_t first = kShortNumbers + block * 128;
  const std::size_t end = std::min(items_.size() - 1, first + 128);
  for (std::size_t i = first; i < end; ++i) chances_[kCodeStart + i - first] += itemChances_[i];
}

}  // namespace silpack::dickens
