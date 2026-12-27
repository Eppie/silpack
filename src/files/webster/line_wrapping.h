#pragma once

#include "core/bytes.h"
#include "core/symbols/symbol_coder.h"

namespace silpack::webster {

// Paragraphs were wrapped by a program that put as many words on each line as would fit. So
// the line breaks can be left out of the text, and follow from it almost everywhere.

/// Replaces line breaks by spaces, and empty lines by a single newline.
Bytes joinLines(ByteView text);

/// Codes which spaces in `joined` are line breaks, in either direction, and returns the text
/// before joinLines(). The compressor passes that as `original`; the decompressor has none.
Bytes codeLineBreaks(SymbolCoder& coder, ByteView joined, ByteView original);

}  // namespace silpack::webster
