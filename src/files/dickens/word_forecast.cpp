#include "files/dickens/word_forecast.h"

#include <algorithm>

#include "core/hash.h"
#include "files/dickens/word_codes.h"

namespace silpack::dickens {
namespace {

constexpr std::size_t kCodes = 128;  // classes of either kind

// The tokens the network reads: after a word, its class, its hash, its item and the byte after
// it; then each further byte before the next word.
constexpr std::uint32_t kWordTokens = 1 << 14;
constexpr std::uint32_t kItemTokens = 1 << 16;
constexpr std::uint32_t kHashTokensStart = kCodes;
constexpr std::uint32_t kItemTokensStart = kHashTokensStart + kWordTokens;
constexpr std::uint32_t kByteAfterStart = kItemTokensStart + kItemTokens;
constexpr std::uint32_t kByteBetweenStart = kByteAfterStart + 256;
constexpr std::uint32_t kTokens = kByteBetweenStart + 256;

constexpr SequenceNetwork::Options kNetwork = {.tokens = kTokens, .cells = 256, .horizon = 128, .outputRate = 0.05f};

constexpr std::size_t kCountSlots = 1 << 16;
constexpr float kMaxCount = 1000.0f;
constexpr float kLeastChance = 1e-5f;    // of any byte after a class
constexpr float kCapitalLetters = 0.1f;  // how much less likely than small ones to start a new word

}  // namespace

WordForecast::WordForecast()
    : network_(kNetwork),
      classOutput_(network_.addOutput(kCodes)),
      chances_(256, 1.0f / 256),
      item_(kItemTokens),
      classCounts_(kCountSlots),
      // Item numbers below kClasses stand for a new word of that class.
      nextItem_(kClasses) {
  const std::span<const float> classes = network_.forecast(classOutput_);
  classChances_.assign(classes.begin(), classes.end());
}

void WordForecast::next(std::uint8_t byte) {
  if (countPending_) {
    Count& count = classCounts_[countSlot_];
    count.classes += place_ == Place::kText && byte >= kCodeStart ? 1.0f : 0.0f;
    count.all += 1.0f;
    if (count.all > kMaxCount) {
      count.classes /= 2;
      count.all /= 2;
    }
    countPending_ = false;
  }
  const std::uint8_t before = lastByte_;
  read(byte);
  lastByte_ = byte;

  if (place_ == Place::kText) {
    countSlot_ = static_cast<std::size_t>(before) << 8 | byte;
    forecastClass();
  } else if (place_ == Place::kAfterClass && wordClass_ < kClasses) {
    forecastItems();
  } else if (place_ == Place::kSecondNumber) {
    forecastBlock(byte - 0xC0u);
  } else {
    std::fill(chances_.begin(), chances_.end(), 1.0f / 256);
  }
  const auto best = std::max_element(chances_.begin(), chances_.end());
  favorite_ = static_cast<std::uint8_t>(best - chances_.begin());
  sureness_ = std::min<std::size_t>(static_cast<std::size_t>(*best * 8.0f), 7);
}

void WordForecast::read(std::uint8_t byte) {
  switch (place_) {
    case Place::kEscaped:
      place_ = Place::kText;
      return;
    case Place::kSpelling:
      if (isLetter(byte)) {
        wordHash_ = hashOf({wordHash_, byte});
        return;
      }
      place_ = Place::kText;
      finishWord(byte);
      if (byte < kCodeStart && byte != kEscape) return;
      break;
    case Place::kAfterClass:
      if (isLetter(byte)) {
        chooseItem(items_.size() - 1);
        wordHash_ = hashOf({wordHash_, byte});
        place_ = Place::kSpelling;
        return;
      }
      place_ = Place::kText;
      if (wordClass_ >= kClasses) {
        // A single word, which has no number.
        finishWord(byte);
        if (byte < kCodeStart && byte != kEscape) return;
        break;
      }
      wordHash_ = hashOf({wordHash_, byte});
      if (byte < 0xC0) {
        chooseItem(byte - kCodeStart);
        wordEnded_ = true;
      } else {
        place_ = Place::kSecondNumber;
      }
      return;
    case Place::kSecondNumber:
      wordHash_ = hashOf({wordHash_, byte});
      chooseItem(kShortNumbers + (lastByte_ - 0xC0u) * 128 + (byte - kCodeStart));
      place_ = Place::kText;
      wordEnded_ = true;
      return;
    case Place::kText:
      break;
  }
  if (wordEnded_) {
    finishWord(byte);
  } else if (byte < kCodeStart) {
    const std::array<std::uint32_t, 1> tokens = {kByteBetweenStart + byte};
    advance(tokens);
  }
  if (byte == kEscape) {
    place_ = Place::kEscaped;
  } else if (byte >= kCodeStart) {
    startWord(byte - kCodeStart);
  }
}

void WordForecast::startWord(std::size_t wordClass) {
  wordClass_ = wordClass;
  wordHash_ = hashOf({wordClass, 0x57});
  place_ = Place::kAfterClass;
  network_.learn(static_cast<std::uint32_t>(wordClass));
  if (wordClass < kClasses) {
    items_ = members_[wordClass];
    items_.push_back(static_cast<std::uint32_t>(wordClass));
    const std::span<const float> chances = network_.forecastAmong(items_);
    itemChances_.assign(chances.begin(), chances.end());
  }
}

void WordForecast::chooseItem(std::size_t item) {
  if (wordClass_ >= kClasses || item >= items_.size()) return;
  network_.learnAmong(item);
  if (item + 1 < items_.size()) {
    item_ = items_[item];
  } else {
    item_ = nextItem_;
    members_[wordClass_].push_back(nextItem_++);
  }
}

void WordForecast::finishWord(std::uint8_t byte) {
  std::array<std::uint32_t, 4> tokens = {static_cast<std::uint32_t>(wordClass_),
                                         kHashTokensStart + static_cast<std::uint32_t>(wordHash_ % kWordTokens),
                                         kByteAfterStart + byte, kItemTokensStart + item_};
  advance(std::span(tokens).first(item_ < kItemTokens ? 4 : 3));
  item_ = kItemTokens;
  wordEnded_ = false;
}

void WordForecast::advance(std::span<const std::uint32_t> tokens) {
  network_.advance(tokens);
  const std::span<const float> classes = network_.forecast(classOutput_);
  classChances_.assign(classes.begin(), classes.end());
}

void WordForecast::forecastClass() {
  const Count& count = classCounts_[countSlot_];
  const float share = std::clamp((count.classes + 0.4f) / (count.all + 0.8f), 0.002f, 0.998f);
  countPending_ = true;
  std::fill(chances_.begin(), chances_.begin() + kCodeStart, (1.0f - share) / kCodeStart);
  for (std::size_t c = 0; c < kCodes; ++c) chances_[kCodeStart + c] = share * classChances_[c];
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
