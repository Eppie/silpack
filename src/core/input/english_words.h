#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace silpack {

// Follows the words of English text. Whoever knows the file decides which bytes are letters,
// which separate words, and which to leave out because they are markup.
class EnglishWords {
 public:
  /// Takes in a letter in lower case. Accented letters may have codes above 127.
  void letter(std::uint8_t lower);
  /// Takes in a space or punctuation.
  void separator(std::uint8_t byte);
  /// Something came that no word goes across, but that is not text.
  void endWord();

  /// Hash of the word so far. Between words, of what separates them.
  std::uint64_t current() const { return length() > 0 ? word_ : separators_; }
  const std::string& letters() const { return letters_; }
  std::size_t length() const { return letters_.size(); }

  /// Hash of a finished word: 1 is the latest. At most kMaxAge.
  std::uint64_t previous(std::size_t age) const { return previous_[age - 1].hash; }
  /// Hash of its last few letters, which hint at what kind of word it is.
  std::uint64_t ending(std::size_t age) const { return previous_[age - 1].ending; }
  std::size_t lengthOf(std::size_t age) const { return previous_[age - 1].length; }
  /// Hash of its first few letters, which stand for the word with any ending.
  std::uint64_t stem(std::size_t age) const { return previous_[age - 1].stem; }
  static constexpr std::size_t kMaxAge = 8;

  /// Hash of a finished word that is not one of the frequent ones, such as "of": 1 is the
  /// latest. At most kMaxAge.
  std::uint64_t previousRare(std::size_t age) const { return previousRare_[age - 1]; }

  /// The letter that came next the last time a word started like the current one, or 0 if none
  /// has. 1 stands for the end of the word.
  std::uint8_t recentLetter() const { return recentLetter_; }
  /// How many words ago that was, on a logarithmic scale from 0 to 15.
  std::size_t recentDistance() const { return recentDistance_; }

  /// Hash of the last few words that came after the latest word, or after the latest two.
  std::uint64_t followersOfOne() const { return afterOne_[slotOfOne()]; }
  std::uint64_t followersOfTwo() const { return afterTwo_[slotOfTwo()]; }

  /// The last byte between words that was not a space, and how many words came since.
  std::uint8_t punctuation() const { return punctuation_; }
  std::size_t wordsSincePunctuation() const { return wordsSincePunctuation_; }
  /// The first word since the last period or similar, and how many words came since.
  std::uint64_t firstOfSentence() const { return firstOfSentence_; }
  std::size_t wordsInSentence() const { return wordsInSentence_; }
  /// Call where a sentence starts without a period before it.
  void startSentence();

 private:
  struct Word {
    std::uint64_t hash = 0;
    std::uint64_t ending = 0;
    std::uint64_t stem = 0;
    std::size_t length = 0;
  };
  static constexpr int kSlotBits = 18;
  std::size_t slotOfOne() const;
  std::size_t slotOfTwo() const;
  /// Counts the word that just ended, and returns whether it is rare so far.
  bool countWord();
  /// Notes how the start of a word goes on.
  void noteStart(std::uint8_t next);
  void findStart();

  std::string letters_;
  std::uint64_t word_ = 0;
  std::uint64_t separators_ = 0;
  std::array<Word, kMaxAge> previous_{};
  std::array<std::uint64_t, kMaxAge> previousRare_{};
  std::vector<std::uint32_t> counts_ = std::vector<std::uint32_t>(std::size_t{1} << kSlotBits);
  std::uint32_t wordsCounted_ = 0;
  std::vector<std::uint64_t> afterOne_ = std::vector<std::uint64_t>(std::size_t{1} << kSlotBits);
  std::vector<std::uint64_t> afterTwo_ = std::vector<std::uint64_t>(std::size_t{1} << kSlotBits);
  // For each start of a word: the letter that came next last time, and in which word that was.
  struct Start {
    std::uint32_t word = 0;
    std::uint8_t next = 0;
  };
  std::vector<Start> starts_ = std::vector<Start>(std::size_t{1} << 22);
  std::uint8_t recentLetter_ = 0;
  std::size_t recentDistance_ = 0;
  std::uint8_t punctuation_ = 0;
  std::size_t wordsSincePunctuation_ = 0;
  std::uint64_t firstOfSentence_ = 0;
  std::size_t wordsInSentence_ = 0;
};

}  // namespace silpack
