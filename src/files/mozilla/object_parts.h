#pragma once

#include <vector>

#include "core/bytes.h"
#include "core/symbols/symbol_coder.h"
#include "files/mozilla/package.h"

// Splitting programs and libraries into parts that are coded separately, and leaving out what
// follows from the rest.
namespace silpack::mozilla {

/// Whether the bytes are a program or library that these functions can handle.
bool isObject(ByteView contents);

/// Everything but the machine code.
Bytes takeTables(const std::vector<File*>& objects);

/// Inverse of takeTables(). The contents must have the right size.
void restoreTables(ByteView tables, const std::vector<File*>& objects);

/// Codes the machine code of all objects, in either direction. The tables must be there already.
void codeInstructions(const std::vector<File*>& objects, SymbolCoder& coder);

}  // namespace silpack::mozilla
