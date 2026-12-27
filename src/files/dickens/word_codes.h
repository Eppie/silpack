#pragma once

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

/// Codes the words of `text`. Bytes above 127 are kept with an escape.
Bytes encodeWords(ByteView text);
/// The inverse of encodeWords().
Bytes decodeWords(ByteView coded);

}  // namespace silpack::dickens
