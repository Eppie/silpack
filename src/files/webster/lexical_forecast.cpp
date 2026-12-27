#include "files/webster/lexical_forecast.h"

#include <array>

#include "core/hash.h"

namespace silpack::webster {

void LexicalForecast::next(std::uint8_t byte, const EntryState& state) {
  const auto lower = static_cast<std::uint8_t>(byte | 32);
  if (lower >= 'a' && lower <= 'z') {
    ++length_;
    word_ = hashOf({word_, lower});
    network_.next(byte, word_, {});
  } else {
    advance(byte, state);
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
  network_.next(byte, 0, std::span(tokens).first(n));
}

}  // namespace silpack::webster
