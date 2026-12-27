#include "files/webster/lexical_forecast.h"

#include <algorithm>

#include "core/hash.h"

namespace silpack::webster {
namespace {

constexpr std::uint32_t kMaxItems = 1 << 20;

}  // namespace

LexicalForecast::LexicalForecast() { forecastStart(); }

void LexicalForecast::next(std::uint8_t byte, const EntryState& state) {
  if (length_ == 0)
    network_.learn(byte);
  else if (prefix_)
    learnLetter(byte);

  const auto lower = static_cast<std::uint8_t>(byte | 32);
  if (lower >= 'a' && lower <= 'z') {
    ++length_;
    word_ = hashOf({word_, lower});
    forecastLetter();
  } else {
    advance(byte, state);
    forecastStart();
    word_ = 0;
    length_ = 0;
  }
}

void LexicalForecast::advance(std::uint8_t byte, const EntryState& state) {
  std::array<std::uint32_t, 8> tokens{};
  std::size_t n = 0;
  tokens[n++] = byte;
  tokens[n++] = kPlace + static_cast<std::uint32_t>(state.place());
  if (length_ > 0) {
    if (state.words().length() == 0) {
      roles_.add(state.words());
      tokens[n++] = kRole + static_cast<std::uint32_t>(roles_.role(1));
    }
    tokens[n++] = kWord + static_cast<std::uint32_t>(word_ >> 49);
    tokens[n++] = kEnding + static_cast<std::uint32_t>(state.words().ending(1) >> 52);
    if (length_ > 5) tokens[n++] = kStem + static_cast<std::uint32_t>(state.words().stem(1) >> 52);
  }
  if (state.subject() != 0) tokens[n++] = kSubject + static_cast<std::uint32_t>(state.subject() >> 54);
  if (isTag(byte)) tokens[n++] = kPart + static_cast<std::uint32_t>(state.partOfSpeech() >> 56);
  network_.advance(std::span(tokens).first(n));
}

void LexicalForecast::forecastStart() {
  const auto chances = network_.forecast(output_);
  std::copy(chances.begin(), chances.end(), chances_.begin());
}

void LexicalForecast::learnLetter(std::uint8_t byte) {
  auto& known = prefix_->known;
  const auto found = std::ranges::find(known, byte, &Continuation::byte);
  if (known.empty()) {
    // Most rare prefixes occur only once. Record the byte first; it needs network
    // weights only when this prefix is encountered again.
    known.push_back({byte, 0});
  } else {
    network_.learnAmong(static_cast<std::size_t>(found - known.begin()));
    if (found == known.end() && nextItem_ < kMaxItems) known.push_back({byte, nextItem_++});
  }
}

void LexicalForecast::forecastLetter() {
  // Newly encountered continuations share one "other" item until their first appearance.
  const auto found = prefixes_.find(word_);
  if (found != prefixes_.end()) {
    prefix_ = &found->second;
  } else if (prefixes_.size() < kMaxItems) {
    prefix_ = &prefixes_[word_];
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

  items_.clear();
  for (const auto& choice : prefix_->known) items_.push_back(choice.item);
  items_.push_back(prefix_->other);
  const auto chances = network_.forecastAmong(items_);
  chances_.fill(chances.back() / 256);
  for (std::size_t i = 0; i < prefix_->known.size(); ++i) chances_[prefix_->known[i].byte] += chances[i];
}

}  // namespace silpack::webster
