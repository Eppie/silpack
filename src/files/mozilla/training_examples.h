#pragma once

#include <vector>

#include "core/bytes.h"
#include "files/mozilla/type_library.h"

namespace silpack::mozilla {

/// The names that a C++ compiler gives to the methods of interfaces, each followed by a zero. The
/// programs have classes with the same methods, so NameModel can learn from this.
Bytes namesOfMethods(const std::vector<TypeLibrary>& libraries);

/// Every different string in quotes and every different word of a text, each followed by a zero.
/// Programs have many of them among their constants.
Bytes listWords(ByteView text);

}  // namespace silpack::mozilla
