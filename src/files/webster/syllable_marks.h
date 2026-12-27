#pragma once

#include "core/bytes.h"
#include "core/symbols/symbol_coder.h"

namespace silpack::webster {

// Headwords have marks between their syllables: * and accents, as in De*cum"bent. They are much
// easier to predict when the whole word is known, and the word is easier to predict without
// them. So they are taken out and coded on their own after the text.

/// Takes the marks out of a text with short markup.
Bytes removeSyllableMarks(ByteView text);

/// Codes the marks, in either direction, and returns the text before removeSyllableMarks(). The
/// compressor passes that as `original`; the decompressor has none.
Bytes codeSyllableMarks(SymbolCoder& coder, ByteView plain, ByteView original);

}  // namespace silpack::webster
