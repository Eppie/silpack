#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace silpack::webster {

// Expects a word to be spelled like another one, except for a few letters: "lecherie" like
// "lecher", or "l&eacute;cher". Keeps track of where in the other word we are.
class SpellingGuide {
 public:
  /// Starts another word. The model may change between words, but not within one.
  void beginWord() { *this = SpellingGuide(); }

  /// Takes in a letter of the word, where `model` is the word that it may be like.
  void next(std::string_view model, std::uint8_t letter);

  /// The letter to expect, and the one after it. 0 at the end of the model.
  static std::uint8_t letterAt(std::string_view model, std::size_t position) {
    return position < model.size() ? static_cast<std::uint8_t>(model[position]) : std::uint8_t{0};
  }
  std::size_t position() const { return position_; }
  /// Which of the last few letters were as expected, one bit each after a leading 1.
  std::uint32_t record() const { return record_; }

 private:
  std::size_t position_ = 0;
  std::uint32_t record_ = 1;
};

}  // namespace silpack::webster
