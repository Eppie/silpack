#include "files/dickens/word_codes.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <unordered_map>

#include "core/array.h"
#include "files/dickens/word_classes.h"

namespace silpack::dickens {
namespace {

constexpr std::size_t kSingles = 128 - kClasses;

bool needsEscape(std::uint8_t c) { return c >= kCodeStart || c == kCapital || c == kEscape; }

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

}  // namespace

Bytes encodeWords(ByteView text) {
  // The words, as numbers.
  std::unordered_map<std::string, std::uint32_t> numbers;
  Array<std::string> keys;
  // Reserve the low numbers for boundaries. A run of punctuation marks
  // contributes a single boundary, leaving adjacent words in a phrase together.
  constexpr std::uint32_t kBoundaries = 7;
  Array<std::uint32_t> words;
  Array<std::uint32_t> series;
  std::uint32_t pending = 0;
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (!startsWord(text, i)) {
      pending = boundary(text[i], pending);
      continue;
    }
    std::size_t end = i;
    while (end < text.size() && isLetter(text[end])) ++end;
    std::string word(text.begin() + static_cast<std::ptrdiff_t>(i),
                     text.begin() + static_cast<std::ptrdiff_t>(end));
    if (hasCapital(word)) word[0] = static_cast<char>(word[0] | 0x20);
    const auto [found, isNew] = numbers.try_emplace(word, static_cast<std::uint32_t>(keys.size()));
    if (isNew) keys.push_back(word);
    if (pending) series.push_back(pending - 1);
    pending = 0;
    series.push_back(found->second + kBoundaries);
    words.push_back(found->second);
    i = end - 1;
  }
  const Array<std::uint8_t> classOf =
      clusterWordsByExchange(series, keys.size() + kBoundaries, kClasses, kSingles);

  Bytes out;
  out.reserve(text.size());
  std::array<std::size_t, kClasses + kSingles> counts{};
  Array<std::size_t> place(keys.size(), SIZE_MAX);  // in its class
  std::size_t next = 0;                             // in `words`
  for (std::size_t i = 0; i < text.size(); ++i) {
    const std::uint8_t c = text[i];
    if (!startsWord(text, i)) {
      if (needsEscape(c)) out.push_back(kEscape);
      out.push_back(c);
      continue;
    }
    std::size_t end = i;
    while (end < text.size() && isLetter(text[end])) ++end;
    const std::uint32_t number = words[next++];
    const std::string& key = keys[number];
    const std::size_t cls = classOf[number + kBoundaries];
    if (place[number] == SIZE_MAX && cls != kLiteralClass && counts[cls] == kMaxMembers) {
      out.insert(out.end(), text.begin() + static_cast<std::ptrdiff_t>(i),
                 text.begin() + static_cast<std::ptrdiff_t>(end));
    } else {
      if (key[0] != static_cast<char>(text[i])) out.push_back(kCapital);
      out.push_back(static_cast<std::uint8_t>(kCodeStart + cls));
      if (place[number] == SIZE_MAX) {
        place[number] = counts[cls];
        if (cls != kLiteralClass) ++counts[cls];
        out.insert(out.end(), key.begin(), key.end());
      } else if (cls < kClasses) {
        appendNumber(place[number], out);
      }
    }
    i = end - 1;
  }
  return out;
}

Bytes decodeWords(ByteView coded, std::size_t maxSize) {
  Bytes out;
  out.reserve(std::min(coded.size(), maxSize));
  // Keep spellings in the input so references need no temporary copies.
  std::array<Array<ByteView>, kClasses + kSingles> lexicon;
  const auto take = [&] {
    if (coded.empty()) throw std::runtime_error("truncated Dickens word code");
    const auto byte = coded.front();
    coded = coded.subspan(1);
    return byte;
  };
  const auto digit = [&]() -> std::size_t {
    const auto byte = take();
    if (byte < kCodeStart) throw std::runtime_error("invalid Dickens word number");
    return byte - kCodeStart;
  };
  while (!coded.empty()) {
    if (out.size() == maxSize) throw std::runtime_error("Dickens text too long");
    auto c = take();
    if (c == kEscape) {
      c = take();
      if (!needsEscape(c)) throw std::runtime_error("invalid Dickens escape");
      out.push_back(c);
      continue;
    }
    const bool capital = c == kCapital;
    if (capital) {
      c = take();
      if (c < kCodeStart) throw std::runtime_error("missing Dickens word after capital");
    }
    if (c < kCodeStart) {
      out.push_back(c);
      continue;
    }

    const std::size_t cls = c - kCodeStart;
    auto& members = lexicon[cls];
    ByteView word;
    if (!coded.empty() && isLetter(coded.front())) {
      std::size_t length = 1;
      while (length < coded.size() && isLetter(coded[length])) ++length;
      word = coded.first(length);
      coded = coded.subspan(length);
      if (cls != kLiteralClass) {
        const std::size_t capacity = cls < kClasses ? kMaxMembers : 1;
        if (members.size() == capacity) throw std::runtime_error("Dickens word class full");
        members.push_back(word);
      }
    } else {
      if (cls == kLiteralClass) throw std::runtime_error("missing Dickens literal spelling");
      std::size_t number = 0;
      if (cls < kClasses) {
        number = digit();
        if (number >= kShortNumbers) number = kShortNumbers + (number - kShortNumbers) * 128 + digit();
      }
      if (number >= members.size()) throw std::runtime_error("unknown Dickens word");
      word = members[number];
    }
    if (word.size() > maxSize - out.size()) throw std::runtime_error("Dickens text too long");
    if (capital) {
      if (isUpper(word.front())) throw std::runtime_error("invalid Dickens capital");
      out.push_back(static_cast<std::uint8_t>(word.front() & ~0x20));
      word = word.subspan(1);
    }
    out.insert(out.end(), word.begin(), word.end());
  }
  return out;
}

}  // namespace silpack::dickens
