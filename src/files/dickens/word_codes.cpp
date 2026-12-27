#include "files/dickens/word_codes.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "files/dickens/word_classes.h"

namespace silpack::dickens {
namespace {

constexpr std::size_t kSingles = 128 - kClasses;
constexpr std::size_t kMaxMembers = kShortNumbers + 64 * 128;

bool isUpper(std::uint8_t c) { return c >= 'A' && c <= 'Z'; }

/// Whether a word starts at `i`: a letter after something else, except after an apostrophe
/// within a word, as in "don't".
bool startsWord(ByteView text, std::size_t i) {
  if (!isLetter(text[i]) || (i > 0 && isLetter(text[i - 1]))) return false;
  return !(i >= 2 && text[i - 1] == '\'' && isLetter(text[i - 2]));
}

/// Whether the word is written with a capital that the code leaves out: "The", or "A" but not "I".
bool hasCapital(const std::string& word) {
  if (!isUpper(static_cast<std::uint8_t>(word[0]))) return false;
  if (word.size() == 1) return word != "I";
  for (std::size_t i = 1; i < word.size(); ++i) {
    if (isUpper(static_cast<std::uint8_t>(word[i]))) return false;
  }
  return true;
}

void appendNumber(std::size_t number, Bytes& out) {
  if (number < kShortNumbers) {
    out.push_back(static_cast<std::uint8_t>(kCodeStart + number));
  } else {
    number -= kShortNumbers;
    out.push_back(static_cast<std::uint8_t>(0xC0 + number / 128));
    out.push_back(static_cast<std::uint8_t>(kCodeStart + number % 128));
  }
}

// Punctuation tokens separate phrases for the classifier. They are never
// emitted as word numbers, so the decoder still sees the original punctuation.
std::uint32_t boundary(std::uint8_t c, std::uint32_t pending) {
  switch (c) {
    case ',': return 1;
    case ':':
    case ';': return 2;
    case '.':
    case '?':
    case '!': return 3;
    case '\n': return 4;
    case '"': return pending ? 6 : 5;
    case '-': return 7;
    default: return pending;
  }
}

// The words known so far, by class, in the order they came.
struct Lexicon {
  std::vector<std::vector<std::string>> members = std::vector<std::vector<std::string>>(kClasses + kSingles);
  bool isSingle(std::size_t c) const { return c >= kClasses; }
};

}  // namespace

Bytes encodeWords(ByteView text) {
  // The words, as numbers.
  std::unordered_map<std::string, std::uint32_t> numbers;
  std::vector<std::string> keys;
  // Reserve the low numbers for boundaries. A run of punctuation marks
  // contributes a single boundary, leaving adjacent words in a phrase together.
  constexpr std::uint32_t kBoundaries = 7;
  std::vector<std::uint32_t> words;
  std::vector<std::uint32_t> series;
  std::uint32_t pending = 0;
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (!startsWord(text, i)) {
      pending = boundary(text[i], pending);
      continue;
    }
    std::size_t end = i;
    while (end < text.size() && isLetter(text[end])) ++end;
    std::string word(text.begin() + static_cast<std::ptrdiff_t>(i), text.begin() + static_cast<std::ptrdiff_t>(end));
    if (hasCapital(word)) word[0] = static_cast<char>(word[0] | 0x20);
    const auto [found, isNew] = numbers.try_emplace(word, static_cast<std::uint32_t>(keys.size()));
    if (isNew) keys.push_back(word);
    if (pending) series.push_back(pending - 1);
    pending = 0;
    series.push_back(found->second + kBoundaries);
    words.push_back(found->second);
    i = end - 1;
  }
  const std::vector<std::uint8_t> classOf =
      classifyWords(series, keys.size() + kBoundaries, kClasses, kSingles);

  Bytes out;
  out.reserve(text.size());
  Lexicon lexicon;
  std::vector<std::size_t> place(keys.size(), SIZE_MAX);  // in its class
  std::size_t next = 0;                                   // in `words`
  for (std::size_t i = 0; i < text.size(); ++i) {
    const std::uint8_t c = text[i];
    if (!startsWord(text, i)) {
      if (c >= kCodeStart || c == kCapital || c == kEscape) out.push_back(kEscape);
      out.push_back(c);
      continue;
    }
    std::size_t end = i;
    while (end < text.size() && isLetter(text[end])) ++end;
    const std::uint32_t number = words[next++];
    const std::string& key = keys[number];
    const std::size_t cls = classOf[number + kBoundaries];
    std::vector<std::string>& members = lexicon.members[cls];
    if (place[number] == SIZE_MAX && cls != kLiteralClass && members.size() == kMaxMembers) {
      out.insert(out.end(), text.begin() + static_cast<std::ptrdiff_t>(i), text.begin() + static_cast<std::ptrdiff_t>(end));
    } else {
      if (key[0] != static_cast<char>(text[i])) out.push_back(kCapital);
      out.push_back(static_cast<std::uint8_t>(kCodeStart + cls));
      if (place[number] == SIZE_MAX) {
        place[number] = members.size();
        if (cls != kLiteralClass) members.push_back(key);
        out.insert(out.end(), key.begin(), key.end());
      } else if (!lexicon.isSingle(cls)) {
        appendNumber(place[number], out);
      }
    }
    i = end - 1;
  }
  return out;
}

Bytes decodeWords(ByteView coded) {
  Bytes out;
  out.reserve(coded.size() * 2);
  Lexicon lexicon;
  bool capital = false;
  for (std::size_t i = 0; i < coded.size(); ++i) {
    const std::uint8_t c = coded[i];
    if (c == kEscape) {
      out.push_back(coded[++i]);
    } else if (c == kCapital) {
      capital = true;
    } else if (c < kCodeStart) {
      out.push_back(c);
    } else {
      std::vector<std::string>& members = lexicon.members[c - kCodeStart];
      std::string word;
      if (i + 1 < coded.size() && isLetter(coded[i + 1])) {
        std::size_t end = i + 1;
        while (end < coded.size() && isLetter(coded[end])) ++end;
        word.assign(coded.begin() + static_cast<std::ptrdiff_t>(i + 1), coded.begin() + static_cast<std::ptrdiff_t>(end));
        if (c - kCodeStart != kLiteralClass) members.push_back(word);
        i = end - 1;
      } else if (lexicon.isSingle(c - kCodeStart)) {
        word = members[0];
      } else {
        std::size_t number = coded[++i] - kCodeStart;
        if (number >= kShortNumbers) number = kShortNumbers + (number - kShortNumbers) * 128 + (coded[++i] - kCodeStart);
        word = members[number];
      }
      if (capital) word[0] = static_cast<char>(word[0] & ~0x20);
      capital = false;
      out.insert(out.end(), word.begin(), word.end());
    }
  }
  return out;
}

}  // namespace silpack::dickens
