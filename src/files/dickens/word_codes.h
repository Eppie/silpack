#pragma once

#include <cstddef>
#include <cstdint>

#include "core/bytes.h"

namespace silpack::dickens {

// Writes each word as a code that says first what kind of word it is, and then which one.
// The kinds are classes of words that occur in similar places, found by the compressor. That
// makes the start of each word easier to predict than its first letter.
//
// A word that comes for the first time is its class followed by its letters. After that it
// is its class and a number: which of the words of the class it is, in the order they came.
// The most common words each have a class of their own, and no number. A capital at the start
// of a word is a mark before the code, and the word is coded as if it were small.

inline constexpr std::uint8_t kCapital = 0x01;
inline constexpr std::uint8_t kEscape = 0x02;
inline constexpr std::uint8_t kCodeStart = 0x80;
/// Codes 0x80 to 0xBD are learned groups. 0xBE is for words used twice, and 0xBF introduces a
/// word used only once. Higher codes each belong to one of the 64 most common words and kinds of
/// punctuation. Those of punctuation are never written: six in the Silesia file, which leaves 58
/// common words.
inline constexpr std::size_t kClasses = 64;
inline constexpr std::size_t kLiteralClass = kClasses - 1;
/// Numbers below this take one byte, 0x80 and up; the others two, 0xC0 and up, then 0x80 and up.
inline constexpr std::size_t kShortNumbers = 64;
inline constexpr std::size_t kMaxMembers = kShortNumbers + 64 * 128;

inline bool isLetter(std::uint8_t c) { return (c | 0x20) >= 'a' && (c | 0x20) <= 'z'; }

/// Codes the words of `text`. Bytes above 127 are kept with an escape.
Bytes encodeWords(ByteView text);
/// The inverse of encodeWords(). Rejects invalid codes and excess output.
Bytes decodeWords(ByteView coded, std::size_t maxSize);

}  // namespace silpack::dickens
